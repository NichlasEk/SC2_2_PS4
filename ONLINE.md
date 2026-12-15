# EutherSphere network play

Start with the [installation and room guide](README.md#play-together).
Use the same client build and the same map files on each machine. Campaign
co-op works with the disc missions. For 1v1, [prepare Melee maps](MELEE_MAPS.md).
The LAN companion and online bridge are separate from the PS4 data installer.

## Experimental community league

These options require the development client. Quick Match also requires
the updated EutherSphere relay. Existing public hosts may still run an
earlier build.

- **Quick Match** is one step left from Create with code. Both players
  choose the same map, search and confirm Ready. The relay automatically
  pairs compatible players at Faster speed. No code or browser is needed.
- **Allow watchers** creates an invite-only 1v1. The second player uses
  Join with code. A viewer chooses the same map and Watch with code before
  both players are ready. Share the code only with people you trust.
- **Last replay** plays the most recently recorded local 1v1 offline.
  Starting another 1v1 replaces `Users/Last1v1.esr`. Keep this input log
  private and use the same build and map. Leave through the normal game
  menu when playback ends. This format is experimental and specific to
  the port.

### Season Zero with a controller

1. On a trusted LAN, run `./league/start.sh --season 00` from the matching
   EutherSphere checkout with free relay ports. For Online, the server must
   also support League and one EutherPort bridge must run on the console's LAN.
2. Select **League** from the main menu (Up from Campaign). Square on PS4
   or N on Linux switches LAN and Online. Each route uses a separate device
   profile. Choose a nickname using Left/Right for position and Up/Down
   for letters. Confirm with X or Enter. Keep the files under
   `Users/League-*.profile` private. Losing the file loses access.
3. Choose a race and **Ranked 1v1**. Both players need Simple64_WoL.
   The client handles room codes and uses Faster speed. Confirm Ready.
   Standings + Friends lists up to 64 profiles. Select another player
   to send, accept or remove a friend request.
4. After the match, open L3 + R3 and select **Return to League** (Ctrl+F8
   on Linux). Select the outcome using Left/Right. Both reports must agree.
   Choose **No contest** on a disconnect and confirm to release both players
   immediately without changing the standings. After submitting a normal
   result you can queue while the other player finishes reporting.
   A private game must reach 100 turns
   without a reported desync to qualify. Five rated games earn a division.
5. To give up after 100 synced turns, select **Concede ranked match** and
   confirm twice on PS4. On Linux Ctrl+Shift+F10 concedes immediately.
   Return to the league and wait for the score update. The conceding client
   submits the loss on restart. A conflicting prior report leads to a dispute.
   Ordinary disconnects and returns to menu never award a win automatically.

Quick Match, spectator rooms and rematches are unranked. Ranked games
use the original Wings of Liberty gameplay. The optional browser companion
at <http://127.0.0.1:24881/> uses separate profiles in the same league.
See `league/README.md` in EutherSphere. This pilot assumes trusted
players, relay and LAN. The console-to-bridge link is plaintext.

## Troubleshooting

| Symptom | Check |
| --- | --- |
| No maps in 1v1 | Confirm the converted map directory contains MapInfo, Objects and MapScript.galaxy. Reopen the lobby. |
| Cannot find the room | Both players need the same route, relay, mode and map. Check the four digits. |
| Bridge port in use | A shared bridge may already be running. Use one per LAN. |
| Guest still loading | Keep the host in the match. The guest can need over a minute. Check the same map revision on both systems if the delay persists. |
| Spectator cannot join | Invite the viewer before both players confirm Ready. Repeat after a rematch. |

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
3. On PS4, start the installed game and select **Multiplayer** for 1v1 or **Co-op** for a shared campaign mission. Select **LAN** on every client.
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

## Co-op and spectators

Run the latest EutherSphere relay and select **Co-op** in the shared menu. Linux users can run `python3 tools/play-online.py lan --menu` with an existing LAN server. Choose the same mission on all machines. Try **02 The Outlaws** first.

1. The host chooses **Create with code** and shares the four digits with the second player and any invited viewers.
2. The second player chooses **Join with code**. Both players control the same side.
3. Before both players confirm Ready, the viewer chooses **Watch with code** and confirms **Watch match**. Players see **Spectator connected** when a viewer is present.
4. Only the two players confirm Ready. The observer loads the same mission using local game data and receives the ordered command stream. The spectator has a local view of the shared side. A slow viewer can fall behind or disconnect. Joining after start is unsupported.

Use matching Base.SC2Maps and loose mission overrides. A four-digit code is an invitation for players and viewers. Use a trusted relay. This feature is experimental. The three-client test on Linux reached turn 200 on The Outlaws with identical command digests, including through a local TLS bridge. The observer received 70 commands and sent zero. This does not establish full simulation equality, mission completion, PS4 co-op or performance across the public internet.

[Earlier playtest reports](docs/development/online-history.md) · [Multiplayer tests](tests/MULTIPLAYER.md)
