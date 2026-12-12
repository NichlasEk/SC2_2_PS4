# StarCraft II on PS4

An experimental static recompilation of *StarCraft II: Wings of Liberty* (Base15405) for PlayStation 4 and Linux. Play campaign missions with a controller, or use [EutherSphere](https://github.com/NichlasEk/EutherSphere) for 1v1, co-op and spectating.

## Two PS4 consoles on Simple64

| EutherSphere Online lobby | Terran base in play |
|:---:|:---:|
| [![Terran host and Protoss guest in the same Simple64 lobby](docs/media/ps4-lobby.png)](docs/media/ps4-lobby.png) | [![Six Terran workers gathering minerals near the command center](docs/media/simple64-ps4.jpg)](docs/media/simple64-ps4.jpg) |

**[Download the PS4 gameplay clip](docs/media/simple64-ps4.mp4?raw=true)** · 28 seconds · 720p · MP4 · 12 MB · silent

Both views come from the host PS4 during an Alpha 5c match. The consoles shared a home network and connected to the public relay at `apothictech.se` through one EutherPort bridge. The guest took over a minute to load. Once both players were in, they reported smooth gameplay.

## Playtest guide

Bring a matching game installation. Game data and PS4 packages are kept outside this repository.

- **[EutherPort](eutherport/README.md)** targets a PS4-hosted installer with direct DVD selection in a browser. This flow is in development. Advanced FTP transfer supports prepared Local kits, with a Linux launcher and an experimental Windows 11 launcher.
- **[Installation and multiplayer](ONLINE.md)** covers EutherPort, LAN and Online setup. Press **Square** on PS4 or **N** on Linux to switch between LAN and Online.
- **[Campaign mission tracker](MISSIONS.md)** lists hardware test results, performance and missions awaiting a retest.
- **[Melee maps](MELEE_MAPS.md)** explains how to prepare matching maps for both players.
- **[Multiplayer tests](tests/MULTIPLAYER.md)** documents synchronization checks, rematches and hardware results.
