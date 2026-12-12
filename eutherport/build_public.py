"""Build the data receiver with a fixed manifest and no local game payload."""
import json
import os
from pathlib import Path
import shutil

import build_installer
from disc import fingerprint, GAME_SHA, NAMES, TOOLS
from from_game import SHADERS
from prepare import ROOT

OUT = ROOT / "build-ps4/eutherport-public"


def main():
    os.environ.setdefault("OO_PS4_TOOLCHAIN", "/opt/openorbis/OpenOrbis/PS4Toolchain")
    ep = Path(os.environ["EUTHERPORT_ROOT"]).resolve(strict=True)
    manifest = Path(__file__).with_name("data-manifest.tsv")
    inventory = {}
    expected = {"sc2/" + name for name in NAMES}
    packs = {"sc2/sc2-" + k + ".pak": SHADERS[f"sc2-{k}-ps4-full.pak"] for k in ("gcn", "spirv")}
    for line in manifest.read_text().splitlines():
        size, sha, name = line.split(" ", 2)
        if name in inventory or int(size) <= 0:
            raise ValueError(name)
        inventory[name] = dict(size=int(size), sha=sha, source="disc" if name in expected else "graphics")
    if set(inventory) != expected.union(packs) or fingerprint(inventory) != GAME_SHA:
        raise ValueError("Unexpected data manifest")
    if any(inventory[k]["sha"] != sha for k, sha in packs.items()):
        raise ValueError("Unexpected graphics manifest")
    OUT.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(manifest, OUT / "allowed.tsv")
    (OUT / "media.json").write_text(json.dumps(inventory, indent=2))
    (OUT / "build").mkdir(exist_ok=True)
    for name in ("disc.js", "disc.wasm", "install-disc.js"):
        shutil.copyfile(TOOLS / "browser" / name, OUT / "build" / name)
    shutil.copytree(ROOT / "eutherport/assets", OUT / "assets", dirs_exist_ok=True)
    build_installer.build(ep, OUT, public_iso=True)


if __name__ == "__main__":
    main()
