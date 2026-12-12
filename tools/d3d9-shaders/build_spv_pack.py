#!/usr/bin/env python3
"""
build_spv_pack.py — Parallel D3D9 SM2/3 bytecode -> SPIR-V -> sc2-spirv.pak (SC2SPV01) builder.

Uses d3d9sm.py + d3d9-vers-spirv.py (MIT, elkir0/sc2-android-recomp) across all CPU cores
to translate dumped/extracted D3D9 shader .bin files into the mmap-ready sc2-spirv.pak format
loaded by runtime/d3d9/sc2_spv_pack.c.

Usage:
    python3 tools/d3d9-shaders/build_spv_pack.py <shaders_dir> <out.pak> [-j N] [--skip-val]
"""
import argparse
import ctypes
import importlib.util
import os
import struct
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ProcessPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)


def _load_translator():
    spec = importlib.util.spec_from_file_location(
        "d3d9_vers_spirv", os.path.join(HERE, "d3d9-vers-spirv.py")
    )
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


_MOD = None


_compile = None


def _init_worker(library=None):
    global _MOD, _compile
    if library:
        _compile = ctypes.CDLL(library).compile_shader
        _compile.argtypes = [ctypes.c_char_p, ctypes.c_int, ctypes.POINTER(ctypes.c_size_t)]
        _compile.restype = ctypes.c_void_p
    _MOD = _load_translator()


# Fixed-function UI passes created at runtime, absent from baselineCache.
UI_KEYS = (0xfe1eb3817fe96add, 0xd22b23e991b089a2, 0xf8715a957d2dd418)


def ui_pass(key):
    pixel = key != UI_KEYS[2]
    # Empty shader model 2 program. Use the translator's standard ABI and epilogue.
    t = _MOD.Traducteur(struct.pack("<II", 0xffff0200 if pixel else 0xfffe0200, 0xffff))
    t.entrees = [(0, 0, 0)]
    if key == UI_KEYS[0]:
        t.lignes = ["    oC0 = v0;"]
    elif pixel:
        t.entrees_t = [0]
        t.samplers = {0: 2}
        t.temps.add(0)
        t.lignes = ["    r0 = texture(s0, vec4(t0).xy);", "    r0 = r0 * v0;", "    oC0 = r0;"]
    else:
        t.entrees.extend([(1, 10, 0), (2, 5, 0)])
        t.temps.add(0)
        t.lignes = ["    r0 = v0.yyyy * K.c[1];",
                    "    r0 = v0.xxxx * K.c[0] + r0;",
                    "    r0 = v0.zzzz * K.c[2] + r0;",
                    "    oPos = r0 + K.c[3];",
                    "    ov[0] = v1 * K.c[4];", "    ov[2] = v2;"]
    return t


def _translate_one(args):
    path, fname, skip_val = args
    try:
        if path is None:
            h = int(fname[3:-4], 16)
            t = ui_pass(h)
        else:
            code = open(path, "rb").read()
            h = _MOD.fnv1a64(code)
            t = _MOD.Traducteur(code)
        glsl = t.glsl((0,)) if path is None and t.ps else t.glsl()
    except Exception as e:
        return None, (fname, f"glsl: {e}")

    if _compile and skip_val:
        size = ctypes.c_size_t()
        ptr = _compile(glsl.encode(), int(t.ps), ctypes.byref(size))
        if ptr:
            return _entry(t, h, ctypes.string_at(ptr, size.value))
        # Fall back to the CLI for diagnostics.
    ext = ".frag" if t.ps else ".vert"
    with tempfile.TemporaryDirectory() as tmp:
        gpath = os.path.join(tmp, "s" + ext)
        spath = os.path.join(tmp, "s.spv")
        with open(gpath, "w") as f:
            f.write(glsl)
        r = subprocess.run(
            ["glslangValidator", "-V", "-S", "frag" if t.ps else "vert", "-o", spath, gpath],
            capture_output=True,
            text=True,
        )
        if r.returncode != 0 or not os.path.exists(spath):
            msg = (r.stdout + r.stderr).strip().splitlines()
            return None, (fname, f"glslang: {msg[-1] if msg else 'fail'}")
        if not skip_val:
            rv = subprocess.run(["spirv-val", spath], capture_output=True, text=True)
            if rv.returncode != 0:
                msg = (rv.stdout + rv.stderr).strip().splitlines()
                return None, (fname, f"spirv-val: {msg[-1] if msg else 'fail'}")
        spv = open(spath, "rb").read()

    return _entry(t, h, spv)


def _entry(t, h, spv):
    fname = f"{h:016x}"
    if len(spv) < 4 or (len(spv) & 3) != 0:
        return None, (fname, "invalid spv size")
    if struct.unpack_from("<I", spv, 0)[0] != 0x07230203:
        return None, (fname, "bad spv magic")

    entrees = list(t.entrees[:16])
    samplers = [t.samplers.get(k, 0) for k in range(16)]
    return (h, 1 if t.ps else 0, entrees, samplers, spv), None


