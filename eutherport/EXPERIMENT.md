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

## 2026-12-15 · Community league pilot

The adjacent EutherSphere development checkout passed the relay suite
and seven league tests, including concurrent queueing, conflicting reports,
duplicate reports, season rollover and private invitations. The launcher
served both the relay status and the league API in an isolated Linux
network namespace. The public relay was unchanged.

- Two Linux clients on Simple64 played through turn 100 in Quick Match
  and two rematches over temporary TLS bridges. Both returned to menus
  and created new rooms. The private-code and LAN Quick Match runs also
  passed three rounds each.
- A separate three-client LAN run with Allow watchers produced the same
  turn 100 command digest on both players and the viewer (5624cb13).
- Two Firefox profiles paired through the league and two Linux clients
  played through turn 100. Both profiles submitted the same simulated
  winner after disconnect. Elo moved from 1200 each to 1216 and 1184.
  Last replay matched the original turn 100 input digest and reached EOF.
- Local test scripts are tests/sc2_rematch.py (--quick, --quick --online,
  or --watch) and tests/sc2_league.py (Firefox via Playwright). They
  require the development game data, Xvfb, python-xlib and a built relay.

The private SCTW00001 QuickMatch PKG passed packaging validation.
SHA-256 `b2f71938bb1d8882f725b7a1d5fdac1b59615eb6d21aa16a94efc2453ac3136a`.
No physical PS4 run, complete game, public server trial or automatic
winner detection was established. Input digests do not prove equal
simulation state.

## 2026-12-15 · Season Zero controller build

Current private SCTW00001 candidate is
`build-ps4/league/StarCraft2-PS4-SeasonZero.pkg` (119209984 bytes at first
packaging, use the SHA-256 below to identify the final rebuild).
SHA-256 `ccbb841059838410ec6a30750f1b8eda302deac5a6cc09c18d00ffbe32eec9a4`.
This supersedes the earlier QuickMatch test package.

- Two Linux clients created profiles, joined the ranked queue, shared
  a code automatically, confirmed Ready and reached turn 100. Separate
  runs exercised manual test reports and a deliberate guest concession.
- In the final isolated WSS test the two clients agreed at turn 100
  (c2b41075). The guest conceded, both returned to League, and the
  clients read back 1216 and 1184. Screenshots are in build-ps4/league.
  The test used the real gateway with local TLS in place of Caddy.
- Run tests/sc2_ranked.py with Python, Xvfb, python-xlib and ImageMagick.
  Add --concede for the concession path. For WSS, add --online --concede
  in an isolated network namespace with loopback up and port 24811 free.
- The EutherSphere checkout passed nine league tests, the C suite and
  the gateway test. The staged archive built in a separate directory and
  both relay status and the Season 00 service answered on loopback.
- SSH to the relay host rejected public-key login without an unlocked
  desktop agent. No server update or console transfer occurred. Remaining
  checks are server activation, public WSS, physical PS4 versus Linux,
  ordinary game completion, overlay controls, rematch and local replay.

## 2026-12-15 · Season Zero deployed

The first activation rolled back after its health check failed. The old
unit suppressed stderr, so the exact cause remains unconfirmed. Updated
service settings give the process a state home and journal stderr. The
worker keeps the configured journal path and the installer waits for the
league endpoint. A temporary systemd preflight with separate loopback ports
succeeded before activation.

- Server staging used source archive
  v2.tar.gz SHA-256 8033469682b6b218800b859f4e0815980daa9f01c031af28462c4a7671d48d52.
  Nine tests passed on the target. Both systemd services active with zero
  restarts at verification. Season 00 on loopback 35405.
- Public WSS returned capabilities 63 and a valid response to a read-only
  league request. Two clients with a unique test build paired in a Quick
  Match room and disconnected. Local PS4 bridge on 24810 advertised the
  same new capabilities. No ladder profiles created by this smoke test.
- FTP /data/pkg/StarCraft2-PS4-SeasonZero.pkg verified by
  complete SHA-256 readback. The three Simple64_WoL identity files matched
  Linux. Package installation and physical gameplay still need verification.

Two Linux clients ran tests/sc2_rematch.py --public against the live
endpoint. All three rooms reached turn 100, the first reached 400, and
both menus worked after returning. The relay counted 625 bundles and zero
desyncs. The user reported the PS4 declined the SCTW00001 install without
an error code. Existing app.pkg still hashed to 526e8089...cf56.

A side-by-side test build uses the same Season Zero executable and icon
with title SCZS00001, content ID IV0000-SCZS00001_00-STARCRAFT2RECOMP,
display name StarCraft II - Season Zero and path /data/pkg/SC2Z.pkg.
The complete FTP readback matched SHA-256
b64309807030890af5b3f709737b21a0a5dc55c62dc2a75e893148c612e2f307.
Both titles use /data/sc2. No installed title was removed.

## 2026-12-15 · First physical Season Zero pairings

