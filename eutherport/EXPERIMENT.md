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

## Windows 11 preview, 2026-12-13

The Windows ZIP was built on Arch Linux. Wine ran Install.cmd from a
directory with spaces. A mock wsl.exe recorded the Ubuntu-24.04 distribution,
quoted directory and Bash command. This test ends at the WSL invocation.

The Linux checks covered the following stages.

- The source audit checked the installer assets and excluded game binaries.
  The Windows archive test checked extraction, cache reuse and rejection of
  a damaged source archive.
- A clean build fetched the pinned PS4 dependencies and compiled StormLib.
  With WSL identity and installed Ubuntu packages simulated and the build
  stack supplied, the extracted installer started its loopback server.
  Firefox rejected a small invalid ISO. The FTP tests used a mock endpoint.
- OpenOrbis 0.5.4 built and validated a local test package from an existing
  eboot. The loader trace confirmed that PkgTool.Core used the extracted
  Debian libssl1.1. The Linux test extracted the deb with bsdtar.
- The pinned glslang build translated all 75,798 shaders from the local
  cache. Both PS4 SPIR-V packs matched the expected SHA-256 values.
  The local libpsbc stack compiled 71,597 unique GCN entries without errors.
  The full GCN pack matched its reference SHA-256.

### Windows 11 Enterprise evaluation in QEMU/KVM

The first ZIP was extracted on Windows build 26300.9457. Enable-WSL.cmd
installed WSL 3.0.5 and enabled VirtualMachinePlatform. After the requested
restart, a second run installed Ubuntu 24.04 LTS. Windows reported
Ubuntu-24.04 running as version 2. Install.cmd verified source.tar.gz,
extracted the project into the Linux home directory and reached the
Ubuntu package installation prompt. The revised Enable-WSL.cmd explains
the second run. The build scripts were unchanged.

Ubuntu installed the apt packages. Setup verified the SDK, built glslang
and started compiling OpenGNM dependencies. The Windows guest stopped
with HYPERVISOR_ERROR (0x20001) during libpsbc compilation. Host SATA
timeouts were logged around the same time. The cause remains unconfirmed.

The revised shader pack scripts were tested separately on Linux with
a 3 GiB memory limit and no swap. Both SPIR-V packs and the GCN pack
matched the reference files byte for byte. SC2_JOBS now controls the
game build and shader workers as well as dependency builds.

After moving the VM to a separate drive, Windows 11 build 26300.10251
ran the revised 1.1 preview from a fresh extraction. ZIP SHA-256 was
`86c643d7549d5bfe27b93c3b64aaacb566547959f4bb80abbbbe77aa0a442852`.
The existing Ubuntu instance completed the dependency and DVD reader
builds. Windows Firefox reached the installer on 127.0.0.1:8787 and
read the US ISO from the Windows DVD drive. WSL received the complete
archive, verified its SHA-256 and repacked and verified all 39 game
files. All 75,798 SPIR-V shaders compiled and both patched packs
matched the expected hashes.

The GCN compiler link then failed with undefined nir_intrinsic_infos.
The host libpsbc.a lacked nir_intrinsics.o. On a clean checkout the
upstream Makefile expands source wildcards before generating those files.
Run the generated target separately and test the host link before
opening the DVD page. Two clean Linux builds verified the build order,
including one with the new link check. The WSL retry rebuilt the host
library in the existing workspace and reused the validated SPIR-V files.

The first 10,000 GCN programs then showed 82 failures under WSL. A
smaller diagnostic with the first 1,000 SPIR-V entries produced eight
worker failures on WSL and zero on Linux. RADV reads the mesh stage
while linking standalone vertex shaders. The patched compiler now
allocates the full mesh stage array. The repeated WSL diagnostic passed
1,000/1,000 and matched the Linux diagnostic SHA-256
`87f48ae99cc622215f2855a4093b124530e22efd75b1cf9612b39820f9e13843`.
The diagnostic used sequential test IDs and no raw LUT lookup.

With the corrected compiler a fresh Linux build reproduced the reference
GCN pack byte for byte. The resumed WSL run compiled 71,597 unique GCN
programs with zero failures, verified all three graphics packs and
completed all 99 game build steps. Both the local game and paired
installer packages were created. disc.verify_release passed all 42 files.
Windows Firefox handled the ISO input. After the fixes the remaining
steps ran from the WSL terminal using cached disc data. A clean run of
the revised ZIP and physical console validation remain pending.

### Windows DVD selection and transfer checks

The resumed Windows build's game PKG was sent separately via the FTP
worker and read back with SHA-256
`663f32e79f4e2e2cd59f449b9cf641cadfe383dfc5ee64415f15517cd15ae34c`.
This confirmed delivery only.

Install.cmd now opens a Windows ISO picker before WSL setup. In the
Windows 11 VM the optical drive was absent from /mnt. Windows streamed
the selected ISO's archive to WSL, which verified the disc hash.
Firefox opened automatically. The test workspace reused the previously
built dependencies and release. All 42 files passed verification, the
FTP connection test passed, and the Firefox dry run completed 42/42.
No files were sent during that simulation. The final UI hides the
secondary ISO input while processing and after verification.
