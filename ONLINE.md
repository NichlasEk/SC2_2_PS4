# EutherSphere Online Alpha 5

Private playtest for Linux and PS4. Bring a matching game installation, local builds, shader packs and converted Maps/Melee folders on both devices. Keep game data, packages, compiled game code and personal profiles local. This checkout does not provision a public server.

## Alpha 5 quick start

Alpha 5l is the retained campaign build. Use matching clients for multiplayer.
The [standalone PS4 installer](eutherport/README.md) accepts a prepared
private Alpha 5l folder. The following instructions cover the PC FTP tool.
Keep your previous working package available for rollback.
The PS4 package contains no game data. For an existing installation, run
`tools/eutherport-installer/launch.sh` and choose **Update package only**.
For a new drive, choose **First install**. This sends the game, converted
maps, shader packs and package, and selects the main menu. The installer
checks the uploaded package with SHA-256. Install it in GoldHEN after transfer.
The **Refresh multiplayer maps only** preset leaves launch settings intact.

The installer opens Firefox on loopback. If 8787 is occupied it tries 24805
and then a free port. Check the printed URL or set EUTHERPORT_PORT explicitly.
Use Python 3.11+ and the sibling EutherSphere checkout for online play.

In **Multiplayer** or **Co-op**, press Square on PS4 or N on Linux to
switch between **LAN** and **Online**. LAN is the default for a fresh menu
launch. A rematch or return to the menu retains the selected route. Online
discovery bypasses saved manual LAN addresses. An unavailable bridge produces
an error rather than silently joining a LAN game.

## Shared launcher

Start with Main menu on PS4 or `python3 tools/play-online.py lan --menu` on Linux.
Existing direct campaign launches still work.

- **Campaign** opens on the last unfinished solo mission or the first available
  unfinished mission in menu order. Continue starts that mission from the beginning.
  The launcher reads the game's TCampaign.SC2Bank and keeps its selection in
  Users/sc2-last-mission.txt. Completed and available markers depend on the
  game recording them. All installed missions remain selectable for free play.
- **Skirmish** runs offline. Choose a converted map, both races and one of five
  difficulties. Start with Simple64_WoL. The launcher filters for supported
  map layouts and uses private MapInfo and script copies in Temp.
- **Return to Main Menu** leaves the current game and relaunches the engine.
  On PS4 press L3 and R3 together, select the action and confirm twice with X.
  On Linux Ctrl+F8 leaves immediately. Unsaved play is lost.
- **Rematch** uses the same PS4 menu or Ctrl+F9 on Linux. Both players choose
  Rematch, then both confirm Ready in the fresh room. Use EutherSphere f0c7bc3
  or newer. A spectator needs a new invite before Ready. Back cancels waiting.

### Verification

Two Linux clients reached turn 100 with matching input digests in both games
and returned to the launcher. A private map probe confirmed Protoss vs Zerg
on Hard and resource gathering by the computer. A copied campaign profile
with Liberation Day completed opened on The Outlaws before and after a menu
return. Run `sh tests/campaign_progress.sh` for the campaign selection tests.
Physical PS4 relaunch, a full AI game and persistence across a newly won
campaign mission still need playtesting.

## Start a LAN game

