"""Prepare the private 5l folder and a byte-exact installer inventory."""
import hashlib
import json
from pathlib import Path
import runpy
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "build-ps4/eutherport"
PACKAGE = "StarCraft2-PS4-Online-Alpha5l.pkg"
PIN = "3b869c8d2a32244bd7e1c748c5882d47d59de69eb4c8e6747c5e3061bfa52770"


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def prepare():
    deploy = runpy.run_path(str(ROOT / "tools/eutherport-installer/server.py"))
    package = ROOT / "build-ps4/dist" / PACKAGE
    if digest(package) != PIN:
        raise SystemExit("Expected the hardware-tested Alpha 5l package")
    game = ROOT / "extracted/game"
    files = {f"sc2/{rel}": path for path, rel in deploy["game_files"](game, False)
             if rel.split("/")[0] in {"Battle.net", "Campaigns", "Maps", "Mods", "Support", "Versions", "Variables-Low720.txt"}}
    for shader in ("spirv", "gcn"):
        files[f"sc2/sc2-{shader}.pak"] = ROOT / f"extracted/sc2-{shader}-ps4-full.pak"
    files[f"pkg/{PACKAGE}"] = package
    for name in ("Versions/Base15405/SC2.exe", "Campaigns/Liberty.SC2Campaign/Base.SC2Maps",
                 "Campaigns/Liberty.SC2Campaign/base.SC2Assets", "Mods/Liberty.SC2Mod/base.SC2Assets"):
        if "sc2/" + name not in files:
            raise SystemExit(f"Missing game data {name}")
    if not any(deploy["game_files"](game, True)):
        raise SystemExit("Missing converted Melee maps")
    for name, path in files.items():
        if not path.is_file() or path.is_symlink() or not path.stat().st_size or any(c in name for c in "\r\n\\"):
            raise SystemExit(f"Invalid input {name}")
    OUT.mkdir(parents=True, exist_ok=True)
    target = OUT / "Alpha5l"
    if target.exists():
        raise SystemExit(f"Move the existing {target} before preparing a new folder")
    with tempfile.TemporaryDirectory(dir=OUT) as tmp:
        folder = Path(tmp) / "Alpha5l"
        index = {}
        for i, (name, src) in enumerate(sorted(files.items()), 1):
            print(f"[{i}/{len(files)}] {name}", flush=True)
            dest = folder / name
            dest.parent.mkdir(parents=True, exist_ok=True)
            subprocess.run(["cp", "--reflink=auto", src, dest], check=True)
            index[name] = dict(size=dest.stat().st_size, sha=digest(dest))
        if index["pkg/" + PACKAGE]["sha"] != PIN:
            raise SystemExit("Package changed during preparation")
        (OUT / "media.json").write_text(json.dumps(index, indent=2))
        (OUT / "allowed.tsv").write_text("".join(f"{e['size']} {e['sha']} {name}\n" for name, e in index.items()))
        folder.rename(target)
    print(target, len(index), sum(v["size"] for v in index.values()))


if __name__ == "__main__":
    prepare()
