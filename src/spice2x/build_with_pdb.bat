@echo off
setlocal
set "mode=-r"
if /i "%~1"=="-d" (
    set "mode=-d"
) else if not "%~1"=="" goto usage
if not "%~2"=="" goto usage

cd /d "%~dp0" || exit /b 1
set "converter=external\cv2pdb\cv2pdb.exe"
if not exist "%converter%" (
    echo ERROR: Install cv2pdb at %converter% before building with PDBs. >&2
    exit /b 1
)

call build_docker.bat %mode% -n
if errorlevel 1 exit /b %errorlevel%

rem keep the original executable names so spicecfg can find spice.exe
set "out=bin\spice2x"
mkdir "%out%\pdb" || exit /b 1
for %%F in (spice spice64 spicecfg) do (
    echo Generating %%F.pdb...
    "%converter%" "%out%\%%F.exe" "%out%\pdb\%%F.exe" "%out%\pdb\%%F.pdb" || exit /b 1
)
exit /b 0

:usage
echo Usage: %~nx0 [-d] >&2
exit /b 1
