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
setlocal DisableDelayedExpansion
REM ============================================================================
REM  spice2x updater  -  updates spice.exe, spice64.exe and spicecfg.exe in
REM  this folder to the latest spice2x release from GitHub. Also replaces
REM  this batch file with the selected build's updater, if included.
REM
REM  usage: update_spice.bat [stable, beta or nightly]
REM  without a channel, use the arrow keys to choose, Enter to confirm,
REM  or Esc to cancel.
REM  make sure spice/spicecfg are NOT running before updating.
REM ============================================================================

REM expose the script path and channel to the embedded PowerShell
set "SPICE_DIR=%~dp0"
set "SPICE_UPDATER=%~f0"
set "SPICE_CHANNEL=%~1"

REM parse the exit command before PowerShell replaces this batch file
setlocal EnableDelayedExpansion
(
    powershell -NoProfile -ExecutionPolicy Bypass -Command "$m='#___'+'PS'+'___'; $code=((Get-Content -LiteralPath $env:SPICE_UPDATER -Raw) -split $m)[-1]; Invoke-Expression $code"
    exit /b !errorlevel!
)

#___PS___
HEADER
	cat "$PS_BODY"
} | sed -e 's/\r$//' -e 's/$/\r/' > "${OUT_DIR}/update_spice.bat"
echo "  generated ${OUT_DIR}/update_spice.bat"
