# EutherPort for PS4

## Install from a US DVD

EutherPort 1.0 builds your PS4 files on a Linux PC from one
**Wings of Liberty 1.0 US DVD ISO** (enUS, 7,506,198,528 bytes).
Use a fresh extraction of the Linux installer. The first run downloads
source dependencies. All game data stays on your machines. The [Linux archive](../THIRD_PARTY_NOTICES.md) builds the PS4 packages locally.

### Windows 11 preview

EutherPort 1.1 preview runs the DVD build in Ubuntu 24.04 on WSL 2.
A resumed Windows build produced both packages and verified all 42 local
files. A clean run of the revised ZIP is pending.
The published Linux 1.0 archive does not contain this preview.

1. Extract the entire Windows preview ZIP. Allow 60 GB free on the Windows
   drive hosting Ubuntu plus space for your original ISO.
2. If needed, run **Enable-WSL.cmd** as administrator, restart if requested,
   then open Ubuntu 24.04 once and create a user. See the
   [Microsoft WSL guide](https://learn.microsoft.com/windows/wsl/install).
3. Double-click **Install.cmd** as your regular user. Choose your own US DVD
   ISO in the Windows file picker. Setup installs Ubuntu
   build packages with sudo and prepares a local SDK and shader compiler.
   Enter your Ubuntu password when prompted. Keep the console open.
4. Wait for verification in Firefox. If it does not open, use the printed
   local address. Follow the FTP steps below.

See [Windows setup and USB access](windows/README.txt). To build the ZIP
on Linux from a Git revision containing these files, run
`bash eutherport/windows/package.sh` with Git, Python, zip and unzip installed.
The ZIP and SHA-256 file appear in `build-ps4/dist/`.

### Linux requirements

Use Linux x86-64, Python 3.11 or newer with Mako and PyYAML, Git, Bash,
GNU make and coreutils, patch, CMake, Ninja, clang/LLVM with lld and llvm-ar,
a C++17 compiler, glslang development files and glslangValidator.
Install the [OpenOrbis toolchain](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain)
with executable `bin/linux/PkgTool.Core` and `bin/linux/create-fself`.
The default SDK directory is `/opt/openorbis/OpenOrbis/PS4Toolchain`.
Export `OO_PS4_TOOLCHAIN` for another location. Use Firefox for web setup.
The test machine used glslang 16.6.0 and clang 23.1.5. Different shader
compiler versions may fail the graphics checksum check.

Reserve at least 45 GB on the PC and enough PS4 storage for about 9.5 GB
of data, the game package and temporary replacements. Use a writable drive
that supports files over 4 GB. CPU, RAM and disk speed affect build time.
The setup script builds dependencies in `build-ps4/eutherport-deps/`.
Set `SC2_JOBS=2` for lower parallelism when building those dependencies.

### PC installer over FTP

From the project directory run `./install.sh`. Keep the terminal open.
In Firefox choose **Install from DVD** and select your ISO. Ctrl+L lets
you enter a path directly, and Ctrl+H shows hidden directories. The PC
checks the DVD archive, rebuilds 39 files, compiles graphics and builds
the game. Wait for verification. A [Melee folder](../MELEE_MAPS.md)
is optional and only needed for 1v1 and Skirmish.

Close the game. Enable GoldHEN FTP on the trusted LAN, enter the console
address and choose **Install to PS4**. Existing data may be replaced.
Keep a backup. Install `StarCraft2-PS4-Local.pkg` in GoldHEN Package
Installer. Disable FTP when finished.

### Without FTP

Build the media on Linux from the same directory.

```sh
./install.sh "/path/to/StarCraft II - Wings of Liberty (USA).iso"
```

On a fresh build the kit is under `build-ps4/eutherport-iso/release/`.
The terminal prints the selected location if a verified kit was reused.
Choose **one** receiver. Both use the same installer title ID, EPRT00007.

- **Paired receiver** (recommended for maps). Install the generated
  `EutherPort-SC2-Installer-Local.pkg` via USB. Launch it, open the
  address on the TV in Firefox and choose the generated `Local` folder.
  This sends the game package, graphics, data and any converted maps.
  When verification finishes, close EutherPort and install
  `StarCraft2-PS4-Local.pkg` from GoldHEN Package Installer.
- **Optional data receiver** (campaign and co-op). Build it as described below. Install
  `EutherPort-SC2-Data-1.0.pkg` via USB. Open the TV address on your PC,
  normally `http://<PS4-IP>:8080`. In Firefox select both
  `Local/sc2/sc2-spirv.pak` and `Local/sc2/sc2-gcn.pak` together,
  then select the original ISO. The browser rebuilds the disc archives.
  After 41 files verify, install `Local/pkg/StarCraft2-PS4-Local.pkg`
  separately from USB. This receiver accepts data only.

Leave the browser tab open. Verification can take several minutes per large
archive. After interruption restart the receiver and repeat your selection.
Completed files are rechecked. The current partial file restarts.

### Building the optional data receiver from source

Run `./eutherport/setup-deps.sh` first. With Emscripten activated, run
`bash eutherport/browser/build-reader.sh` followed by
`EUTHERPORT_ROOT="$PWD/build-ps4/eutherport-deps/OrbisRecompProvisioner" python3 eutherport/build_public.py`.
The output is in `build-ps4/eutherport-public/`. Keep generated game
packages, paired builds and all local media private.

## Advanced FTP transfer · Linux and Windows 11

Use a trusted LAN and your private `release` directory containing
`media.json` and `Local/`. Both launchers use Python 3.11 or later and
verify the complete file inventory before serving the transfer page.
On Linux run `tools/eutherport-installer/launch.sh --release /path/to/release`.
On Windows 11 drag the release directory onto
`tools\eutherport-installer\launch.cmd` in the checkout. The Windows
launcher is experimental and requires Python on PATH or the py launcher.
Open the displayed loopback address in Firefox. Check the PS4 address,
enable GoldHEN FTP and choose **Install to PS4**. This can overwrite
game data. Then install `StarCraft2-PS4-Local.pkg` on the console.

## Advanced FTP installation from the original DVD · Linux

Use the PC web installer with the **US Wings of Liberty 1.0 DVD ISO**
(7,506,198,528 bytes). No disc mount, Windows installation or Wine is needed.
The browser reads the disc and the local Linux process does the build.
The separate private console trial is described above.

1. Install the Linux build dependencies below and Git. Set `PS4_STACK`,
   `EUTHERPORT_ROOT` and `OO_PS4_TOOLCHAIN` as shown below. For skirmish,
   set `SC2_MELEE_DIR` to the directory containing the four original maps
   before the first build. These extra maps are separate from the DVD.
2. Run `./eutherport/web.sh` from the checkout. The first run downloads
   [StormLib](https://github.com/ladislav-zezula/StormLib) at a pinned
   revision and builds the reader locally. Keep the terminal open.
3. In Firefox under **Install from DVD**, select the ISO. Ctrl+L lets
   you enter a path directly, and Ctrl+H shows hidden directories.
   The page shows progress as the installer checks the game archive,
   reconstructs the 39 game files and prepares the PS4 package.
4. After verification, check the console address and enable GoldHEN FTP
   on a trusted LAN. **Dry-Run** simulates the transfer.
   **Install to PS4** writes the complete game data and Local package.
   Existing game files can be replaced. Use a separate test console
   to preserve Alpha 5l. Close the game before transferring.
5. Install `StarCraft2-PS4-Local.pkg` from Package Installer on the PS4.

Allow around 45 GB of free space for a first build. Time depends on
CPU, memory and storage. Firefox sends only the game archive to the
loopback server. The helper validates its SHA-256 before processing it.
Output stays under `build-ps4/eutherport-iso/`. A matching Local build
can be reused after the inventory and every file have been checked.
To rebuild with different maps, move the existing `release` folders
under `eutherport-iso` and `eutherport-local` aside. Keep all output private.

## Build from your own game on Linux

This experimental source build uses your installed **Wings of Liberty 1.0,
enUS, Base15405** files. Select the directory containing `Versions`,
`Campaigns`, `Support` and `Mods`. See [the input list](retail-files.txt).
The tool checks SHA-256 for the executable and shader cache, and checks
presence and size for the remaining inputs. Use the web flow above for a DVD.
Current Battle.net installs are unsupported.

Use Python 3.11+, GNU cp, Bash, patch, CMake, Ninja, clang/LLVM with lld,
a C++17 compiler, glslang including headers, libraries and glslangValidator,
OpenOrbis with PkgTool.Core and create-fself, OrbisRecompProvisioner,
and a built OpenGNM stack with Vulkan-Headers, vulkan-ps4 and both host
and Orbis libpsbc libraries. The test machine used glslang 16.6.0 and
clang 23.1.5. Other compiler versions can produce different shader bytes.
The builder stops if any of the three graphics packs differs from 5l.
Allow at least 25 GB of free work space. Build time depends on CPU,
memory and disk speed. Leave the terminal open to follow the four stages.

Run `./eutherport/start.sh` with Zenity for folder pickers. In a Linux
picker press Ctrl+H for hidden directories or Ctrl+L to enter a path.
For terminal use, run from the project root and adjust these paths.

```sh
export OO_PS4_TOOLCHAIN=/opt/openorbis/OpenOrbis/PS4Toolchain
export PS4_STACK=/path/to/opengnm-stack
export EUTHERPORT_ROOT=/path/to/OrbisRecompProvisioner
./eutherport/start.sh "/path/to/StarCraft II" --check
./eutherport/start.sh "/path/to/StarCraft II" --maps "/path/to/Maps/Melee" -j 6
```

Omit `--maps` for campaign and co-op. Skirmish requires your original
Simple64, Simple96, Simple128 and Flat64 .SC2Map archives in the selected
folder. Use the same converted maps on both peers. Simple64 matched the
retained test kit. The other three conversions differed.

The PC generates the game code, graphics and two PS4 packages locally.
Firefox handles transfer. Keep all output private. The source builder
does not upload files or modify your original game. Move a previous
`release` folder aside before rebuilding.

1. Open `build-ps4/eutherport-local/release/`. Install
   `EutherPort-SC2-Installer-Local.pkg` on a test console and launch it.
2. Open the LAN address shown on TV in Firefox. Choose the entire
   **Local** folder next to the installer and start the transfer.
3. After verification, close the receiver and install
   `StarCraft2-PS4-Local.pkg` through Package Installer.

**Local uses the same title IDs and data directory as Alpha 5l.** Installing
it can replace the existing game and data. Use a separate test console
to keep the reference setup intact. The original source tree used for
development had previously prepared audio archives. Stock archive audio
and the Local build on hardware still need verification.

## Developer reference builds

## Private single-ISO test · EPRT00007

Keep this build local. It contains a compiled game package and both PS4
shader packs. Its disc input is the **US Wings of Liberty 1.0 DVD ISO**
(7,506,198,528 bytes). The inventory covers campaign and co-op. Skirmish
requires separate maps that are absent from this DVD.

1. Install and launch **EutherPort-SC2-Private-ISO.pkg** on a test console.
2. On the same trusted LAN open the TV address in Firefox and choose
   **Choose ISO and install**. Leave the tab open. Firefox checks the disc
   archive and builds the files. Large archives can take several minutes
   each, depending on CPU, disk speed and network speed.
3. Wait for 42 verified files. If interrupted, open the page again and
   select the ISO. Completed files are rechecked and the partial file restarts.
4. Close EutherPort. Use GoldHEN Package Installer to install
   **StarCraft2-PS4-Local-MenuFix.pkg**. It uses the same game title ID
   as previous local builds. Test the menu, campaign and co-op.

The 42 files total 9.50 GB. Allow additional space for the installer,
installed game and any files being replaced. The ISO stays on the PC.
[Build steps and test boundaries](EXPERIMENT.md#private-single-iso-receiver).

## Retained Alpha 5l kit

This private LAN installer uses two separate PS4 titles. The **EPRT00007**
receiver serves a Swedish and English setup page. The **SCTW00001** game
is the exact Alpha 5l package tested on hardware. Updating the receiver
leaves the game installed.

## Install from a prepared PC

1. Close the game. Install `EutherPort-SC2-Installer-Alpha5l.pkg` from
   GoldHEN Package Installer and launch **EutherPort - StarCraft II Installer**.
2. On a PC on the same trusted LAN, open the HTTP address shown on the TV
   in Firefox. The receiver uses port 8080. Keep it on the LAN.
3. Choose **Select Game Folder** and select the entire
   `build-ps4/eutherport/Alpha5l` folder. It contains `sc2/` and `pkg/`.
   In the Linux folder chooser, Ctrl+L lets you paste the absolute path.
   Ctrl+H shows hidden directories.
4. Check the file count and total size. The test inventory contains 171 files
   (9.53 GB). Choose **Start PS4 Installation**. Keep Firefox and the receiver
   open until verification completes. Triangle mutes the TV music.
5. Close the receiver. In GoldHEN Package Installer select
   `StarCraft2-PS4-Online-Alpha5l.pkg` if Alpha 5l is not already installed.
   Start the game. See [Online setup](../ONLINE.md) for the separate PC bridge.

The console checks existing files by size and SHA-256. A matching file is
skipped. A replacement must pass SHA-256 before its temporary file is renamed.
Allow space for the new files, the installed package and a temporary copy of
the largest file being repaired. A large archive may take several minutes to
verify depending on the drive. After interruption, reopen the page and select
the same folder. Completed files are checked again. A partial file restarts
from the beginning. Saves, user preferences and launch arguments are outside
the inventory.

## Prepare a private test kit on Linux

This build requires the local, prepared Base15405 game tree, converted Melee
maps, both full PS4 shader packs and the retained game package in
`build-ps4/dist/`. This older path pins the retained game package.

Use Python 3.11+, GNU cp, CMake, Ninja, OpenOrbis and OrbisRecompProvisioner.
From the repository root run

```sh
python3 eutherport/build_installer.py --provisioner /path/to/OrbisRecompProvisioner
python3 tests/eutherport_installer.py
```

The first build creates a private copy under `build-ps4/eutherport/Alpha5l`,
using filesystem reflinks when available. Budget up to 10 GB of free PC
storage for that copy. Time depends on disk speed and CPU. Subsequent builds
reuse the inventory. To prepare new inputs, move the previous Alpha5l folder
aside before rebuilding. The game package must match the pinned SHA-256 in
[prepare.py](prepare.py).

The receiver package in `build-ps4/dist/` contains the installer, its UI,
music, runtime support and file inventory. Keep both packages, the prepared
folder and all local game files private. The [FTP tool](../tools/eutherport-installer/)
remains available for development.

## Test coverage

Firefox on Linux transferred the full inventory to the host build of the
receiver. The synthetic host test exercises an incomplete install, a corrupt
same-size replacement, verified resume and save preservation. Package
validation and FTP readback check delivery. The private ISO receiver ran on a
separate PS4 with an empty game data directory. All 42 expected files
were present with matching sizes and the game PKG passed SHA-256 readback.