SCZS00001 was present on the PS4. Both profiles paired automatically in
Online Ranked on Simple64_WoL. Room 4921 (PS4 host, Linux guest) loaded
the Linux map but stalled on the PS4 loading screen. Console audio samples
stayed at frame 40 with gameplay=0. Linux recorded no synced turns and
returned with 1200 MMR. Room 8401 reversed host roles, stopped before
turn 1 and returned at 1200 MMR. PS4 watchdog logged frame 36 after 24s,
phase=guest, last_wait=48000406/011fed6f, fiber=fputs/00f015b8. This
records the last observed wait, not proof of an outstanding mutex wait.
The extra debug.flag did not produce recomp.log on this launch.

The next diagnostic build reads debug.flag with open like audio-sample.flag,
adds stall markers to the audio log, and supports a temporary no-replay.flag
to isolate the file opened just before map load. Remove only debug.flag
and no-replay.flag after the test. The original audio-sample.flag predates it.

Diagnostic candidate SCZS00002, build-ps4/league2/SC2Z2.pkg, passed
pkg_validate and complete FTP readback to the PS4 (/data/pkg/SC2Z2.pkg).
SHA-256 49ed65d9ef72e1817a941e73c1afeae7a2fbaa19a8f27d064b7dab574607c415.
Host-side tests/ps4_diagnostics.sh passed including the overlay check.

## Physical ranked test with the public WSS bridge

PS4 SCZS00002 and Linux paired in room 9000. PS4 initialized
INetSession and sent the initial turn window. Linux stopped on an Actor
global config error with matching launch seed 1691540341. Room 7952
failed on the PS4 with the same error at seed 1158372418 even with
recording disabled. Earlier PS4 error entries also matched both previous
seeds. The reason for this intermittent load failure remains open.

Room 5390, seed 658745257, Linux host and physical PS4 guest, reached
tick 2700. All 28 common input digests matched, ending at 953ca833.
PS4 sent 28 commands and received four. Linux sent four and received 28.
The Linux operator selected four workers and assigned minerals. Counters
verify transport in both directions. The Linux UI showed Terran workers
although the lobby log labeled P1 Protoss and P2 Terran. Check race
mapping separately from network sync. No complete game verified yet.

## 2026-12-15 — Chrono Boost button

PS4 capture 20261215_210651_00412690 showed a purple Nexus command
button. TimeWarp is localized as Chrono Boost and references overpower.dds.
Core only resolves chronoboost.dds. The console and local enUS Core archive
both matched the manifest SHA-256. Test 3 overlays its hash table in memory
on read-only opens. The synthetic tests/chrono_icon.c test passed and a
64 KiB chunked read of the retail archive through the overlay let StormLib
read identical 23232-byte DDS files under both names. Linux and PS4 linked.
SCZS00003 passed pkg_validate and full FTP readback at /data/pkg/SC2Z3.pkg
SHA-256 471cc747c885e82986a31bff45f9e1c22790e80ef96f19ba0555280a14278ff6.
Installation and visual confirmation with Nexus selected remain pending.

## 2026-12-15 — Test 4 load recovery and Season Zero queue

Test 3 on the PS4 wrote skirmish MapInfo with Prot/Prot. Simple64 stalled
at frame 40 before gameplay. The last guest error report had no fixed seed
and recorded e_errorIdDamaged / Actor global config. This occurred before
the icon alias too. Three isolated Linux Skirmish attempts with Prot/Prot
ran without that report. A fourth reached a selectable Nexus, with the
button rendered (build-ps4/league4/linux-nexus.jpg).

Test 4 observes new guest GameLogs Error.txt writes only. When the actor
failure is logged and presentation stays stalled for eight seconds before
gameplay, the watchdog requests a fresh menu via LoadExec. No automatic
retry or concession. The matcher passed every split position and detected
nine historical occurrences in the PS4 log. Root cause and recovery on
physical hardware remain open.

Season Zero server update deployed after checking relay inactivity. Both
services were active and the loopback API returned season 00. All twelve
local league tests passed, including upgrade of existing no contests and
late matching results after requeue. A no contest by either participant
voids the game for both. The PS4 profile state still needs a live check.

SCZS00004 passed pkg_validate and full FTP readback from the PS4 /data/pkg/SC2Z4.pkg.
SHA-256 730b5e98be670ce59366717def84e3653f4269e9672d37076bbf5e108dc8c80a.

## 2026-12-15 — Test 4 physical Skirmish and Chrono Boost

SCZS00004 installed on the PS4. Simple64 Protoss vs Protoss stalled at frame
38 and logged Actor global config. The watchdog requested menu recovery.
A restart was observed, but automatic recovery without user intervention
was not confirmed. All six Core, Liberty and LibertyMulti Base/enUS SC2Data
archives on the console matched the manifest by full FTP SHA-256 readback.

Another launch with debug.flag reported UNKNOWN-TARGET in the guest fiber
(target 0, return 0101f189) before gameplay. A subsequent launch on the
same binary reached frame 1928, gameplay=1. The player confirmed the
Chrono Boost icon was visible on physical PS4. Both the failed and successful
launches reported four processors, mask 0xf. No CPU setting was changed.
The intermittent load failure and early crash remain unresolved.
Local logs in build-ps4/league4/stall.q06A include 212928-recomp.log
and playing-recomp.log. The temporary debug flag was removed after capture.
