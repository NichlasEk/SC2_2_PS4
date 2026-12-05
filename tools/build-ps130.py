"""Generate private, build-local input and GCN arrays for the PS 130 experiment."""
import hashlib
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

stack, pak, header = map(Path, sys.argv[1:])
data = pak.read_bytes()
magic, version, count, index, length = struct.unpack_from("<8sIIQQ", data)
if (magic, version, index, length) != (b"SC2SPV01", 1, 64, len(data)):
    raise ValueError("Invalid SC2 SPIR-V pack")
matches = []
for i in range(count):
    key, stage, _, _, words, _, _, offset = struct.unpack_from("<QBBHIIIQ", data, index + i * 96)
    if key == 0x46814C99495D7A5D and stage == 1 and words * 4 == 18412:
        matches.append(data[offset:offset + 18412])
if len(matches) != 1 or len(matches[0]) != 18412:
    raise ValueError("Expected exactly one complete PS 130 candidate")
spirv = matches[0]
with tempfile.TemporaryDirectory(dir=header.parent) as tmp:
    compiler = Path(tmp) / "compile-ps130"
    subprocess.run(["c++", "-I", stack / "libpsbc", Path(__file__).with_name("compile-ps130.cpp"),
                    stack / "libpsbc.a", "-pthread", "-lm", "-o", compiler], check=True)
    binary = subprocess.run([compiler], input=spirv, stdout=subprocess.PIPE, check=True).stdout
    generated = Path(tmp) / header.name
    with generated.open("w") as out:
        for name, blob in (("spirv", spirv), ("gcn", binary)):
            digest = hashlib.sha256(blob).hexdigest()
            print(f"PS 130 {name}: {len(blob)} bytes sha256={digest}")
            if name == "gcn":
                print(f'#define PS130_GCN_SHA256 "{digest}"', file=out)
            print(f"static const unsigned char ps130_{name}[] = {{", file=out)
            for i in range(0, len(blob), 16):
                print("    " + ", ".join(hex(b) for b in blob[i:i+16]) + ",", file=out)
            print("};", file=out)
    generated.replace(header)
