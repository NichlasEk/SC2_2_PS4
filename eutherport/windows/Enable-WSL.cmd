@echo off
echo This installs Microsoft WSL and Ubuntu 24.04. Run as administrator.
echo Windows may ask you to restart. See README.txt for the next steps.
pause
"%SystemRoot%\System32\wsl.exe" --install -d Ubuntu-24.04
if errorlevel 1 (
    echo Installation did not complete. Check the Windows message above.
    echo If Windows requested a restart, restart and run Enable-WSL.cmd again.
    pause
    exit /b 1
)
echo If Windows requested a restart, restart and run Enable-WSL.cmd again
echo if Ubuntu-24.04 is missing. The first run may only enable WSL.
echo Once Ubuntu is ready, create your Linux user if prompted, then run Install.cmd.
pause
