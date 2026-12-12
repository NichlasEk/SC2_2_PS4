# EutherSphere Online Alpha 1

Private 1v1 playtest for Linux and PS4. Bring a matching game installation, local builds, shader packs and converted Maps/Melee folders on both devices. Keep game data, packages, compiled game code and personal profiles local. This checkout does not provision a public server.

## Start a LAN game

1. Place the [EutherSphere checkout](https://github.com/NichlasEk/EutherSphere) next to this checkout, or set EUTHERSPHERE_DIR. Run `make -C ../EutherSphere` for the default layout. Use the same alpha on both sides.
2. On the first Linux PC, run `python3 tools/play-online.py host`. This starts one relay and opens the lobby. Other PCs use `python3 tools/play-online.py lan`. For two consoles use `python3 tools/play-online.py relay` on a computer. Keep the relay running. Only run one LAN relay per network.
3. For an existing PS4 installation, open `python3 tools/eutherport-installer/server.py`. Select **EutherSphere • 1v1 lobby** and the components to transfer. **Update converted Melee maps** copies map folders containing MapInfo, Objects and MapScript.galaxy. Uncheck the package when only updating maps or launch settings. Install the transferred package on the console. Saved 1v1 Melee launches also open the lobby. Campaign launches are unchanged.
4. Choose **Create with code** and Simple64_WoL. Press Up from the top row to reach **Create room**, then confirm. Tell your friend the four digits. They choose **Join with code**, the same map, their race, then **Room code** and **Join room**. For open rooms use **Create open room** and **Find open room**.
5. Check both player names and races. Both confirm Ready. Restart the game for a new match.

Use the D-pad or arrow keys to select and change values. Cross or Enter confirms, Circle or Escape backs out. For codes, confirm the field, select each digit with left/right and change it with up/down. A PC can type four digits.

Discovery uses UDP 24802 and game traffic uses TCP 24800. A saved manual address in /data/sc2/euthersphere.txt overrides discovery. Set its first line to auto for discovery. A room code only works on the same relay.

## Internet pilot

An operator first runs the [TLS server](https://github.com/NichlasEk/EutherSphere/blob/main/online/README.md) with a certificate for their server. Replace play.example.org with that name.

- Linux PC uses `python3 tools/play-online.py online --remote play.example.org`.
- For PS4, run `python3 tools/play-online.py bridge --remote play.example.org` on a computer on the same trusted LAN. Stop other LAN relays first. Leave the bridge open and start the console lobby.

Set ES_REMOTE to skip entering the name again. The bridge verifies the certificate. Traffic from console to bridge is plaintext. Only the bridge-to-server leg uses TLS. Room codes hide rooms from the list and provide no strong authentication.

## Verification and release gates

The Linux pair reached turn 100 with identical input digests in LAN and local TLS tests. The TLS run used room 4070, seed 834309193 and digest c6a28f3c. The startup fingerprint covers the map path and three map files. Neither check proves identical simulation state. Run the [network checks](tests/MULTIPLAYER.md), the invite variant with SC2_TEST_INVITE=1 and EUTHERSPHERE_MODE=1v1, and `python3 tests/eutherport_online.py`.

The [physical PS4 host test](tests/MULTIPLAYER.md) reached gameplay against Linux on Alpha 1. Before a wider beta, verify Linux hosting for a PS4 guest, PS4 versus PS4, long matches across separate networks, packet loss and disconnect handling. Test the container build and certificate renewal. Add reconnect, rematch and public-service abuse controls. Review distribution contents before publishing any artifacts.
