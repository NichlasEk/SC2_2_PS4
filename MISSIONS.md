# StarCraft II: Wings of Liberty — PS4 Campaign Mission Status

Live compatibility & performance tracker for physical PS4 hardware (`sc2_recomp`, 4-core Jaguar render pool + Core 1 Vulkan RT + Core 5 FMOD Audio, `ce4d80f`).

**2026-12-12 · 29 of 29 missions verified on PS4.** Results span multiple builds.
Verification covers the gameplay described in each row. Full playthroughs are
recorded separately where confirmed.

## Alpha 5l retained playtest build

The player reported smooth gameplay in All In on 2026-12-12. The installed
package matched the retained Alpha 5l SHA-256. At frame 1,770 the queue had
discarded zero stereo frames and counted 33 underruns including loading.
The adaptive target returned to 4,096 frames after rising under load.
Keep this package as the EutherPort test baseline. A repeatable fresh
installation and a full campaign playthrough remain separate tests.

## Alpha 5k All In audio retest

On 2026-12-12 All In reached gameplay on physical PS4 with Alpha 5k.
The player reported improved sound. Through frame 1,114 (86.857 s), the
queue discarded zero stereo frames. It still ran dry under load. From
66.825 to 80.852 s the game averaged 10 fps and logged 97 new underruns.
The next six seconds added three underruns as the frame rate recovered.
This run confirms one successful load. Repeat launches remain untested.

## Alpha 5j All In loading retest

On 2026-12-12 the player reported a loading stall with Alpha 5j installed.
Audio production stayed at 167,952 stereo frames from 20.689 to 74.935 s
while AudioOut continued. There was no new crash entry. The earlier frame
65 report belongs to Alpha 5h. Retest loading and dialogue on Alpha 5k.

## Alpha 5h All In loading retest

On 2026-12-12 the installed Alpha 5h package stalled on frame 65 of All In
for at least 72 seconds after presentation. The earlier successful test
below still applies to its original build. Retest loading and gameplay on
Alpha 5i. During loading, the audio queue reported 173,075 dropped stereo
frames, two underruns and zero clipped samples at 21.042 s. These counts
include any silence. The cause of the stall remains open.

## Alpha 5c return to menu retest

On 2026-12-12, a player returned from a PS4 to PS4 Online match to the
main menu and reported a crash loading 11A Safe Haven. The bookmark
written 15 seconds before the crash named 11B Haven's Fall. Retest both
branches. The earlier hardware results below describe their original
builds. The joiner's campaign archive was repaired and all 172 files
passed SHA-256 readback. The campaign crash occurred on the other console.

The host recorded two rejected calls involving receiver 8, then an
unknown target 1 with receiver 5 at return PC 00ee1a0c. The frame had
EBP minus ESP equal to 84 bytes. Alpha 5d handles this specific callback
failure and records the selected campaign label on faults. The source of
the invalid receiver is still unknown.

Test 11A and 11B independently from a fresh start and after returning
from multiplayer. Record loading, unit movement and any new crash log
entries separately from mission completion.

## Tested Campaign Missions

