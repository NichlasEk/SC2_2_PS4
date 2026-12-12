# SC2 multiplayer checks

Run from the checkout root on Linux. The relay scripts accept the EutherSphere server executable as their first argument and use a temporary server on separate ports.

```sh
sh tests/sc2_lockstep.sh
EUTHERSPHERE_MODE=coop sh tests/sc2_relay.sh
EUTHERSPHERE_MODE=1v1 sh tests/sc2_relay.sh
```

On 2026-12-11 both modes completed 200 turns per client. Both processes detected the deliberate input digest mismatch before applying orders on turn 200. The tests use real TCP, the SC2 bridge and the EutherSphere server. Guest calls for serialization, decoding and simulation are stubs. The digest covers lobby settings, map path and ordered inputs. Different map contents under the same name or diverging world state can go undetected.

## Online Alpha 1

Use the [lobby and installer guide](../ONLINE.md). The following automated host flow requires an empty /data/sc2/legacy_lockstep.flag file on Alpha 1 and a saved Melee launch.

## Legacy 1v1 with a PS4 host

Use matching converted maps on both devices. The startup check fingerprints the map path, MapInfo, Objects and MapScript.galaxy. Reconvert older maps with the updated converter to pause the absolute game deadline on maps without a configured timer.

In the PS4 overlay save 1v1, the map, speed and race. Start EutherSphere and launch the desktop guest from the repo root before restarting the PS4 game.

```sh
EUTHERSPHERE_HOST=127.0.0.1:24800 EUTHERSPHERE_MODE=1v1 \
EUTHERSPHERE_ROLE=guest EUTHERSPHERE_RACE=Protoss \
SC2_ARGS="-run Melee/Simple64_WoL.SC2Map" build-gcc/sc2_recomp
```

The desktop waits up to about 15 minutes before opening its window. PS4 hosts automatically on a saved 1v1 Melee launch and waits about 15 seconds for a compatible guest. A failed pairing returns PS4 to the main menu. Restart both games for a fresh match. Co-op still uses the lobby Ready and Launch controls.

## 2026-12-12 Simple64 test

Two Linux game processes with separate user directories and a local relay read the same seed before map load. With the original script both showed Tied! by frame 300. Pausing the absolute time limit removed that dialog in the sampled frames. In the final run the two cameras showed opposite starting bases at frame 500 and both clients logged input digest 7bb2cae7 at turn 700. No manual unit orders were tested in that run.

On hardware compare BOOT, Map init and Synced logs on both sides. Move a worker into sight of the opponent and confirm that both players see the same unit move. Check Build and Train once per side. Input agreement alone does not establish world-state agreement.

## 2026-12-12 Online Alpha 1 on physical PS4

A PS4 host (Protoss) and Linux guest (Terran) entered the same invite room on Simple64_WoL at normal speed. Both confirmed Ready and started with seed 1965791945. The player confirmed gameplay. All 18 shared input digest samples through tick 1700 matched, ending at 3fb9ab1f. Both clients sent and received commands. This covers LAN gameplay with the PS4 hosting.

Alpha 2 removes the green ES SYNC overlay during play. The lockstep test checks that normal play and waiting produce no banner and a deliberate desync still produces a stop warning. Check the in-game view on hardware after installing the new package.
