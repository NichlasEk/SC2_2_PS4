# StarCraft II on PS4

[Svensk snabbstart](docs/START-SV.md)

Play the *Wings of Liberty* campaign with a controller, share command of an army in co-op, or face a friend in 1v1. This experimental port uses static recompilation of Base15405. PS4 and Linux clients can play together through [EutherSphere](https://github.com/NichlasEk/EutherSphere).

**[Download EutherPort 1.0 for Linux](https://github.com/NichlasEk/SC2_2_PS4/releases/tag/v1.0.0)** · [Installation](eutherport/README.md) · [Network guide](ONLINE.md) · [Melee maps](MELEE_MAPS.md) · [Campaign tests](MISSIONS.md)

**[Windows 11 x64 preview](eutherport/README.md#windows-11-preview)** · EutherPort 1.1 uses Ubuntu 24.04 on WSL 2. The linked guide covers setup and building the Windows ZIP from source.

## PS4 screenshots

| Simple64 · Terran base | EutherSphere · 1v1 lobby |
|:---:|:---:|
| [![Terran workers gathering minerals on Simple64][game]][game] | [![Terran host and Protoss guest in the online lobby][lobby]][lobby] |

Both screenshots were captured on the host PS4 during a match between two consoles. Select either image for the full resolution.

[game]: https://raw.githubusercontent.com/NichlasEk/SC2_2_PS4/main/docs/media/simple64-ps4.jpg
[lobby]: https://raw.githubusercontent.com/NichlasEk/SC2_2_PS4/main/docs/media/ps4-lobby.png

## Start from a DVD

Bring your own **US Wings of Liberty 1.0 DVD ISO** (enUS, 7,506,198,528 bytes). The game, shaders and maps are built locally. The current Battle.net client and other disc editions are unsupported. Version 1.0 covers the installer. The game port and online service remain experimental. See the [distribution inventory and notices](THIRD_PARTY_NOTICES.md).

**Windows 11** — Extract the Windows preview ZIP. If needed, run `Enable-WSL.cmd` as administrator and finish Ubuntu setup. Double-click `Install.cmd` and choose your ISO in the Windows file picker. Keep the console open while Firefox shows progress. After verification, continue at step 3 below.

**Linux** — Start at step 1.

1. Extract the **Linux installer** on a Linux x86-64 PC. Install the [build requirements](eutherport/README.md#linux-requirements), including OpenOrbis. Allow at least 45 GB of free space.
2. Run `./install.sh` from the extracted directory. The first run downloads and builds the pinned dependencies. In Firefox choose **Install from DVD** and select your ISO. Keep the terminal open. Build time depends on the CPU, RAM and drive.
3. For an FTP install, close the game, enable GoldHEN FTP on a trusted LAN, enter the console address and select **Install to PS4**. Install `StarCraft2-PS4-Local.pkg` in GoldHEN Package Installer.
4. For a USB and browser install without FTP, follow [the PS4 receiver instructions](eutherport/README.md#without-ftp). The installer creates the PS4 receiver and game package locally.

Campaign and co-op use the DVD missions. **1v1 and Skirmish need [additional Melee maps](MELEE_MAPS.md)**. For your first match, try Simple64_WoL. Use matching builds and maps on all machines.

## Play together

Start one companion on a Linux computer per network. Install Python 3.11+, Git, make and a C compiler. From the project root, clone the companion next to this checkout and build it once.

```sh
git clone https://github.com/NichlasEk/EutherSphere.git ../EutherSphere
make -C ../EutherSphere
```

| Where you play | What to run on the companion | Lobby setting |
| --- | --- | --- |
| Same home network | `python3 tools/play-online.py relay` | LAN |
| Different networks | [Start the online bridge below](#online-bridge) on each LAN | Online |

1. Select **Multiplayer** for 1v1 or **Co-op** to share one side in a campaign mission. **Square** on PS4 or **N** on Linux switches between LAN and Online.
2. The host chooses **Create with code**, a map or mission and **Create room**. Share the four digits. The other player selects **Join with code**, the same map or mission and **Join room**.
3. For a live co-op spectator, choose **Watch with code** and **Watch match** before both players are ready. The viewer needs a matching installation. Late joins are unsupported.
4. Both players confirm **Ready**. Keep the companion running. A slower console can take over a minute to load.
5. For a rematch, press **L3 + R3** on PS4 and choose **Rematch** on both machines. Invite spectators again, then confirm **Ready**. The same menu lets you return to the main menu. Unsaved progress will be lost.

### Online bridge

Run these commands from the project root. Each network needs one shared bridge. Two consoles on the same LAN can share it.

```sh
python3 -m venv .venv
. .venv/bin/activate
python3 -m pip install -r ../EutherSphere/online/requirements.txt
python3 tools/play-online.py bridge --remote apothictech.se
```

The bridge connects outbound over WSS on port 443. Keep FTP, the installer and relay discovery on your trusted LAN. Room codes identify sessions and provide no privacy guarantee. This community service is experimental. See [ports, Linux clients and troubleshooting](ONLINE.md).

## Test status

A Linux build from the US DVD produced a game package that the tester launched on a physical PS4. Two PS4 consoles previously played Simple64 on the same LAN via the online relay. The guest took over a minute to load. Both players reported smooth gameplay after joining.

The 1.0 installer artwork and repackaged receivers still need a console test. A match across two separate internet connections is also pending.

[Hardware and sync notes](tests/MULTIPLAYER.md) · [Installer experiments](eutherport/EXPERIMENT.md) · [Campaign tracker](MISSIONS.md)

StarCraft II and Wings of Liberty are trademarks of Blizzard Entertainment. This independent project is unaffiliated with Blizzard Entertainment or Sony. Keep your ISO, generated code, game package and graphics packs local.
