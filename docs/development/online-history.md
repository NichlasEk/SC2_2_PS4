# EutherSphere development history

Earlier build notes. Use the [current network guide](../../ONLINE.md) for setup.

## Historical test notes and release gates

Alpha 5 passed three consecutive Linux matches on LAN and three through
a local TLS server. Each pair matched input digests at turn 100. Both clients
returned to interactive menus. A shared bridge was discovered by one client
and the other used a private bridge. The PS4 package was read back from
the transfer directory with SHA-256
`10cb333751f4d8abd79a848fede1bf3ae288d7f3caf1e224d92ab91094835e6c`.
Two PS4 consoles subsequently played Alpha 5c on the same LAN through the public relay. Testing across separate networks remains pending. The startup fingerprint covers the map path and three map files. Neither check proves identical simulation state. Run the [network checks](../../tests/MULTIPLAYER.md), the invite variant with SC2_TEST_INVITE=1 and EUTHERSPHERE_MODE=1v1, and `python3 tests/eutherport_online.py`.

The [physical PS4 host test](../../tests/MULTIPLAYER.md) reached gameplay against Linux on Alpha 1. Before a wider beta, verify Linux hosting for a PS4 guest, PS4 versus PS4, long matches across separate networks, packet loss and disconnect handling. Test the container build and certificate renewal. Add reconnect and public-service abuse controls. Review distribution contents before publishing any artifacts.

## Alpha 3 shared menu

Start the Linux build with `build-gcc/sc2_recomp --menu` or use `python3 tools/play-online.py host --menu` to start a local relay too. Use lan instead of host if a relay already exists. On PS4 select Main menu in EutherPort. An existing saved Melee selection opens this menu with that map preset unless legacy_lockstep.flag exists. A saved -lobby still goes directly to multiplayer. Explicit -run Campaign/... arguments still start missions directly.

Up/down chooses Campaign or Multiplayer. Left/right toggles menu music. Confirm with Cross or Enter. Circle or Escape returns from a submenu or exits at the top. In Campaign use left/right to change pages. Each selected mission starts fresh. This version has no automatic campaign progression. Restart after gameplay to return to the frontend.

The Linux test launched The Outlaws from Base.SC2Maps and reached the playable map. Two Linux clients selected Multiplayer and matched turn 100 input digest d3c9dd74. Other campaign missions and the new menu on physical PS4 still need playtesting.

## Alpha 4a rematch investigation

On the installed Alpha 4 package, the physical PS4 host and Linux guest
played 4,441 turns on Simple64. Both rejoined the same new room. After Ready,
the PS4 logged SIGSEGV at frame 0, before the relay processed a turn in the
second game. The faulting thread's guest call ring was empty. The relay
reported no desync. The faulting instruction and cause remain unknown.

Alpha 4a initializes the same menu background and music on rematch as on a
normal menu launch. This tests a startup difference. Two Linux clients
reached turn 100 with matching input digests in each game when the host
requested the rematch first and the guest confirmed Ready first.

For the hardware retest, leave debug off. Host Simple64 on PS4, play until
both sides are moving, choose Rematch on PS4 first, then on Linux. Confirm
Ready on Linux before PS4. Check for gameplay on both displays in game two.
If it fails, save the newest block in /data/sc2/crash.log. The alpha4a line
identifies the thread role, main thread ID, rematch state, arena size and
last wait context. A worker crash can also include the main guest dispatch
history. Old crash records remain in the file across launches.

## Alpha 4b loading test

Two successive first matches on physical PS4 with Alpha 4a failed before
turn one on Simple64. The first stalled at frame 38. The second stopped
on an unresolved guest call to address 1 from the callback returning to
0x00ee1a0c with ECX=8. Neither test reached Rematch. These are separate
observations and the cause of the invalid receiver remains open.

Alpha 4b returns false for that specific unresolved callback and restores
the guest stack. The first occurrence is recorded in /data/sc2/crash.log
as an alpha4b callback rejection. Other unknown calls retain the fatal
diagnostic. Run `sh tests/sc2_callback.sh` with local generated sources
to test the calling convention, including a normal call and near misses.

Start a fresh Simple64 match twice before retrying Rematch. Record the
room, whether both machines can move units, and any new crash log entries.
A clean run without a rejection does not establish that the guard ran.

## Alpha 4c loading investigation

The installed Alpha 4b package stalled at frame 36 in a fresh PS4-hosted
Simple64 game. Both clients joined and the relay stayed at turn zero.
No callback rejection was logged. Both this run and the Alpha 4a frame 38
stall retained the same last main-thread wait at 0x011fed6f. The phase
had already advanced beyond the wait, so that address alone cannot
identify the blocked code.

The previous CreateMutexA implementation returned one constant handle.
WaitForSingleObject and ReleaseMutex reported success without locking it.
Alpha 4c implements process-local mutexes with guest thread ownership,
recursive acquisition, timeout and wakeup. Fibers of one guest thread
share ownership. Named opens share a reference-counted handle. Abandoned
owner recovery and cross-process named objects remain unsupported.
Run `sh tests/guest_mutex.sh` to check the synchronization behavior.

The PS4 watchdog now records the latest game fiber import separately from
the main thread's wait. This is a last-seen location, not a stack trace.
Retest fresh Simple64 matches before rematches. The relationship between
the missing synchronization and the console stalls is still unconfirmed.

### Physical PS4 and Linux rematch, 2026-12-12

Alpha 4c (be7bb86) passed one fresh Simple64 launch followed by one
host-initiated rematch. The installed PS4 package matched SHA-256
`e3273f2bbd3fdf94d0d4a3ed6cb5d304612d573eb57a2a9cfebcb45868be5c36`.
The PS4 host left the first match at turn 1936 to request Rematch. Linux
automatically joined the new room. The player confirmed gameplay on PS4
and the relay reached turn 391 with both players and zero reported desyncs.
The PS4 crash log was unchanged through the initial rematch check.
This single run does not establish repeatability or isolate the earlier fault.
