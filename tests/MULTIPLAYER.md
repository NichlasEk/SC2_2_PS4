# SC2 multiplayer checks

Run from the checkout root on Linux. The relay scripts accept the EutherSphere server executable as their first argument and use a temporary server on separate ports.

```sh
sh tests/sc2_lockstep.sh
EUTHERSPHERE_MODE=coop sh tests/sc2_relay.sh
EUTHERSPHERE_MODE=1v1 sh tests/sc2_relay.sh
```

On 2026-12-11 both modes completed 200 turns per client. Both processes detected the deliberate input digest mismatch before applying orders on turn 200. The tests use real TCP, the SC2 bridge and the EutherSphere server. Guest calls for serialization, decoding and simulation are stubs. The digest covers lobby settings, map path and ordered inputs. Different map contents under the same name or diverging world state can go undetected.

## Physical check still needed

1. Use updated clients on both ends with the same map files. Select the same actual map on both machines. The lobby controls the next PS4 launch argument and does not load a running game into another map.
2. On PS4 the host selects mode, map and speed. Both players choose race and confirm ready. Desktop guests ready automatically. A PS4 host selects Launch and waits for MATCH LIVE.
3. In 1v1 issue simultaneous Move, Build and Train orders. Check that each side controls its own base and each order executes once. In co-op verify shared control and conflicting move orders. Compare input digests at equal ticks in both logs and check the visible game state.
4. Disconnect a peer and check the stop banner. Reset Link to leave the stopped session. A new connection starts a fresh session.
