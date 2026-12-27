$ErrorActionPreference = 'Stop'
$repo = 'spice2x/spice2x.github.io'
$channels = @('stable', 'beta', 'nightly')

function Get-ChannelRelease($name, $headers) {
    Write-Host "Querying latest $name release..."
    $endpoint = "https://api.github.com/repos/$repo/releases"
    $url = if ($name -eq 'beta') { "${endpoint}?per_page=1" } else { "$endpoint/latest" }
    $response = Invoke-RestMethod -Headers $headers -Uri $url
    $release = @($response)[0]
    if (-not $release.tag_name) { throw "No $name release version found." }
    return $release
}

function Update-Updater($zip, $entryPrefix, $path) {
    $entry = $zip.GetEntry("${entryPrefix}extras/updater/update_spice.bat")
    if (-not $entry -or -not $entry.Length) { return }

    # stage beside the running batch file so a failed extraction leaves it intact
    $temp = Join-Path ([IO.Path]::GetDirectoryName($path)) ([IO.Path]::GetRandomFileName())
    try {
        [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $temp, $false)
        # PowerShell 5.1 converts $null to an empty backup path
        [IO.File]::Replace($temp, $path, [NullString]::Value)
        Write-Host "  updated $path"
    } finally {
        [IO.File]::Delete($temp)
    }
}

function Select-ReleaseChannel($stableTag, $betaTag) {
    $selection = 0
    $labels = @("Stable ($stableTag)", "Beta ($betaTag)", 'Nightly (untested)')
    [Console]::WriteLine()
    [Console]::WriteLine('Choose a release channel:')
    while ($true) {
        for ($i = 0; $i -lt $labels.Count; $i++) {
            if ($i) { [Console]::WriteLine() }
            $marker = if ($selection -eq $i) { '>' } else { ' ' }
            [Console]::Write("$marker $($labels[$i])")
        }

        switch ([Console]::ReadKey($true).Key) {
            { $_ -in 'UpArrow', 'LeftArrow' } { if ($selection -gt 0) { $selection-- } }
            { $_ -in 'DownArrow', 'RightArrow' } {
                if ($selection -lt $labels.Count - 1) { $selection++ }
            }
            'Enter' {
                [Console]::WriteLine()
                return $channels[$selection]
            }
            'Escape' {
                [Console]::WriteLine("`nUpdate cancelled.")
                return
            }
        }
        [Console]::SetCursorPosition(0, [Console]::CursorTop - ($labels.Count - 1))
    }
}

$scriptDir = if ($env:SPICE_DIR) { $env:SPICE_DIR } elseif ($PSScriptRoot) { $PSScriptRoot } else { (Get-Location).Path }
Write-Host '=== spice2x updater ==='
Write-Host "Target folder: $scriptDir`n"

$channel = $env:SPICE_CHANNEL
if ($channel -and $channel -notin $channels) {
    [Console]::Error.WriteLine('Usage: update_spice.bat [stable, beta or nightly]')
    exit 2
}
if (-not $channel -and ([Console]::IsInputRedirected -or [Console]::IsOutputRedirected)) {
    [Console]::Error.WriteLine('Specify stable, beta or nightly outside an interactive console.')
    exit 2
}

$targets = @('spice.exe', 'spice64.exe', 'spicecfg.exe')
$rc = 0
try {
    [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
    $headers = @{ 'User-Agent' = 'spice2x-updater'; 'Accept' = 'application/vnd.github+json' }

    $release = $null
    if (-not $channel) {
        $stable = Get-ChannelRelease stable $headers
        $beta = Get-ChannelRelease beta $headers
        $channel = Select-ReleaseChannel $stable.tag_name $beta.tag_name
        if (-not $channel) { exit 0 }
        if ($channel -eq 'stable') { $release = $stable }
        if ($channel -eq 'beta') { $release = $beta }
    }

    if ($channel -eq 'nightly') {
        $version = 'the latest nightly build'
        $entryPrefix = 'spice2x/'
        $downloadUrl = "https://nightly.link/$repo/workflows/ci/main/spice2x-ci.zip"
        Write-Host 'Nightly build (untested)'
    } else {
        if (-not $release) { $release = Get-ChannelRelease $channel $headers }
        $asset = $release.assets | Where-Object {
            $_.name -like 'spice2x-*.zip' -and $_.name -notlike '*-full.zip'
        } | Select-Object -First 1
        if (-not $asset) { throw 'No .zip asset found in the release.' }
        $version = $release.tag_name
        $entryPrefix = ''
        $downloadUrl = $asset.browser_download_url
        $suffix = if ($release.prerelease) { ' [pre-release]' }
        Write-Host "Latest release: $version$suffix  (asset: $($asset.name))"
    }

    # Windows PowerShell 5.1 exposes .Content as a string, so read the raw bytes.
    Write-Host 'Downloading...'
    $stream = (Invoke-WebRequest -Headers $headers -Uri $downloadUrl -UseBasicParsing).RawContentStream
    $stream.Position = 0

    # PowerShell 7 already has these types and no longer resolves FileSystem by name.
    if (-not ('System.IO.Compression.ZipFile' -as [type])) {
        Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
    }
    $zip = [IO.Compression.ZipArchive]::new($stream)
    try {
        $updated = 0
        foreach ($name in $targets) {
            $entry = $zip.GetEntry("$entryPrefix$name")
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
        if ($env:SPICE_UPDATER) {
            Update-Updater $zip $entryPrefix $env:SPICE_UPDATER
        }
    } finally {
        $zip.Dispose()
    }

    Write-Host "`nDone. $updated of $($targets.Count) executables updated to $version."
    Write-Host "If you copied any DLL stubs, they were not changed."
    if ($updated -ne $targets.Count) { $rc = 1 }
} catch {
    Write-Host ''
    Write-Error $_.Exception.Message -ErrorAction Continue
    $rc = 1
}

Write-Host $(if ($rc) { "`nUpdate FAILED. See the error above." } else { "`nUpdate finished successfully." })
Start-Sleep -Seconds 5
exit $rc
