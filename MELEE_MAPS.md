# Adding Custom 1v1 Skirmish / Melee Maps (`SC2_2_PS4`)

The original *StarCraft II: Wings of Liberty* 1.0 (`Base15405`) disc only shipped with the single-player campaign maps; official Melee/Ladder maps were downloaded from Battle.net.

To play **1v1 Skirmish** (PC vs PS4 over [EutherSphere](https://github.com/NichlasEk/EutherSphere) or solo), you can convert Blizzard's official free `s2client-proto` Melee map packs—or any modern `.SC2Map`—into *Wings of Liberty 1.0* (`Base15405`) format using [`tools/convert_melee_wol.py`](tools/convert_melee_wol.py).

## Quick Start

1. **Download Blizzard's official free Melee map pack** (from Blizzard's `s2client-proto` distribution):
   ```bash
   curl -fSL https://blzdistsc2-a.akamaihd.net/MapPacks/Melee.zip -o Melee.zip
   ```

2. **Convert to Wings of Liberty 1.0 (`Base15405`) format:**
   ```bash
   # Convert all maps in a .zip pack (default Blizzard EULA password: iagreetotheeula)
   python3 tools/convert_melee_wol.py Melee.zip

   # Or convert a single .SC2Map file or folder of maps
   python3 tools/convert_melee_wol.py MyCustomMap.SC2Map
   ```

3. **Optional — upload directly to your PS4 via GoldHEN FTP:**
   ```bash
   python3 tools/convert_melee_wol.py Melee.zip --ps4-ip 192.168.32.242
   ```

## Automatic Discovery in the PS4 Lobby

Whenever you open the in-game PS4 Overlay (`OPTIONS`), it automatically scans `/data/sc2/Maps/Melee/` for all `*.SC2Map` folders and files and adds them to the top of the **MAP** selector as `1V1 <MAP NAME> (MELEE)`—no recompilation needed!

## What the Converter Does

- Extracts the MPQ `.SC2Map` into an unpacked `.SC2Map/` folder (natively supported by `Base15405`).
- Rewrites `DocumentInfo` and `DocumentHeader` dependencies to `Liberty.SC2Mod` + `LibertyMulti.SC2Mod`.
- Downgrades `MapInfo` (`v39` → `v24`), `t3CellFlags` (`v102` → `v101`), and `t3Terrain.xml` (`v114` → `v110`, 8 WoL blend textures).
- Maps HotS/LotV tilesets (`ShakurasTemple`, `ShakurasCity`, etc.) and unit IDs (`MineralField750` → `MineralField`) to valid WoL 1.0 equivalents, and injects `GameSetLighting(..., 0.0);` into `MapScript.galaxy`.