1. Place the [EutherSphere checkout](https://github.com/NichlasEk/EutherSphere) next to this checkout, or set EUTHERSPHERE_DIR. Run `make -C ../EutherSphere` for the default layout. Use the same alpha on both sides.
2. On the first Linux PC, run `python3 tools/play-online.py host`. This starts one relay and opens the lobby. Other PCs use `python3 tools/play-online.py lan`. For two consoles use `python3 tools/play-online.py relay` on a computer. Keep the relay running. Only run one LAN relay per network.
3. For an existing PS4 installation, open `python3 tools/eutherport-installer/server.py`. Select **EutherSphere • 1v1 lobby** and the components to transfer. **Update converted Melee maps** copies map folders containing MapInfo, Objects and MapScript.galaxy. Uncheck the package when only updating maps or launch settings. Install the transferred package on the console. Saved 1v1 Melee launches also open the lobby. Campaign launches are unchanged.
4. Choose **Create with code** and Simple64_WoL. Press Up from the top row to reach **Create room**, then confirm. Tell your friend the four digits. They choose **Join with code**, the same map, their race, then **Room code** and **Join room**. For open rooms use **Create open room** and **Find open room**.
5. Check both player names and races. Both confirm Ready. Use Rematch for another game with the same players.

Use the D-pad or arrow keys to select and change values. Cross or Enter confirms, Circle or Escape backs out. For codes, confirm the field, select each digit with left/right and change it with up/down. A PC can type four digits.

Discovery uses UDP 24802 and game traffic uses TCP 24800. A saved manual address in /data/sc2/euthersphere.txt overrides discovery. Set its first line to auto for discovery. A room code only works on the same relay.

## Public Online alpha

Use **apothictech.se** for public play. No account or invitation key is
required. A four-digit room code selects a room and offers no privacy
guarantee. Use a nickname. The bridge connects over WSS on port 443
through the site's HTTPS proxy. Use the same build on both sides for Online play.
Online schedules commands five simulation turns ahead to overlap network
round trips. At 30 turns per second this adds about 167 ms of input delay.
LAN keeps its existing turn timing. Private Online relays must advertise
ES_CAP_TURN_WINDOW (EutherSphere 4b82f6d or newer).
Update the PC tools and the adjacent EutherSphere checkout. With Python
3.11 or newer, run the following in a virtual environment.

```sh
python3 -m pip install -r ../EutherSphere/online/requirements.txt
python3 tools/eutherport-installer/server.py
```

1. On a PC on the PS4 network, open EutherPort. Select **apothictech.se**
   under **Online bridge** and click **Start**. The browser remembers
   the last successful address. Leave the installer process running. Starting
   the bridge requires no file transfer. The CLI equivalent is
   `python3 tools/play-online.py bridge --remote apothictech.se`.
2. In the console lobby select **Online**. A PC on that LAN can use
   `python3 tools/play-online.py lan --menu` and select Online with N.
   A Linux player without a shared bridge can instead run
   `python3 tools/play-online.py online --remote apothictech.se --menu`.
   This starts a private bridge on loopback and selects Online automatically.
3. Choose matching maps or missions, share a room code and confirm Ready.
   Stop the bridge only after all players have finished. Running status shows
   the local process after a successful initial TLS connection. It does not
   continuously check the remote server.

The shared bridge uses TCP 24810 and UDP discovery 24812 on the trusted LAN.
Keep those ports private. Use one shared bridge per LAN. A regular LAN relay
can run alongside it. The private PC bridge uses loopback TCP 24811.
ES_REMOTE supplies the CLI address. ES_CA supplies a pilot CA file to either
launcher. The bridge verifies the server certificate. The console-to-bridge
leg is plaintext and the upstream connection uses TLS. For a private
[direct TLS server](https://github.com/NichlasEk/EutherSphere/blob/main/online/README.md)
use its own host name and port (default 24443).

## Verification and release gates

Alpha 5 passed three consecutive Linux matches on LAN and three through
a local TLS server. Each pair matched input digests at turn 100. Both clients
returned to interactive menus. A shared bridge was discovered by one client
and the other used a private bridge. The PS4 package was read back from
the transfer directory with SHA-256
`10cb333751f4d8abd79a848fede1bf3ae288d7f3caf1e224d92ab91094835e6c`.
PS4 gameplay on Alpha 5 and internet testing across separate networks remain pending. The startup fingerprint covers the map path and three map files. Neither check proves identical simulation state. Run the [network checks](tests/MULTIPLAYER.md), the invite variant with SC2_TEST_INVITE=1 and EUTHERSPHERE_MODE=1v1, and `python3 tests/eutherport_online.py`.

The [physical PS4 host test](tests/MULTIPLAYER.md) reached gameplay against Linux on Alpha 1. Before a wider beta, verify Linux hosting for a PS4 guest, PS4 versus PS4, long matches across separate networks, packet loss and disconnect handling. Test the container build and certificate renewal. Add reconnect and public-service abuse controls. Review distribution contents before publishing any artifacts.

## Alpha 3 shared menu

Start the Linux build with `build-gcc/sc2_recomp --menu` or use `python3 tools/play-online.py host --menu` to start a local relay too. Use lan instead of host if a relay already exists. On PS4 select Main menu in EutherPort. An existing saved Melee selection opens this menu with that map preset unless legacy_lockstep.flag exists. A saved -lobby still goes directly to multiplayer. Explicit -run Campaign/... arguments still start missions directly.

Up/down chooses Campaign or Multiplayer. Left/right toggles menu music. Confirm with Cross or Enter. Circle or Escape returns from a submenu or exits at the top. In Campaign use left/right to change pages. Each selected mission starts fresh. This version has no automatic campaign progression. Restart after gameplay to return to the frontend.

The Linux test launched The Outlaws from Base.SC2Maps and reached the playable map. Two Linux clients selected Multiplayer and matched turn 100 input digest d3c9dd74. Other campaign missions and the new menu on physical PS4 still need playtesting.

## Alpha 3b co-op and spectators

Run the latest EutherSphere relay and select **Co-op** in the shared menu. Linux users can run `python3 tools/play-online.py lan --menu` with an existing LAN server. Choose the same mission on all machines. Try **02 The Outlaws** first.

1. The host chooses **Create with code** and shares the four digits with the second player and any invited viewers.
2. The second player chooses **Join with code**. Both players control the same side.
3. Before both players confirm Ready, the viewer chooses **Watch with code** and confirms **Watch match**. Players see **Spectator connected** when a viewer is present.
4. Only the two players confirm Ready. The observer loads the same mission using local game data and receives the ordered command stream. The spectator has a local view of the shared side. A slow viewer can fall behind or disconnect. Joining after start is unsupported.

Use matching Base.SC2Maps and loose mission overrides. A four-digit code is an invitation for players and viewers. Use a trusted relay. This feature is experimental. The three-client test on Linux reached turn 200 on The Outlaws with identical command digests, including through a local TLS bridge. The observer received 70 commands and sent zero. This does not establish full simulation equality, mission completion, PS4 co-op or performance across the public internet.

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
