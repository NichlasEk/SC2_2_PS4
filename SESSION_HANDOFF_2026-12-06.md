# SC2 PS4 Performance Session Handoff (2026-12-06)

## Sammanfattning av dagens resultat (Mission 3 *Zero Hour*, **Medium**-grafik)
Mission 3 på fysisk PS4 (`192.168.32.242:2121`, Medium `Variables.txt`) klättrade från **5,9–7,3 fps (136–169 ms)** i morse till **15,5–16,36 fps median (61,1–64,5 ms)** och **17,10 fps topp** rakt i tidig 590–620-draw-strid (**~2,5× snabbare**, 100 % original Medium-grafik, stabil 1:a-försöks-boot).

### Verifierad progression på PS4 (`#1500–#2075`, Mission 3 Medium)

| Build | Commit | Median draws | Median FPS | `avg_ms` | `ms / 100d` | `outside` | `r1` | `r2` | `r3` | Max FPS |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Morgon-baslinje | — | ~600 | ~6,6 fps | ~150 ms | ~25,0 | ~130 ms | — | — | — | 7,3 |
| `FastAllocCOM` | `5c9633c` | ~600 | ~12,2 fps | ~82 ms | ~13,7 | — | — | — | — | 12,57 |
| `FlagFuse` | `e38a4fa` | ~600 | ~12,7 fps | 77,2 ms | ~12,9 | — | — | — | — | 12,96 |
| `InlineCRT` | `f5cba30` | ~600 | ~12,5 fps | ~80 ms | ~13,3 | 70,1 ms | — | 10,7 | — | — |
| `AudioCache+FileCache256` | `154fa93` | ~600 | ~12,1 fps | ~82 ms | ~13,6 | — | — | — | — | 12,33 |
| `FastCOM` | `e24b3ae` | ~580 | ~15,1 fps | 66,4 ms | ~11,4 | — | — | — | — | 17,50 |
| `FastDrawFP` | `2bb6de8` | 657 | 11,70 fps | 85,4 ms | 13,00 | 77,69 ms | 19,60 | 11,84 | 8,03 | 12,85 |
| `FastX87` | `e244719` | 581 | 12,93 fps | 77,4 ms | 13,32 | 73,63 ms | 18,35 | 10,78 | 8,29 | 14,14 |
| `FastX87v2` | `4acfd52` | 676 | 12,19 fps | 82,1 ms | 12,14 | 74,72 ms | 15,82 | 11,28 | 6,95 | 17,14 |
| `FastFCom` | `68efdf0` | 604 | 12,60 fps | 79,3 ms | 13,14 | 68,23 ms | 13,56 | 10,14 | 8,08 | 30,65 |
| `FastDispatchFlag` | `6dbb408` | 704 | 12,35 fps | 81,0 ms | 11,51 | 73,76 ms | 17,61 | 10,80 | 6,50 | 13,81 |
| `FastSync` | `85e018c` | 688 | 12,86 fps | 77,7 ms | 11,29 | 69,58 ms | 13,73 | 10,02 | 6,11 | 13,65 |
| `FastSSE` | `fdbb711` | 613 | 13,34 fps | 75,0 ms | 12,23 | 68,09 ms | 14,37 | 9,78 | 8,09 | 30,46 |
| `FastCOMv2` | `5db1f8d` | 578 | 14,59 fps | 68,6 ms | 11,87 | 66,23 ms | 13,28 | 9,62 | 7,16 | 15,16 |
| `FastX87v3` | `f116ded` | 638 | 14,30 fps | 69,9 ms | 10,96 | 65,47 ms | 13,91 | 9,13 | 6,69 | 15,09 |
| `FastLeaf` | `906ce94` | 585 | 15,35 fps | 65,2 ms | 11,15 | 63,41 ms | 13,73 | 8,63 | 7,17 | 30,52 |
| `FastLeafv2` | `fbd1325` | 625 | 14,60 fps | 68,5 ms | 10,97 | 66,38 ms | 15,68 | 9,01 | 6,74 | 15,28 |
| `FastHiddenO2` | `2b6d545` | 630 | 14,59 fps | 68,5 ms | 10,88 | 64,37 ms | 12,69 | 8,79 | 6,99 | 16,00 |
| `FastThinLTO` | `8dadf2d` | 616 | 15,32 fps | 65,3 ms | 10,60 | 61,03 ms | 12,42 | 8,70 | 6,39 | 15,70 |
| `FastThinLTOv2` | `158aaae` | 593 | **16,36 fps** | **61,1 ms** | **10,31** | **59,31 ms** | **12,42** | **8,42** | 6,57 | **17,10** |
| `FastHotLayout` | *(latest)* | 621 | 15,49 fps | 64,5 ms | 10,39 | 65,68 ms | 16,34 | 8,65 | 6,43 | 17,01 |

