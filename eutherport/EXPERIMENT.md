# Local installation trial, 2026-12-12

The Linux trial ran the build stages individually in an isolated tree.
The final launcher was exercised with `--check`. The inputs were the
development enUS installation and four original Melee archives. The
installation already contained audio archive changes. A fresh, unmodified
installation still needs testing.

| Check | Result |
| --- | --- |
| Pure Python lift of Base15405 | 80,205 functions, generated sources identical to the reference |
| Persistent glslang vs command line | 1,611 cache shaders byte-identical, 2.6 s vs 75.9 s in the sample runs with different worker counts |
| Startup pack including three UI passes | All 1,614 entries matched the reference pack |
| Full SPIR-V and GCN | Both SHA-256 values matched the reference, 75,798 SPIR-V entries and 71,597 unique GCN entries, zero GCN failures |
| Local executable | Built successfully, binary differs from retained Alpha 5l |
| Package validation | Both the Local game and receiver passed |
| Firefox on Linux to host receiver | 164 of 164 files verified, 9,515,003,200 bytes |
| Receiver transfer to PS4 | Installer package read back with matching SHA-256 |

A physical test should use a separate console. Check the first campaign
mission, speech and music, then try Simple64 with the retained build.
A matched pair of Local clients is needed to test the other converted maps.

## DVD import

The US DVD game archive yielded 39 of 39 files matching the development
installation by SHA-256. The reader rebuilt the nested MPQs in StormLib
enumeration order and applied the audio filename aliases to SC2Assets.
Applying the same aliases to Battle.net.MPQ changed its hash, so that
archive stays unmodified after reconstruction.

Firefox read the 7,438,707,184-byte archive from the ISO through loopback.
The web test used the verified Local cache and simulated deployment of
164 files totalling 9,515,003,200 bytes. The archive reconstruction and
game build were exercised separately. A single cold run without a cache
and physical testing of the resulting installation are still pending.
