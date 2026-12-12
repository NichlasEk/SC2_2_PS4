"""Private, local WoL enUS DVD import. No Windows installer is executed."""
from concurrent.futures import ThreadPoolExecutor, as_completed
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from prepare import ROOT, digest

# Contiguous Installer Tome extent of the US Wings of Liberty 1.0 UDF DVD.
DISC_SIZE = 7506198528
START = 3495936
SIZE = 7438707184
TOME_SHA = "5656ba6c1497fd911e392e9dc2a0358dc63ccb4907e73e4ff100048721eceeec"
GAME_SHA = "b81b27aad1bb59c3b88b6c55414e2a4f9444f02f00adb6e6d494daf06e0f4ed8"
NAMES = (ROOT / "eutherport/retail-files.txt").read_text().splitlines()
BASE = ROOT / "build-ps4/eutherport-iso"
TOOLS = ROOT / "build-ps4/disc-tools"
PKG = "StarCraft2-PS4-Local.pkg"


def receive(stream, path, report):
    remaining = SIZE
    h = hashlib.sha256()
    with path.open("xb") as out:
        while remaining:
            block = stream.read(min(4 << 20, remaining))
            if not block:
                raise ValueError("Incomplete ISO transfer")
            h.update(block)
            out.write(block)
            remaining -= len(block)
            report(f"Reading DVD · {(SIZE - remaining) * 100 // SIZE}%")
    if h.hexdigest() != TOME_SHA:
        raise ValueError("Unexpected DVD data. Use the US Wings of Liberty 1.0 disc.")


def game_hash(game):
    h = hashlib.sha256()
    for i, name in enumerate(NAMES, 1):
        print(f"Checking {i}/{len(NAMES)} · {name}", flush=True)
        h.update(digest(game / name).encode())
    return h.hexdigest()


def extract(tome, game):
    def rebuild(name):
        out = game / name
        out.parent.mkdir(parents=True, exist_ok=True)
        subprocess.run([TOOLS / "repack", tome, name, out], check=True)
        if name.endswith(".SC2Assets"):
            subprocess.run([TOOLS / "patch-mpq-wav-alias", out], check=True)
        return name

    with ThreadPoolExecutor(max_workers=6) as pool:
        jobs = [pool.submit(rebuild, name) for name in sorted(NAMES, key=lambda n: not n.endswith(".SC2Assets"))]
        for i, job in enumerate(as_completed(jobs), 1):
            print(f"Repacked {i}/{len(NAMES)} · {job.result()}", flush=True)
    if game_hash(game) != GAME_SHA:
        raise ValueError("Rebuilt game data differs from the verified enUS build")


def release_paths(release):
    local = release / "Local"
    game = local / "sc2"
    return dict(game_dir=str(game), pkg_name=PKG, pkg_path=str(local / "pkg" / PKG),
                spirv_pak=str(game / "sc2-spirv.pak"), gcn_pak=str(game / "sc2-gcn.pak"))


def fingerprint(index):
    hashes = (index.get("sc2/" + name, {}).get("sha", "") for name in NAMES)
    return hashlib.sha256("".join(hashes).encode()).hexdigest()


def verify_release(release):
    index = json.loads((release / "media.json").read_text())
    if fingerprint(index) != GAME_SHA:
        raise ValueError("The cached build uses different game files")
    local = release / "Local"
    names = {p.relative_to(local).as_posix() for p in local.rglob("*") if p.is_file()}
    if names != set(index) or not {"pkg/" + PKG, "sc2/sc2-spirv.pak", "sc2/sc2-gcn.pak"} <= names:
        raise ValueError("Incomplete or modified Local folder")
    for i, (name, entry) in enumerate(index.items(), 1):
        print(f"Verifying {i}/{len(index)} · {name}", flush=True)
        if digest(local / name) != entry["sha"]:
            raise ValueError(f"Cached file differs: {name}")


def selected_release():
    local = ROOT / "build-ps4/eutherport-local/release"
    if not (BASE / "release").exists() and (local / "media.json").exists():
        index = json.loads((local / "media.json").read_text())
        if fingerprint(index) == GAME_SHA:
            return local
    return BASE / "release"


def build(tome):
    BASE.mkdir(parents=True, mode=0o700, exist_ok=True)
    release = selected_release()
    if not release.exists():
        game = BASE / "game"
        if not game.exists():
            with tempfile.TemporaryDirectory(dir=BASE) as tmp:
                extract(tome, Path(tmp))
                Path(tmp).rename(game)
        elif game_hash(game) != GAME_SHA:
            raise ValueError(f"Move the incomplete cache aside: {game}")
        cmd = [sys.executable, "-u", ROOT / "eutherport/from_game.py", game, "--dvd-build"]
        if os.environ.get("SC2_MELEE_DIR"):
            cmd.extend(["--maps", os.environ["SC2_MELEE_DIR"]])
        subprocess.run(cmd, check=True)
    verify_release(release)


if __name__ == "__main__":
    os.umask(0o077)
    source = Path(sys.argv[1])
    print("Validating saved DVD archive…", flush=True)
    if digest(source) != TOME_SHA:
        sys.exit("Invalid DVD archive")
    build(source)