*(Obs: enstaka frames på `FastThinLTOv2` var nere på `outside = 49,3 ms` vid 590 draws!)*

---

## Alla optimeringar som är klara och i `main`
1. **Minne & I/O:**
   - Native O(1) 28-bin `dlmalloc` (`runtime/recomp_runtime.c`) med exakt `realloc_in_place` (`allow_move=0`) — fixade även intermittent boot-krasch.
   - 256 MiB `WB_ONION` 4-way blockcache (4 096 × 64 KiB, 75 % träffgrad) i `runtime/recomp_win32.c` (exkl. `.bin`/`.txt`/`.SC2Bank`).
   - 128 MiB / 2 048-post Vorbis PCM-cache i `runtime/d3d9/sc2_audio_mix.c` + fast-path för `setLoopCount`/`setLoopPoints` i `sc2_audio_worker.inc` (0 `[audio-gate]`-spikar).
2. **Liftern (`tools/lift_x86.py` + `runtime/recomp_cpu.h`):**
   - Full ALU + FP (`comiss`/`ucomiss`/`comisd`/`ucomisd`/`fcomi*`) + `fcom*/fucom*/ftst + fnstsw ax + test ah + jcc` (−90 % `fpu_cmp`) + `lahf + test ah + jcc` (−97 % `fpu_cmpi`, −94 % `lahf`) + `switch_targets` flagglivslängd.
   - Multi-djup x87-registerpromotion (djup 1–8, längd upp till 96, inkl. SSE mid-ops och inlinade `_CI*`-matteanrop direkt på lokala `double _f0.._f7`).
   - 16-byte-alignad `RecompXmm` + native x86-64 SSE2-intrinsics (`_mm_add_ps`, `_mm_mul_ps`, `_mm_max_ps`, `_mm_min_ps`, `_mm_shuffle_ps`, `_mm_cvtsi32_si128`, `_mm_setzero_ps`, osv.) — eliminerade 10 173 `movss [mem]` store-forwarding-stalls och krympte `fn_009c3c10` −29 %.
   - Inlining av 18 IAT-thunks (`memcpy`/`memmove`/`memset`/`memcmp`/`strlen`/`_CI*`/`Interlocked*`/`EnterCriticalSection`/`LeaveCriticalSection`/`TlsGetValue`/`GetCurrentThreadId`).
   - Direkt-inlining av 3 598 små raka leaf-funktioner (0 `push32`, 0 `call`) + `generated/leaf_inline.h` med 2 192 `static inline` leaf-funktioner (totalt ~23 000 inlinade direktanrop).
3. **Runtime, Sync & D3D9 COM:**
   - User-space rekursiv CAS-snabbväg `FastCS` i `runtime/recomp_win32_sc.c` (0 syscalls på okonkurrerade `CriticalSection`) + 1-instruktions inline `recomp_tls_get` i `runtime/recomp_cpu.h`.
   - 79-bytes stack-fri tail-call `recomp_call` i `runtime/recomp_runtime.c`.
   - Zero-frame `sc2_com_call` fast-path + vertex-decl-cache + textur-/RT-/skuggdjupscache + bulk `CONSTS` + `memset`-fri `dessin_reel` + partiell `d3dv_dessin`-kopia + 16-platsers VS/PS-konstantcache i `runtime/d3d9/sc2_d3d9.c` och `sc2_d3d9_rt.inc`.
