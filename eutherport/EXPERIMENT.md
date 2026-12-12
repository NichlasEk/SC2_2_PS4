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

## PS4-hosted installer prerequisites

The Linux FTP test transferred all 164 files to a console with existing
Alpha 5c data. All sizes matched. The package and 151 additional files
passed SHA-256 readback. Installation and gameplay are separate checks.

The standalone browser proof uses StormLib built with Emscripten 7.0.5,
a dedicated worker and WORKERFS over the DVD slice. The worker hashes the
extracted bytes in WASM so it can also work over plain LAN HTTP. The
Firefox localhost test independently verifies both returned buffers via
Web Crypto. The HTTP server only serves static assets.

With the Emscripten environment active and Playwright Firefox installed,
run from the project root.

```sh
./eutherport/browser/build-reader.sh
python3 tests/eutherport_browser_disc.py "/path/to/US-DVD.iso"
```

Future work must handle archive output larger than 2 GiB and keep
generated shader data out of the public installer. The current native
build embeds offline shader stages and uses ThinLTO. Its objects cannot
simply be copied into the browser linker kit.

## Private PS4 receiver trial · EPRT00007

The trial requires a verified Local kit, the MenuFix game package and
the browser reader built above. Build and exercise it from the project root.

```sh
python3 eutherport/build_trial.py
python3 tests/eutherport_trial.py "/path/to/US-DVD.iso"
```

Install `EutherPort-SC2-Installer-ISO-Test.pkg` from
`build-ps4/eutherport-trial/`. Open the address displayed on the TV in
Firefox. Select the US ISO to verify and transfer the executable and
shader cache. Once both are verified, select the matching
`build-ps4/eutherport-trial/Local` folder for the remaining files.
The receiver rechecks the two files and skips retransmission.
Finish with `StarCraft2-PS4-Local-MenuFix.pkg` in Package Installer.

This private integration test still requires the prepared folder.
An ISO-only installation from an empty data directory and physical
verification of the game remain release criteria.

## Private single-ISO receiver

Start with the local release inventory and packs from `from_game.py`,
the locally built `build-ps4/dist/StarCraft2-PS4-Local-MenuFix.pkg`,
OpenOrbis and the provisioner checkout. Source the Emscripten environment.
Use a Python environment with Playwright and Firefox installed for the tests.

```sh
bash eutherport/browser/build-reader.sh
python3 eutherport/build_private_iso.py
python3 tests/eutherport_private_iso.py "/path/to/US-DVD.iso" --resume
python3 tests/eutherport_private_iso.py "/path/to/US-DVD.iso"
```

All build products under `build-ps4/eutherport-private-iso/` are private.
The original uncompressed bundle hit the packaging tool's PlayGo hash allocation
limit. Independent zlib streams of 256 KiB each keep unpacking memory bounded.
The resulting installer passed package validation and extraction. The three
unpacked payloads matched the local inputs. FTP readback verified all
617,086,976 bytes on the test console. This verifies delivery only.

The worker holds the first 4 MiB and a sliding window of 34 blocks for
backpatches during MPQ creation. It posts the body sequentially and sends
the final header last. The receiver hashes the staged file before renaming
it. This window is specific to the tested DVD. A seek into a flushed block
stops installation. Only the private build enables local copies and block
uploads. The original host receiver passed the synthetic repair, resume
and save-preservation tests after these changes.

Across three separate Firefox worker runs with a local block sink, all
39 disc outputs (7,676,004,471 bytes) matched the reference hashes, including
the 3,489,271,027-byte campaign archive. The first run preceded the added
disc hash and read-ahead cache. A separate Firefox resume run against the
native receiver preloaded eight large files via the block protocol. It
verified all 42 outputs, including an independent final SHA-256 pass over
9,498,416,351 bytes.

### Physical single-ISO transfer · 2026-12-12

The private receiver ran on a second PS4 with no existing `/data/sc2`.
The previous data was backed up outside the target directory. The receiver
reported verification at 17:18 and both large archives passed the staged
file check. At 17:44 all 39 disc files were present and unpacking of the
private shader packs had begun. By 17:46 the HTTP listener had closed as
expected after completion. FTP confirmed 42 matching file sizes, no pending
inventory items and the newly created Users and Temp directories. Independent
SHA-256 readback covered the game PKG only. The observed interval was about
28 minutes. Installation via Package Installer, boot, campaign and multiplayer
on this installation still require testing.

## Public installer work · compare locally generated outputs

A private xdelta3 trial with the original DVD executable as source and
the local game PKG as target produced 118,928,394 bytes for a 119,144,448
byte target (`-1 -D -S none`). Decoding reproduced the target SHA-256.
That particular delta saves less than 0.2%. Keep it private. The result
does not measure a delta between two native builds.

Run the disc test with an optional reference pack to compare the browser
shader selection against the native index.

```sh
python3 tests/eutherport_browser_disc.py "/path/to/US-DVD.iso" \
    build-ps4/eutherport-local/release/Local/sc2/sc2-spirv.pak
```

Firefox matched all 75,798 stage keys, types and positions, including three
synthetic UI stages. The browser index holds views into the verified cache.
The comparison covers selection and ordering only. Shader translation,
SPIR-V and GCN compilation, executable generation and final package assembly
are still required for the public single-ISO flow.

## EutherPort Alpha 1 · clean Linux build and transfer checks

The test used a source-only checkout, pinned dependencies fetched into
a separate directory, OpenOrbis and the US DVD ISO. No pre-existing game,
shader packs, Melee maps or local release cache were used. The Linux ISO
command produced the 39 retail files, 75,798 SPIR-V entries and 71,597
unique GCN entries with no shader failures. All 41 data hashes matched
the private console trial. Both the local game and its paired receiver
passed package validation. The game executable differs from the private
MenuFix executable. Physical boot and network play on this exact build
still need testing.

The ISO build took about 20 minutes on the test PC, excluding installation
of the SDK and software prerequisites. Allow additional time for downloads,
compilation, verification and console transfer. Timings depend on hardware.

- The paired Firefox test started with an empty host destination. All
  42 files (9,498,416,351 bytes) passed receiver verification, with zero skipped.
- The public data receiver passed Firefox resume testing with the new
  graphics packs and 41 matching files, including eight preloaded archives.
  The public package passed extraction and an allowlist audit of 15 files.
- The Linux installer opened from a Git archive in Firefox with a blank
  console address and rejected a wrong disc. FTP transfer planning was
  tested separately with a simulated endpoint. Windows 11 remains untested.

Run the paired test with Python 3.11+ and Playwright Firefox.

```sh
python3 tests/eutherport_paired.py build-ps4/eutherport-iso/release
python3 tests/eutherport_private_iso.py "/path/to/US-DVD.iso" --public --resume \
    --kit build-ps4/eutherport-iso/release
python3 tests/eutherport_public_package.py "/path/to/extracted/uroot"
```
