# SC2 multiplayer checks

Run from the checkout root on Linux. The relay scripts accept the EutherSphere server executable as their first argument and use a temporary server on separate ports.

```sh
sh tests/sc2_lockstep.sh
EUTHERSPHERE_MODE=coop sh tests/sc2_relay.sh
EUTHERSPHERE_MODE=1v1 sh tests/sc2_relay.sh
```

On 2026-12-11 both modes completed 200 turns per client. Both processes detected the deliberate input digest mismatch before applying orders on turn 200. The tests use real TCP, the SC2 bridge and the EutherSphere server. Guest calls for serialization, decoding and simulation are stubs. The digest covers lobby settings, map path and ordered inputs. Different map contents under the same name or diverging world state can go undetected.

## Alpha 4c consecutive rematches

Run `python3 tests/sc2_rematch.py` from the checkout root. This Linux test
needs Python Xlib with XTEST, Xvfb, a working Vulkan driver, the sibling
EutherSphere build and the local game installation. Build the client first
with `ninja -C build-gcc sc2_recomp`. The test uses the full Linux shader
pack in `extracted/sc2-spirv-full.pak` and the converted Simple64_WoL map.

The test starts a temporary relay on separate ports, two virtual displays
and two clients with fresh Users and Temp directories. It joins by invite,
starts a host-first rematch, then a guest-first rematch. Each game must use
a new room and both clients must agree on game ID, seed and turn 100 input
digest. Finally both clients return to the menu and create separate rooms
to prove the menus respond. The test removes its temporary files on exit.

For a console release check, repeat the sequence with a physical PS4 host
and a Linux guest. Verify both displays show the same unit movements after
each load. Compare the console crash log before and after the run. Record
console results separately from the Linux test.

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

## Alpha 3c quiet PS4 build

With no diagnostic flags, the FPS HUD starts hidden and the game leaves existing recomp.log, stdout.log and stderr.log files untouched. Their contents can be from an earlier build. Use **L3 + R3 → FPS HUD → Cross** to toggle the counter for this session. Close the menu with Circle. A stopped lockstep session still shows its warning. Crash and watchdog reports append to /data/sc2/crash.log.

For a matched performance test, use the same Simple64_WoL map, camera, speed, faction, graphics preset and similar unit counts. Record the HUD state. Use one of these optional modes under /data/sc2/ and restart after changing flags.

- **fps-sample.flag** writes only timing windows to fps.log every 250 presents when used on its own. Skip the first partial window and loading screens. Compare 10 consecutive windows using total frames divided by the sum of each window's frames / fps. The values measure game presents, not physical display refreshes.
- **debug.flag** enables detailed logging to recomp.log, stdout.log and stderr.log plus draw and worker profiling. Existing profile.flag, scene-probes.flag and layer-probe.flag also enable debug at boot. Start in debug mode before triggering a layer probe during a session.

Remove the flags for a quiet run. No flags are installed by the package. Run `sh tests/ps4_diagnostics.sh` on Linux to test file routing, simulated crash messages, FPS calculations and the PS4 overlay code.

In the 2026-12-12 Alpha 3 LAN match on physical PS4, two 2,500-frame windows ending at presents 6325 and 15275 averaged 51.39 and 47.27 FPS respectively. Workloads varied during play. A comparison with Alpha 3c needs a separate hardware run.

## Alpha 5 TLS checks

Run these sequentially on an isolated test network with OpenSSL, Python 3.11+
and the dependencies listed for the rematch test. Leave ports 24810, 24811
and 24812 free. Stop any shared Online bridge on the test LAN first.

```sh
python3 tests/eutherport_online.py
python3 tests/eutherport_bridge.py
python3 tests/sc2_rematch.py --online
```

The installer test uses simulated FTP. The bridge test exercises start, stop,
invalid addresses and TLS forwarding through the HTTP API. The rematch test
uses a temporary certificate and TLS relay, checks rejection before adding
the test CA, then connects a Linux host via Online discovery and a guest
via a private bridge. It repeats both rematch orders. No public game service
or physical console is required for these checks.

## Alpha 5a PS4 loading check

On 2026-12-12 the Alpha 5 Simple64 LAN game in room 2603 reached 2/2,
then the PC reported HOST LEFT at tick 0. The PS4 crash log ended with
a null call at return address 00f19925, ECX and ESI both 8, EAX 0.
The Base15405 list walker calls a second virtual method during cleanup.
Alpha 5a returns false before both passes when the head is 8 and the
vtable and method slot are null. The origin of the bad pointer remains
unknown. A bad node later in a valid list is outside this guard.

Run `sh tests/sc2_callback.sh` for the isolated wrapper check. On hardware
record the initial crash.log length, start LAN Simple64 as PS4 Terran
with PC Protoss, check advancing turns on both screens, then repeat with
a rematch and a fresh launch. Check only newly appended log entries for
`[alpha5a]` and `[UNKNOWN-TARGET]`. A clean run without the marker does
not establish that the guard ran.

## Alpha 5b loading and lock ownership

In PS4 LAN room 1701, the installed Alpha 5a hash matched the local build.
Both players joined, but the relay stayed at turn zero. The console reported
frame 41 stalled for 24 seconds in guest_after_present. The last recorded
main thread wait (45000406 at 011fed6f) had already returned. No new
Alpha 5a list rejection or unknown target was recorded. A later log read
showed fputs as the last fiber import at 00f015b8. The root cause
of the stall remains open.