4. **Kompilator & Länkning (`CMakeLists.txt`):**
   - `-O2 -flto=thin -ffunction-sections -fvisibility=hidden -fno-asynchronous-unwind-tables -fno-stack-protector -fno-math-errno -fno-trapping-math` på `sc2_lifted` + `-Wl,--lto-O2,--thinlto-cache-dir=...,--symbol-ordering-file=tools/hot_syms.txt`.
   - ThinLTO-cachen kapade byggtiden till ~1 min 28 s!

---

## Idéer & nästa steg för att ta de sista ~10 ms till 20 fps på Medium
1. **Riktig live-profilering av `outside` (59 ms) efter alla dagens optimeringar:**
   - Alla gamla `[guest-hot]`-loggar är från före `FastX87`/`FastSSE`/`FastSync`/`FastLeaf`/`FastThinLTO`.
   - Kör `sc2_ps4_profile_guest(cpu)` en gång på frame `#1500` (enkel 1-rads-trigger i `sample_present` i `sc2_d3d9.c` som samplar i 4 sek) så vi ser de **nya** topp-20 hetaste funktionerna i `outside` idag!
   - Använd den nya listan både för att uppdatera `tools/hot_syms.txt` (med riktiga toppträffar!) och för att hitta nya heta x86-mönster eller 2–3 enskilda jätteheta funktioner (t.ex. skinning, pathfinding, frustum-culling) som kan handoptimeras i C!
2. **Fusera `fld; fld; fcom* + fnstsw/lahf + test ah + jcc` inne i `_try_promote_x87_chain`:**
   - Fortfarande ~45 000 `fpu_push` / ~158 000 `fpu_slot` kvar — en stor del är `fld a; fld b; fcom*` som bryter kedjan.
3. **Kolla vad som kostar ~7–8 ms i icke-`DrawIndexedPrimitive` COM-anrop (`com = 12,0 ms`, `DrawIndexedPrimitive = 4,8 ms`):**
   - Logga topp-5 COM-metoder på samplade frames (inte bara `top=DrawIndexedPrimitive`). Kan finnas lätta 1–2 ms i `SetVertexShaderConstantF`, `SetPixelShaderConstantF`, `b_Lock` eller `SetRenderState`.
4. **Multitrådning i SC2 (`SC2_PROCESSOR_MASK` / `Variables.txt`):**
   - Kolla om SC2:s egna worker-trådar (`tid=2003`, `tid=2004`, just nu nästan helt idle: 0,5 ms CPU på 2,4 s!) kan aktiveras för animation/fysik/skinning via `GetSystemInfo` / `Variables.txt` (PS4 har 6 spelkärnor!).
5. **Kommandon & miljö (snabbreferens):**
   - PS4: `192.168.32.242:2121` (GoldHEN FTP), Medium `Variables.txt` aktivt (backup: `build-ps4/diagnostics/Variables.txt.med`), `/data/sc2/sc2_args.txt` = `-run Campaign/TRaynor03.SC2Map`.
   - Omlyft: `python3 tools/lift_x86.py` (~90 s)
   - Bygge: `./tools/build-ps4.sh` (~1,5 min med ThinLTO-cache, ~15 s för bara C-runtime)
   - Packa: `python3 tools/package-ps4.py` → `build-ps4/dist/StarCraft2-PS4-NoData.pkg`
   - Uppladdning + SHA-256-verifiering:
     ```bash
     curl -sS -T build-ps4/dist/StarCraft2-PS4-NoData.pkg ftp://192.168.32.242:2121/data/pkg/<Namn>.pkg && \
     curl -sS ftp://192.168.32.242:2121/data/pkg/<Namn>.pkg | sha256sum
     ```
   - **Viktigt:** Rör aldrig `.bin`-shadercacher i `FileCache`, använd aldrig `sigaction(..., SA_SIGINFO)` på PS4, och håll alltid PS4 på **Medium** `Variables.txt`!