| # | Mission | Map File | Status | Graphics | Steady / Avg FPS | Peak FPS | Avg Draws | Notes |
|---|---|---|---|---|---:|---:|---:|---|
| 01 | Liberation Day | `Campaign/TRaynor01.SC2Map` | ✅ Verified | Medium | ~20+ fps | — | ~800 | Played through full mission (`#8850` frames, 0 crashes) |
| 02 | The Outlaws | `Campaign/TRaynor02.SC2Map` | ✅ Verified | Medium | ~18–20 fps | — | ~950 | Verified on physical PS4 |
| 03 | Zero Hour | `Campaign/TRaynor03.SC2Map` | ✅ Verified | **High** | **19.52 fps** (`51.24 ms`) | **20.68 fps** | ~1,047 | Primary benchmark map; `4.70 ms/100d` record; 2,500+ frames, 0 crashes |
| 04A | The Evacuation | `Campaign/THanson01.SC2Map` | ✅ Verified | **High** | **15.3–19.3 fps** | **20.66 fps** | ~1,030 | Smooth after shader warm-up (`5.04 ms/100d` best), 0 crashes |
| 04B | Smash and Grab | `Campaign/TTychus01.SC2Map` | ✅ Verified | **High** | — | — | — | Booted & loaded cleanly on physical PS4 (FPS not logged) |
| 05 | Outbreak | `Campaign/THanson02.SC2Map` | ✅ Verified | **High** | **18.50 fps** (`55.07 ms`) | **24.36 fps** | ~781 | 66 gameplay windows / 2,325 frames, 0 crashes (fixed via `HugeAllocFix`) |
| 06 | The Devil's Playground | `Campaign/TTosh01.SC2Map` | ✅ Verified | **High** | **15.66 fps** (`65.21 ms`) | **20.01 fps** | ~1,115 | Heavy lava map (up to 1,308 draws/f), playable, 0 crashes, `refus=(0,0)` |
| 07 | The Great Train Robbery | `Campaign/THorner01.SC2Map` | ✅ Verified | **High** | **25.55 fps** (`40.83 ms`) | **31.44 fps** | ~797 | 78 gameplay windows / 2,600 frames, 26.6–28.0 fps steady, **30+ fps peak on High!** |
| 08 | Welcome to the Jungle | `Campaign/TTosh02.SC2Map` | ✅ Verified | **High** | **15.03 fps** (`16.1–17.0` steady) | **17.29 fps** | ~1,377 | Massive Bel'Shir jungle (~1,380 draws/f!), **`4.30 ms/100d`** steady (`59.0 ms` @ 1,369d), 0 crashes |
| 09 | Cutthroat | `Campaign/THorner02.SC2Map` | ✅ Verified | **High** | **17.40 fps** (`19.0–20.6` steady) | **22.95 fps** | ~839 | 31 gameplay windows / 1,400 frames, 0 crashes |
| 10 | The Dig | `Campaign/TTychus02.SC2Map` | ✅ Verified | **High** | **28.45 fps** (`29.4–34.2` steady) | **38.53 fps** | ~593 | 80 gameplay windows / 3,100 frames, **30+ fps steady on High!**, 0 crashes |
| 11A | Safe Haven | `Campaign/THanson03A.SC2Map` | ✅ Verified | **High** | **28.10 fps** (`28.7–30.1` steady) | **31.28 fps** | ~670 | 95 gameplay windows / 3,050 frames, 30 fps steady on High, 0 crashes |
| 11B | Haven's Fall | `Campaign/THanson03B.SC2Map` | ✅ Verified | **High** | **10.49 fps** (`9.1–12.6` heavy) | **18.36 fps** | ~1,082 | Heavy creep/infestation/fire (`out=80-95ms`, `rt=41-57ms`), 36w / 1,900 frames, 0 crashes |
| 12A | Ghost of a Chance | `Campaign/TTosh03A.SC2Map` | ✅ Verified | — | — | — | — | Player confirmed PS4 launch on 2026-12-12. Full mission completion and FPS unconfirmed. |
| 12B | Breakout | `Campaign/TTosh03B.SC2Map` | ✅ Verified | — | — | — | — | On 2026-12-12 the player confirmed that Breakout launched on PS4 and that launching from the menu worked again after returning to it. |
| 13 | Engine of Destruction | `Campaign/THorner03.SC2Map` | ✅ Verified | — | — | — | — | Player confirmed smooth loading on PS4 on 2026-12-12. |
| 14 | Media Blitz | `Campaign/THorner04.SC2Map` | ✅ Verified | — | — | — | — | On 2026-12-12 the player confirmed that Media Blitz started well on PS4 and kept running with many units on screen. |
| 15 | Piercing the Shroud (Secret) | `Campaign/THorner05S.SC2Map` | ✅ Verified | — | — | — | — | Player reported that the secret mission ran very well on PS4 on 2026-12-12. |
| 16 | The Moebius Factor | `Campaign/TTychus03.SC2Map` | ✅ Verified | — | — | — | — | On 2026-12-12 the player confirmed that The Moebius Factor worked on PS4. |
| 17 | Supernova | `Campaign/TTychus04.SC2Map` | ✅ Verified | — | — | — | — | On 2026-12-12 the player confirmed that Supernova ran very well on PS4. |
| 18 | Maw of the Void | `Campaign/TTychus05.SC2Map` | ✅ Verified | — | — | — | — | On 2026-12-12 the player confirmed that Maw of the Void ran well on PS4. |
| 19 | Whispers of Doom (Protoss) | `Campaign/TZeratul01.SC2Map` | ✅ Verified | — | — | — | — | On 2026-12-12 the PS4 progress bar appeared without background art. The player confirmed that gameplay ran well. Local loading-zeratul01.dds and loading-terran05.dds both decode as opaque 2048×1160 DXT5 images. Verify which texture the console requests. |
| 20 | A Sinister Turn (Protoss) | `Campaign/TZeratul02.SC2Map` | ✅ Verified | — | — | — | — | On 2026-12-12 the PS4 showed a Protoss progress bar over Terran background art. The player confirmed that the mission started and ran well. |
| 21 | Echoes of the Future (Protoss) | `Campaign/TZeratul03.SC2Map` | ✅ Verified | — | — | — | — | On 2026-12-12 the player confirmed that Echoes of the Future ran well on PS4. The loading screen showed Terran artwork where the player expected Protoss artwork. |
| 22 | In Utter Darkness (Protoss/Zerg) | `Campaign/TZeratul04.SC2Map` | ✅ Verified | — | — | — | — | On 2026-12-12 the player confirmed that In Utter Darkness loaded smoothly and was fully playable on PS4. The loading screen showed Terran artwork. |
| 23 | Gates of Hell | `Campaign/TValerian01.SC2Map` | ✅ Verified | — | — | — | — | On 2026-12-12 the player reported smooth loading on PS4 with a small, boxy green progress bar. The player also confirmed that the mission ran well. |
| 24A | Belly of the Beast | `Campaign/TValerian02A.SC2Map` | ✅ Verified | — | — | — | — | On 2026-12-12 the player reported smooth gameplay on PS4. The console bookmark identified branch 24A. |
| 24B | Shatter the Sky | `Campaign/TValerian02B.SC2Map` | ✅ Verified | — | — | — | — | On 2026-12-12 the player confirmed that Shatter the Sky ran on PS4. |
| 25 | All In (Final) | `Campaign/TValerian03.SC2Map` | ✅ Verified | — | — | — | — | On 2026-12-12 the player confirmed that All In passed the PS4 gameplay test. |

---
*Updated automatically as missions are tested on physical PS4 (`build-ps4/diagnostics/`).*
