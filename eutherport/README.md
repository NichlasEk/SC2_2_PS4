# EutherPort · StarCraft II: Wings of Liberty PS4 (`EPRT00007`)

Zero-copyright PS4 installer following `OrbisRecompProvisioner/EUTHERPORT_GUIDE.md` for `SCTW00001` (*StarCraft II: Wings of Liberty PS4*).

## Contents (0 bytes copyrighted game code/data)

- `assets/compose_sc2.py` — Generates 3 original 4-channel PAL ProTracker `.mod` tracks for the PS4 60 FPS Cracktro TV UI (`TrackerAudio`):
  - `assets/sc2-mar-sara.mod` — Space-western Terran groove (D minor, ~100 BPM)
  - `assets/sc2-hyperion.mod` — Heroic Hyperion orbital march (E minor, ~125 BPM)
  - `assets/sc2-zero-hour.mod` — High-energy Zerg defense chiptune (E minor, ~142 BPM)
- `installer/site.html` — Bilingual (**SV / EN**, persisted in `localStorage.eutherport_lang`) single-page web UI served by the PS4 installer:
  - **4-Track Web Audio Synth Jukebox** with autoplay + first-interaction unlock fallback and live 16-band `AnalyserNode` FFT equalizer.
  - **Built-in *Hold Zero Hour* Bunker Defense Arcade Game** (HTML5 Canvas) to play while 64 lifted C99 chunks compile in WASM and 7.2 GB of legal game assets stream over LAN.
  - **EutherPort Provisioner Client** wired to `/status`, `/has?path=...&size=...` (fast resume), and `/upload/file?path=...`.

## Assigned Title IDs

- **Installer PKG:** `EPRT00007`
- **Game PKG:** `SCTW00001` (`/data/sc2/`)

## Complementary Local Dev Deployer

For quick local PC → PS4 GoldHEN FTP deployment during development (also 0-copyright), see `tools/eutherport-installer/launch.sh`.
