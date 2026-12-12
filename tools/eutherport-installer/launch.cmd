@echo off
setlocal
set "EUTHERPORT_NO_BROWSER=1"
set "PYTHONUTF8=1"
set "MEDIA=%~1"
if not defined MEDIA set "MEDIA=%~dp0..\..\build-ps4\eutherport-local\release"
if not exist "%MEDIA%\media.json" (
    echo Drop the release folder containing media.json and Local onto launch.cmd.
    pause
    exit /b 1
)
where py >nul 2>nul
if errorlevel 1 (
    python "%~dp0server.py" --release "%MEDIA%"
) else (
    py -3 "%~dp0server.py" --release "%MEDIA%"
)
if errorlevel 1 pause
