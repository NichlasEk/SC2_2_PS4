# EutherPort for PS4 · Alpha 5l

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
`build-ps4/dist/`. The installer cannot build a game from a retail ISO or a
stock PC folder. The browser does file selection and transfer. A public
installer that generates the game package from user media still needs a
separate build pipeline.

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
validation and FTP readback check delivery. Booting the receiver on PS4 and
testing a fresh install on a separate console are still pending.