Run `sh tests/guest_mutex.sh` and `sh tests/guest_fiber.sh`. Alpha 5b uses
a separate mutex handle range and passes the guest thread ID and critical
section ownership token together on fiber switches. The host test checks
recursive acquisition across pthreads and exclusion before the handoff.
Repeat the Simple64 hardware check above. If it stalls, save the new
watchdog line before restarting. The fiber field is the last observed
import, and a nonzero cs_wait indicates a fiber in slow acquisition of
a critical section. Neither field alone establishes deadlock.

On 2026-12-12, Simple64 LAN room 4316 paired a physical PS4 with Linux.
The installed package matched Alpha 5b (SHA-256
`7d32065dc50834b3be126537aa3ca6ce59a2b55e3a61c21d10de7f7b31964e70`).
The PS4 log grew from 3205 to 3343 bytes with both the callback rejection
and the invalid list head rejection. Play continued past both guards.
Linux reported turn 300 with digest 177cddd7 and four commands in each
direction. The relay reached turn 362 with zero desyncs. The PS4 host then requested a
rematch after turn 1477. Linux accepted via Ctrl+F9 and joined the new
room 2420. Both clients shared game ID `sc2-next-fccf83e4-55ebcf67`.
At turn 200 Linux reported digest df45c0bb, one command sent and four
received. The relay reached turn 217 with zero desyncs and the PS4 crash
log was unchanged. The PS4 host requested another rematch at turn 981.
Linux accepted via Ctrl+F9. Both players entered room 2029 with game ID
`sc2-next-fccf83e4-ae0b3576`. Linux reported digest 2005482a at turn 200
with one command sent and two received. At turn 234 the relay still
reported zero desyncs and the PS4 crash log was unchanged. This covers
three LAN starts with two consecutive host-initiated rematches in one
session. Repeated cold starts remain to be checked on hardware.

After closing and relaunching the PS4 application, the host created LAN
room 1419 on Simple64. A freshly launched Linux client joined by code.
At turn 500 the PC logged digest 734ee0fd with one command sent and four
received. The relay reached turn 540 with zero desyncs. The PS4 crash log
was byte-identical to the pre-join snapshot. This verifies one application
restart during the Alpha 5b test session.

## Alpha 5b PS4 Online via local TLS

On 2026-12-12 the physical PS4 hosted Simple64 room 9233 through the
shared bridge. The Linux client joined through its private bridge on
127.0.0.1:24811. The local TLS relay reported both players while the
regular LAN relay had no peers. Linux logged turn 300 with digest
7090a33c, one command sent and four received. At turn 315 the relay
reported zero desyncs and the PS4 crash log matched the pre-join copy.
TLS covered the bridge-to-server connections. Testing over separate
internet connections remains open.

## Public Online check

With matching EutherSphere tools and Python websockets 17.x installed,
`python3 tests/sc2_rematch.py --public` starts two local Linux clients
and connects through a loopback bridge to the live WSS gateway at
apothictech.se. The test creates temporary public rooms.

On 2026-12-12 all three games reached turn 100 with matching input digests
(e0ac7f09, 8c304b51, f773d0c6). Both clients returned to interactive menus.
The clients shared a computer. Physical PS4 and separate internet connections
remain to be checked on the public endpoint.

## Alpha 5c Online turn timing

In room 2167 on 2026-12-12, a physical PS4 and Linux using Alpha 5b
reached turn 1850 on the public endpoint. Linux logged turns 100 and
400 about 33 seconds apart (roughly 9 turns/s), compared with about
10 seconds for the same interval on LAN. These measure simulation
progress, not rendering FPS.

Alpha 5c fills five empty opening turns, then applies each input in slot
order at its scheduled turn. The input digest for turn t travels with
the commands for t+5, so a mismatch is detected five turns later. The
first and subsequent rematch IDs keep delayed and legacy play separate.
The relay accepts eight contiguous turns per player and the client waits
for the actual bundle before advancing. Spectators remain read-only.

Run `SC2_TEST_WINDOW=1 EUTHERSPHERE_MODE=1v1 sh tests/sc2_relay.sh` and
repeat with coop. Both modes applied 200 pairs of orders and detected
the deliberate mismatch on turn 205. With no window the same tests
detected it on turn 200.

The updated `--public` test uses Online mode for both Linux clients on
the private WSS bridge (port 24811). All three matches agreed at turn
100. The first matched at turn 400 (96fa5b83) after 9.46 seconds from
turn 100, about 31.7 turns/s. The public relay reported zero desyncs.

In public room 4502 the physical PS4 hosted Simple64 with Linux via
apothictech.se. The installed Alpha 5c package matched SHA-256
`79007c5f40802820d6a366ea0808f4d2dce550d63d73889648f1828f51e47d5e`.
Linux journal timestamps for turns 100 to 400 gave 10.073 seconds
(29.8 turns/s), compared with 32.911 seconds (9.1 turns/s) in room 2167.
At turn 400 Linux reported digest 79cbf19d, 31 commands sent and four
received. The PS4 crash log was unchanged and the console player
confirmed the match felt playable. Both devices used the same home
network to reach the public service. Separate ISP testing remains open.

## Alpha 5c PS4 to PS4 Online

On 2026-12-12 two physical PS4 consoles on the same home network used
one EutherPort bridge connected to apothictech.se:443. The joining
console stayed on Loading while units on the host stood still. Both
TCP connections remained open. The bridge saw over 80 seconds without
new game traffic from the joining console before traffic resumed in
both directions on the same connections. The players confirmed smooth
gameplay after loading. No server-side turn rate was measured here.

The second console was undergoing a full file readback during loading.
The campaign asset archive failed its first checksum after interrupted
transfers. The cause of the long load is unresolved. Repeat the cold
start after verification with FTP idle, then test across separate networks.
