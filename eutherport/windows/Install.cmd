@echo off
setlocal DisableDelayedExpansion
title EutherPort 1.1 preview - StarCraft II for PS4
pushd "%~dp0" || exit /b 1
if not exist "source.tar.gz" goto missing
echo Select your US Wings of Liberty 1.0 DVD ISO. Cancel closes setup.
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -STA -Command ^
  "$ErrorActionPreference='Stop'; Add-Type -AssemblyName System.Windows.Forms;" ^
  "$picker=New-Object Windows.Forms.OpenFileDialog; $picker.Title='EutherPort - Choose your US Wings of Liberty 1.0 DVD ISO'; $picker.Filter='DVD image (*.iso)|*.iso';" ^
  "while ($true) { if ($picker.ShowDialog() -ne 'OK') { exit 0 }; if ((Get-Item -LiteralPath $picker.FileName).Length -eq 7506198528) { break }; [void][Windows.Forms.MessageBox]::Show('Select the original US Wings of Liberty 1.0 ISO (7,506,198,528 bytes).','Unsupported DVD') };" ^
  "$env:EP_DVD=$picker.FileName; $env:EP_READER=Join-Path $PSHOME 'powershell.exe'; $env:WSLENV='EP_DVD:EP_READER/p:EP_FIREFOX/p:'+$env:WSLENV;" ^
  "$env:EP_FIREFOX=@($env:ProgramFiles, ${env:ProgramFiles(x86)}, $env:LOCALAPPDATA) | ForEach-Object { Join-Path $_ 'Mozilla Firefox\firefox.exe' } | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1;" ^
  "Write-Host 'Selected DVD:' $picker.SafeFileName; & ($env:SystemRoot+'\System32\wsl.exe') -d Ubuntu-24.04 --cd $PWD.Path --exec bash ./setup.sh; exit $LASTEXITCODE"
if not errorlevel 1 exit /b 0
echo.
echo Setup stopped. Check the message above.
echo If Ubuntu-24.04 is missing, run Enable-WSL.cmd as administrator,
echo restart Windows if requested, then open Ubuntu 24.04 once before retrying.
echo See README.txt for details.
pause
exit /b 1
:missing
echo Extract the entire Windows ZIP before running Install.cmd.
pause
exit /b 1
