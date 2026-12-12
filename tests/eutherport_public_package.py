"""Audit the extracted public receiver against its inputs and public file list."""
import json
from pathlib import Path
import filecmp
import sys

repo = Path(__file__).resolve().parents[1]
out = repo / "build-ps4/eutherport-public"
root = Path(sys.argv[1]).resolve(strict=True)
files = {p.relative_to(root).as_posix() for p in root.rglob("*") if p.is_file()}
inputs = {
    "eboot.bin": out / "ps4/app/eboot.bin",
    "StormLib-LICENSE.txt": repo / "build-ps4/disc-tools/StormLib/LICENSE",
    "sc2-hyperion.mod": repo / "eutherport/assets/sc2-hyperion.mod",
    "assets/bg.jpg": repo / "eutherport/assets/bg.jpg",
    "assets/art.png": repo / "eutherport/assets/art.png",
    "allowed.tsv": repo / "eutherport/data-manifest.tsv",
    "site.html": out / "site.html",
    "media.json": out / "media.json",
    "build/install-disc.js": repo / "eutherport/browser/install-disc.js",
    "build/disc.js": repo / "build-ps4/disc-tools/browser/disc.js",
    "build/disc.wasm": repo / "build-ps4/disc-tools/browser/disc.wasm",
}
allowed = set(inputs) | {"sce_module/libSceFios2.prx", "sce_module/libc.prx",
                         "sce_sys/about/right.sprx", "sce_sys/keystone"}
assert files == allowed, files ^ allowed
for name, path in inputs.items():
    assert filecmp.cmp(root / name, path, shallow=False), name
inv = json.loads((root / "media.json").read_text())
assert len(inv) == 41 and all(k.startswith("sc2/") for k in inv)
assert sum(entry["source"] == "disc" for entry in inv.values()) == 39
assert {k for k in inv if inv[k]["source"] == "graphics"} == {"sc2/sc2-gcn.pak", "sc2/sc2-spirv.pak"}
assert b"/private/" not in (root / "eboot.bin").read_bytes()
assert 'id="packs"' in (root / "site.html").read_text()
print("Public receiver verified", len(files), "files, 39 disc and 2 graphics manifest entries")
