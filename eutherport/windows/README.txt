EutherPort 1.1 preview | Windows 11 x64 | StarCraft II for PS4

This preview uses Ubuntu 24.04 under WSL 2. A resumed DVD build verified all 42
local files. A clean run of the revised ZIP is pending.
No VirtualBox, Windows Python or separate Linux PC is needed. Use Firefox
on Windows. You need internet for setup and your own US Wings of Liberty
1.0 DVD ISO (enUS, 7,506,198,528 bytes). Keep at least 60 GB free on
the drive that stores Ubuntu, in addition to the ISO. Build time varies
with CPU, memory and storage speed. The first run can take a long time.

1. Extract the entire ZIP to a local folder using Extract All.
2. If you already have Ubuntu-24.04 on WSL 2, skip to step 3. Otherwise
   right-click Enable-WSL.cmd and select Run as administrator. This runs
   wsl --install -d Ubuntu-24.04. Restart if requested. Open Ubuntu 24.04
   from Start and create a Linux username and password. If Windows only
   installed WSL, run Enable-WSL.cmd again. Check with wsl -l -v.
   Microsoft guide: https://learn.microsoft.com/windows/wsl/install
3. Double-click Install.cmd as your normal user. Select your own US DVD
   ISO in the Windows file picker. Cancel exits setup. Enter your Ubuntu password
   if prompted. Setup installs compiler packages in that Ubuntu instance,
   downloads verified OpenOrbis and glslang archives and builds the tools.
   The SDK uses a private copy of Debian libssl1.1 for local packaging.
4. Keep the console open and the selected drive connected. Firefox opens
   when setup is ready. If needed, copy the printed local address into
   Firefox. The installer reads and verifies the selected ISO on this PC.
   You can select another ISO in Firefox if the first one fails.
5. Back up PS4 data first. Close the game, enable GoldHEN FTP on a trusted
   LAN, enter the PS4 address and choose Install to PS4. Existing files may
   be overwritten. Install StarCraft2-PS4-Local.pkg in GoldHEN Package
   Installer. Disable FTP when done. Press Ctrl+C to stop the PC installer.

For USB, open the printed build directory via File Explorer under Linux,
Ubuntu-24.04, home, your Ubuntu username, .local, share, eutherport-sc2,
then the printed hash folder and build-ps4/eutherport-iso/release.
For the paired receiver see eutherport/README.md in the build directory.
Keep the generated packages and game files private.

Rerun Install.cmd to reuse the same build. Stop setup before moving any
files. The build cache stays in ~/.local/share/eutherport-sc2 in Ubuntu
even if you delete the Windows ZIP. Each source version has its own folder.
Keep saves and anything you need before removing a cache manually.
