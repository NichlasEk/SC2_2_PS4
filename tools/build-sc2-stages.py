"""Generate a private, executable-bound GCN library from the PS4 shader pack."""
from collections import Counter
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

stack, pak, header = map(Path, sys.argv[1:])
root = Path(__file__).resolve().parents[1]
data = pak.read_bytes()
magic, version, count, index, length = struct.unpack_from("<8sIIQQ", data)
if (magic, version, index, length) != (b"SC2SPV01", 1, 64, len(data)):
    raise ValueError("Invalid shader pack")
inputs = {}
counts = Counter()
for i in range(count):
    key, ps, _, _, words, shadows, _, offset = struct.unpack_from("<QBBHIIIQ", data, index + i * 96)
    if ps not in (0, 1) or shadows:
        raise ValueError("Unexpected stage or shadow variant in the PS4 pack")
    stage, uniforms, textures = (5, 0x8002, 0x7ffc) if ps else (1, 0x8001, 0)
    source = data[offset:offset + 4*words]
    if len(source) != 4*words or source[:4] != bytes.fromhex("03022307"):
        raise ValueError(f"Bad SPIR-V at pack index {i}")
    inputs[stage, uniforms, textures, source] = f"{key:016x}"
    counts[stage] += 1

def builtin(filename, name, stage, uniforms, textures):
    text = (root / "runtime/d3d9" / filename).read_text()
    body = re.search(r"\b" + name + r"\s*\[\d*\]\s*=\s*\{([^}]+)\}", text).group(1)
    words = [int(x, 16) for x in re.findall(r"0x[0-9a-fA-F]+", body)]
    inputs[stage, uniforms, textures, struct.pack(f"<{len(words)}I", *words)] = name

builtin("ps4_blit_spv.h", "k_ps4_blit_vs_spv", 1, 0, 0)
builtin("ps4_blit_spv.h", "k_ps4_blit_fs_spv", 5, 0, 1)
builtin("shaders/ps4_cursor_spv.h", "ps4_cursor_spv", 5, 0, 1)
builtin("shaders/lumiere_vert.h", "spv_lumiere_vert", 1, 0, 0)
builtin("shaders/lumiere_frag.h", "spv_lumiere_frag", 5, 0, 0)
builtin("shaders/lumiere_frag.h", "spv_lumiere_frag", 5, 0x8002, 0x7ffc)

def neutral_grade(source):
    """Keep the tonemapped RGB in r0 when a PS4 volume LUT cannot be sampled."""
    if hashlib.sha256(source).hexdigest() != "379a2468b7131031a049cfede293007fa8dbe5e6d1ba4ec5ddb602ae5f32a37a":
        raise ValueError("Unexpected Mar Sara grading shader")
    # In this exact module, %34 is r0 and already contains the RGB used as
    # the LUT coordinates. The original shader sets output alpha separately.
    # Drop the unused sampler load, coordinate loads/shuffles, sample and store.
    words = struct.unpack(f"<{len(source)//4}I", source)
    start = end = None
    i = 5
    while i < len(words):
        length, op = words[i] >> 16, words[i] & 0xffff
        if op == 61 and words[i+2] == 200:
            start = i
        if op == 62 and words[i+1:i+3] == (34, 203):
            end = i + length
        i += length
    if start is None or end is None or start >= end:
        raise ValueError("Missing color LUT lookup")
    return source[:4*start] + source[4*end:]

with tempfile.TemporaryDirectory(dir=header.parent) as tmp:
    compiler = Path(tmp) / "compile-stage"
    subprocess.run(["c++", "-I", stack/"libpsbc", Path(__file__).with_name("compile-sc2-stage.cpp"),
                    stack/"libpsbc.a", "-pthread", "-lm", "-o", compiler], check=True)
    records = []
    blob = bytearray()
    for (stage, uniforms, textures, source), label in inputs.items():
        # Keep the original module as the cache key for the unchanged on-console pack.
        compiled_source = neutral_grade(source) if label == "de936e96f6262a87" else source
        frame = struct.pack("<4I", len(compiled_source)//4, stage, uniforms, textures) + compiled_source
        proc = subprocess.run([compiler], input=frame, capture_output=True)
        if proc.returncode or not proc.stdout:
            raise RuntimeError(f"Failed to compile {label}: {proc.stderr.decode(errors='replace')}")
        at = len(blob)
        blob.extend(source)
        blob.extend(proc.stdout)
        records.append((len(source), stage, uniforms, textures, at, len(proc.stdout)))
        if len(records) % 400 == 0:
            print(f"Compiled {len(records)}/{len(inputs)}", flush=True)
    # Index sorted by input size; exact content and layout are checked at runtime.
    blob_path = header.with_suffix(".bin")
    temp_blob = Path(tmp)/"blob"
    temp_blob.write_bytes(blob)
    temp_header = Path(tmp)/"index"
    with temp_header.open("w") as out:
        asm = '.pushsection .rodata\n.balign 16\n.globl sc2_offline_blob\nsc2_offline_blob:\n.incbin ' + json.dumps(str(blob_path.resolve())) + '\n.popsection'
        print(f'__asm__({json.dumps(asm)});', file=out)
        print('extern const unsigned char sc2_offline_blob[];', file=out)
        print('static const OfflineStage offline_stages[] = {', file=out)
        for row in sorted(records):
            print('    {' + ', '.join(map(str,row)) + '},', file=out)
        print('};', file=out)
    temp_blob.replace(blob_path)
    temp_header.replace(header)
    print(f"Pack {count}: VS={counts[1]} PS={counts[5]}; unique stage/layout records={len(records)}; blob sha256={hashlib.sha256(blob).hexdigest()}")