def write_pack(entries, out_path):
    # Dedupe & sort by (hash, ps)
    by_key = {}
    for e in entries:
        by_key[(e[0], e[1])] = e
    items = [by_key[k] for k in sorted(by_key.keys())]
    n = len(items)

    off_index = 64
    cur = off_index + n * 96
    if cur & 15:
        cur = (cur + 15) & ~15

    offsets = []
    for h, ps, entrees, samplers, spv in items:
        offsets.append(cur)
        cur += len(spv)
        if cur & 15:
            cur = (cur + 15) & ~15
    total_size = cur

    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    tmp_path = out_path + ".tmp"
    with open(tmp_path, "wb") as f:
        # 64-byte header
        f.write(b"SC2SPV01")
        f.write(struct.pack("<IIQQ", 1, n, off_index, total_size))
        f.write(b"\x00" * 32)
        # 96-byte index entries
        for (h, ps, entrees, samplers, spv), off_spv in zip(items, offsets):
            nent = min(len(entrees), 16)
            nmots = len(spv) // 4
            f.write(struct.pack("<QBBHIIIQ", h, ps, nent, 0, nmots, 0, 0, off_spv))
            ent_bytes = bytearray(48)
            for i in range(nent):
                r, u, x = entrees[i]
                ent_bytes[i * 3 + 0] = r & 0xFF
                ent_bytes[i * 3 + 1] = u & 0xFF
                ent_bytes[i * 3 + 2] = x & 0xFF
            f.write(ent_bytes)
            f.write(bytes(s & 0xFF for s in samplers[:16]))
        # Pad before blobs
        pos = f.tell()
        if pos < (offsets[0] if offsets else total_size):
            f.write(b"\x00" * ((offsets[0] if offsets else total_size) - pos))
        # Blobs
        for (h, ps, entrees, samplers, spv), off_spv in zip(items, offsets):
            assert f.tell() == off_spv, f"offset mismatch {f.tell()} != {off_spv}"
            f.write(spv)
            rem = len(spv) & 15
            if rem:
                f.write(b"\x00" * (16 - rem))
        assert f.tell() == total_size
    os.replace(tmp_path, out_path)
    return n, total_size


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("shaders_dir")
    ap.add_argument("out_pak")
    ap.add_argument("-j", "--jobs", type=int, default=os.cpu_count() or 8)
    ap.add_argument("--skip-val", action="store_true")
    ap.add_argument("--compiler-library", help="Use glslang_worker.so with --skip-val")
    ap.add_argument("--boot-list", help="Include runtime UI passes and write a boot subset")
    ap.add_argument("--boot-output")
    args = ap.parse_args()
    if bool(args.boot_list) != bool(args.boot_output):
        ap.error("Set --boot-list and --boot-output together")

    files = sorted(
        f for f in os.listdir(args.shaders_dir)
        if f.endswith(".bin") and f[:3] in ("vs_", "ps_")
    )
    t0 = time.time()
    work = [(os.path.join(args.shaders_dir, f), f, args.skip_val) for f in files]
    if args.boot_list:
        # Same unsupported SM2 loop programs omitted in the tested 5l pack.
        unsupported = {"vs_06b1fbd215286417.bin", "vs_142e67baf6da1eaa.bin"}
        work = [item for item in work if item[1] not in unsupported]
        for key in UI_KEYS:
            name = ("vs" if key == UI_KEYS[2] else "ps") + f"_{key:016x}.bin"
            if name not in files:
                work.append((None, name, args.skip_val))
    print(f"[spv-pack] Translating {len(work)} shaders with {args.jobs} workers...")
    ok, fail = [], []
    with ProcessPoolExecutor(max_workers=args.jobs, initializer=_init_worker, initargs=(args.compiler_library,)) as ex:
        for i, (res, err) in enumerate(ex.map(_translate_one, work, chunksize=8), 1):
            if res is not None:
                ok.append(res)
            else:
                fail.append(err)
            if i % 500 == 0 or i == len(work):
                dt = time.time() - t0
                print(f"[spv-pack] {i}/{len(work)} ({len(ok)} ok, {len(fail)} skipped) in {dt:.1f}s", flush=True)

    if args.boot_list:
        with open(args.boot_list) as stream:
            wanted = set(stream.read().splitlines())
        subset = [e for e in ok if ("ps" if e[1] else "vs") + f"_{e[0]:016x}.bin" in wanted]
        if len(subset) != len(wanted) or not wanted or fail:
            raise SystemExit(f"Boot shaders {len(subset)}/{len(wanted)}, failures {fail[:5]}")
        write_pack(subset, args.boot_output)
    n, sz = write_pack(ok, args.out_pak)
    print(f"[spv-pack] Wrote {args.out_pak}: {n} entries, {sz / 1048576.0:.2f} MiB ({time.time() - t0:.1f}s)")


if __name__ == "__main__":
    main()
