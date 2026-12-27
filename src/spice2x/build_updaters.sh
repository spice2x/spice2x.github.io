#!/usr/bin/env bash

# builds a standalone updater .bat with a batch header followed by the
# PowerShell body from update_spice.ps1 after the marker line.
#
# usage: build_updaters.sh OUT_DIR
#   OUT_DIR  directory to write update_spice.bat into

set -eu

if [ $# -lt 1 ]; then
	echo "usage: build_updaters.sh OUT_DIR" >&2
	exit 1
fi

SRC_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PS_BODY="${SRC_DIR}/update_spice.ps1"
OUT_DIR="$1"

[ -f "$PS_BODY" ] || { echo "error: $PS_BODY not found" >&2; exit 1; }

{
	cat <<'HEADER'
@echo off
setlocal
REM ============================================================================
REM  spice2x updater  -  updates spice.exe, spice64.exe and spicecfg.exe in
REM  this folder to the latest spice2x release from GitHub.
REM
REM  usage: update_spice.bat [stable, beta or nightly]
REM  without a channel, use the arrow keys to choose, Enter to confirm,
REM  or Esc to cancel.
REM  make sure spice/spicecfg are NOT running before updating.
REM ============================================================================

REM expose the script folder + channel to the embedded PowerShell, then run the
REM PowerShell part: re-read this file and execute everything after the marker.
set "SPICE_DIR=%~dp0"
set "SPICE_CHANNEL=%~1"
powershell -NoProfile -ExecutionPolicy Bypass -Command "$m='#___'+'PS'+'___'; $code=((Get-Content -LiteralPath '%~f0' -Raw) -split $m)[-1]; Invoke-Expression $code"
set "RC=%ERRORLEVEL%"
endlocal & exit /b %RC%

#___PS___
HEADER
	cat "$PS_BODY"
} | sed -e 's/\r$//' -e 's/$/\r/' > "${OUT_DIR}/update_spice.bat"
echo "  generated ${OUT_DIR}/update_spice.bat"
