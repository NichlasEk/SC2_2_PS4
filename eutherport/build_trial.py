"""Pair a private PS4-hosted DVD test with a verified MenuFix folder."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

import build_installer
from prepare import ROOT, digest

BASE = ROOT / "build-ps4"
SOURCE = BASE / "eutherport-local/release"
OUT = BASE / "eutherport-trial"
GAME = "StarCraft2-PS4-Local-MenuFix.pkg"


def main():
    os.umask(0o077)
    os.environ.setdefault("OO_PS4_TOOLCHAIN", "/opt/openorbis/OpenOrbis/PS4Toolchain")
    ep = Path(os.environ.get("EUTHERPORT_ROOT", build_installer.DEFAULT)).resolve(strict=True)
    index = json.loads((SOURCE / "media.json").read_text())
    del index["pkg/StarCraft2-PS4-Local.pkg"]
    pkg = BASE / "dist" / GAME
    index["pkg/" + GAME] = dict(size=pkg.stat().st_size, sha=digest(pkg))
    OUT.mkdir(exist_ok=True)
    if not (OUT / "Local").exists():
        with tempfile.TemporaryDirectory(dir=OUT) as tmp:
            stage = Path(tmp) / "Local"
            (stage / "pkg").mkdir(parents=True)
            subprocess.run(["cp", "-r", "--reflink=auto", SOURCE / "Local/sc2", stage / "sc2"], check=True)
            shutil.copyfile(pkg, stage / "pkg" / GAME)
            stage.rename(OUT / "Local")
    for n, (name, entry) in enumerate(index.items(), 1):
        print(f"Checking {n}/{len(index)} {name}", flush=True)
        if digest(OUT / "Local" / name) != entry["sha"]:
            raise ValueError(f"Trial data mismatch: {name}")
    (OUT / "media.json").write_text(json.dumps(index, indent=2))
    (OUT / "allowed.tsv").write_text("".join(
        f"{v['size']} {v['sha']} {name}\n" for name, v in index.items()))
    shutil.copytree(BASE / "disc-tools/browser", OUT / "build", dirs_exist_ok=True)
    shutil.copytree(ROOT / "eutherport/assets", OUT / "assets", dirs_exist_ok=True)
    build_installer.build(ep, OUT, local=True, trial=True)


if __name__ == "__main__":
    main()
