$ErrorActionPreference = 'Stop'

function Get-ChannelRelease($name, $headers) {
    Write-Host "Querying latest $name release..."
    $endpoint = 'https://api.github.com/repos/spice2x/spice2x.github.io/releases'
    $url = if ($name -eq 'beta') { "${endpoint}?per_page=1" } else { "$endpoint/latest" }
    $response = Invoke-RestMethod -Headers $headers -Uri $url
    $release = @($response)[0]
    if (-not $release.tag_name) { throw "No $name release version found." }
    return $release
}

function Select-ReleaseChannel($stableTag, $betaTag) {
    $selection = 'stable'
    [Console]::WriteLine()
    [Console]::WriteLine('Choose a release channel:')
    while ($true) {
        $stableMarker = if ($selection -eq 'stable') { '>' } else { ' ' }
        $betaMarker = if ($selection -eq 'beta') { '>' } else { ' ' }
        [Console]::WriteLine("$stableMarker Stable ($stableTag)")
        [Console]::Write("$betaMarker Beta ($betaTag)")

        switch ([Console]::ReadKey($true).Key) {
            { $_ -in 'UpArrow', 'LeftArrow' } { $selection = 'stable' }
            { $_ -in 'DownArrow', 'RightArrow' } { $selection = 'beta' }
            'Enter' {
                [Console]::WriteLine()
                return $selection
            }
            'Escape' {
                [Console]::WriteLine("`nUpdate cancelled.")
                return
            }
        }
        [Console]::SetCursorPosition(0, [Console]::CursorTop - 1)
    }
}

$scriptDir = if ($env:SPICE_DIR) { $env:SPICE_DIR } elseif ($PSScriptRoot) { $PSScriptRoot } else { (Get-Location).Path }
Write-Host '=== spice2x updater ==='
Write-Host "Target folder: $scriptDir`n"

$channel = $env:SPICE_CHANNEL
if ($channel -and $channel -notin @('stable', 'beta')) {
    [Console]::Error.WriteLine('Usage: update_spice.bat [stable or beta]')
    exit 2
}
if (-not $channel -and ([Console]::IsInputRedirected -or [Console]::IsOutputRedirected)) {
    [Console]::Error.WriteLine('An interactive console is required. Use update_spice.bat stable or beta.')
    exit 2
}

$targets = @('spice.exe', 'spice64.exe', 'spicecfg.exe')
$rc = 0
try {
    [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
    $headers = @{ 'User-Agent' = 'spice2x-updater'; 'Accept' = 'application/vnd.github+json' }

    if ($channel) {
        $release = Get-ChannelRelease $channel $headers
    } else {
        $stable = Get-ChannelRelease stable $headers
        $beta = Get-ChannelRelease beta $headers
        $channel = Select-ReleaseChannel $stable.tag_name $beta.tag_name
        if (-not $channel) { exit 0 }
        $release = if ($channel -eq 'stable') { $stable } else { $beta }
    }

    $asset = $release.assets | Where-Object {
        $_.name -like 'spice2x-*.zip' -and $_.name -notlike '*-full.zip'
    } | Select-Object -First 1
    if (-not $asset) { throw 'No .zip asset found in the release.' }
    Write-Host "Latest release: $($release.tag_name)$(if ($release.prerelease) { ' [pre-release]' })  (asset: $($asset.name))"

    # Windows PowerShell 5.1 exposes .Content as a string, so read the raw bytes.
    Write-Host 'Downloading...'
    $bytes = (Invoke-WebRequest -Headers $headers -Uri $asset.browser_download_url -UseBasicParsing).RawContentStream.ToArray()

    # PowerShell 7 already has these types and no longer resolves FileSystem by name.
    if (-not ('System.IO.Compression.ZipFile' -as [type])) {
        Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
    }
    $zip = [IO.Compression.ZipArchive]::new([IO.MemoryStream]::new([byte[]]$bytes))
    try {
        $updated = 0
        foreach ($name in $targets) {
            $entry = $zip.Entries | Where-Object { $_.Name -eq $name } | Select-Object -First 1
            if (-not $entry) {
                Write-Warning "  $name not found in the archive"
                continue
            }
            try {
                [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, (Join-Path $scriptDir $name), $true)
                Write-Host "  updated $name"
                $updated++
            } catch {
                Write-Warning "  FAILED to write $name (running / read-only?): $($_.Exception.Message)"
            }
        }
    } finally {
        $zip.Dispose()
    }

    Write-Host "`nDone. $updated of $($targets.Count) executables updated to $($release.tag_name)."
    Write-Host "Only the .exe files are updated; if you copied any DLL stubs, they were not changed."
    if ($updated -ne $targets.Count) { $rc = 1 }
} catch {
    Write-Host ''
    Write-Error $_.Exception.Message -ErrorAction Continue
    $rc = 1
}

Write-Host $(if ($rc) { "`nUpdate FAILED. See the error above." } else { "`nUpdate finished successfully." })
Start-Sleep -Seconds 5
exit $rc
