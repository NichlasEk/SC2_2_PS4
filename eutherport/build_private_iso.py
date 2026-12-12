"""Private hardware test only. The resulting PKG contains local game material."""
import json
import os
from pathlib import Path
import shutil
import zlib
from concurrent.futures import ThreadPoolExecutor

import build_installer
from build_trial import BASE, GAME, SOURCE
from disc import GAME_SHA, NAMES, fingerprint
from prepare import ROOT, digest

OUT = BASE / "eutherport-private-iso"


def main():
    os.umask(0o077)
    os.environ.setdefault("OO_PS4_TOOLCHAIN", "/opt/openorbis/OpenOrbis/PS4Toolchain")
    ep = Path(os.environ.get("EUTHERPORT_ROOT", build_installer.DEFAULT)).resolve(strict=True)
    reference = json.loads((SOURCE / "media.json").read_text())
    if fingerprint(reference) != GAME_SHA:
        raise ValueError("Wrong retail build")
    index = {"sc2/" + n: dict(reference["sc2/" + n], source="disc") for n in NAMES}
    (OUT / "private").mkdir(parents=True, exist_ok=True)
    for label, name in (("spirv", "sc2/sc2-spirv.pak"), ("gcn", "sc2/sc2-gcn.pak"), ("game", "pkg/" + GAME)):
        src = BASE / "dist" / GAME if label == "game" else SOURCE / "Local" / name
        sha = digest(src)
        if label != "game" and sha != reference[name]["sha"]:
            raise ValueError(name)
        index[name] = dict(size=src.stat().st_size, sha=sha, source="private")
        link = OUT / "private" / (label + ".dat")
        link.unlink(missing_ok=True)
        with src.open("rb") as f, link.open("xb") as dest, ThreadPoolExecutor(6) as pool:
            # Little-endian length and one zlib stream per 256 KiB output block.
            while chunks := list(filter(None, (f.read(262144) for _ in range(12)))):
                for payload in pool.map(zlib.compress, chunks):
                    dest.write(len(payload).to_bytes(4, "little"))
                    dest.write(payload)
    (OUT / "media.json").write_text(json.dumps(index, indent=2))
    (OUT / "allowed.tsv").write_text("".join(
        f"{v['size']} {v['sha']} {name}\n" for name, v in index.items()))
    shutil.copytree(BASE / "disc-tools/browser", OUT / "build", dirs_exist_ok=True)
    shutil.copytree(ROOT / "eutherport/assets", OUT / "assets", dirs_exist_ok=True)
    build_installer.build(ep, OUT, private_iso=True)


if __name__ == "__main__":
    main()
