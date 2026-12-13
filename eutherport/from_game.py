"""Build a paired PS4 installer and private media from an installed enUS WoL 1.0 game."""
import argparse
import json
import os
from pathlib import Path
import runpy
import shutil
import subprocess
import sys
import tempfile

import build_installer
from prepare import ROOT, digest

HERE = ROOT / "eutherport"
EXE = "Versions/Base15405/SC2.exe"
CACHE = "Versions/Shaders14513/baselineCache.bin"
INPUTS = {
    EXE: "fa6e828d3427ddb40e1810bd8108ac4daf8dd1c1a2cd1defd8932f38110dd993",
    CACHE: "5febc767249f22b3b4da668e26c954544f4d2ad21a6ca99cbfa7ada11b9c08ab",
}
MAPS = ("Simple64", "Simple96", "Simple128", "Flat64")
PACKAGE = "StarCraft2-PS4-Local.pkg"
SHADERS = {
    "sc2-spirv-ps4.pak": "65b1b5beb1b604e3f8a8aadbe748eef5f2b633730dc2c0db0d32bba4c618d31c",
    "sc2-spirv-ps4-full.pak": "185b11c932e7989748e6c8426e53bff83ea8b4fbaf1cbb2c7892f54504d72449",
    "sc2-gcn-ps4-full.pak": "c521331f5bc4c91ed9c0de708fe2487bb5e2645aed112b9f59994d690f2a8295",
}


def find(root, relative):
    current = root
    for part in relative.split("/"):
        matches = [p for p in current.iterdir() if p.name.casefold() == part.casefold()]
        if len(matches) != 1 or matches[0].is_symlink():
            raise ValueError(f"Missing, ambiguous or linked input: {relative}")
        current = matches[0]
    if not current.is_file() or not current.stat().st_size:
        raise ValueError(f"Empty or invalid input: {relative}")
    return current


def require(path, expected):
    if digest(path) != expected:
        raise ValueError(f"Unexpected SHA-256 for {path.name}. Check the game version and toolchain.")


def inputs(game, maps):
    names = (HERE / "retail-files.txt").read_text().splitlines()
    files = {name: find(game, name) for name in names}
    for name, sha in INPUTS.items():
        require(files[name], sha)
    if maps is not None:
        for name in MAPS:
            files[f"Maps/Melee/{name}.SC2Map"] = find(maps, name + ".SC2Map")
    return files


def run(work, *args):
    print("+", *args, flush=True)
    subprocess.run(args, cwd=work, check=True)


def build_worker(work):
    lib = work / "worker.so"
    run(work, "c++", "-std=c++17", "-O2", "-shared", "-fPIC",
        ROOT / "tools/d3d9-shaders/glslang_worker.cpp", "-o", lib,
        "-lglslang", "-lglslang-default-resource-limits", "-lSPIRV")
    return lib


def graphics(work, cache, stack, jobs):
    shader = ROOT / "tools/d3d9-shaders"
    out = work / "extracted"
    out.mkdir(exist_ok=True)
    if not all((out / name).is_file() and digest(out / name) == sha for name, sha in SHADERS.items()):
        lib = build_worker(work)
        with tempfile.TemporaryDirectory(dir=work) as tmp:
            run(work, sys.executable, "-u", shader / "extraire-shaders.py", cache, tmp)
            raw = out / "sc2-spirv-full.pak"
            boot = out / "sc2-spirv.pak"
            full = out / "sc2-spirv-ps4-full.pak"
            run(work, sys.executable, "-u", shader / "build_spv_pack.py", Path(tmp) / "cache",
                raw, "-j", jobs, "--compiler-library", lib, "--skip-val",
                "--boot-list", HERE / "boot-shaders.txt", "--boot-output", boot)
        for src, dst in ((boot, out / "sc2-spirv-ps4.pak"), (raw, full)):
            run(work, sys.executable, ROOT / "tools/patch-spirv-ps4.py", src, dst)
            require(dst, SHADERS[dst.name])
        run(work, sys.executable, ROOT / "tools/build-ps4-gcn-pack.py", stack, full,
            out / "sc2-gcn-ps4-full.pak", "--raw-pak", raw, "-j", jobs)
        require(out / "sc2-gcn-ps4-full.pak", SHADERS["sc2-gcn-ps4-full.pak"])
    print("Verified boot, SPIR-V and GCN packs", flush=True)


def compile_game(work, exe, stack, jobs):
    for directory in ("runtime", "hal", "tools", "cmake"):
        shutil.copytree(ROOT / directory, work / directory, dirs_exist_ok=True,
                        ignore=shutil.ignore_patterns("__pycache__", "*.pyc"))
    shutil.copy2(ROOT / "CMakeLists.txt", work)
    run(work, sys.executable, "-u", "tools/lift_x86.py", "--pure", exe)
    run(work, "cmake", "-S", ".", "-B", "build-ps4", "-G", "Ninja",
        f"-DCMAKE_TOOLCHAIN_FILE={work}/cmake/openorbis.cmake", f"-DPS4_STACK={stack}",
        "-DSC2_AUDIO_THREAD=ON", "-DSC2_LIFTED_O2=ON", "-DSC2_OFFLINE_STAGES=ON",
        "-DSC2_PS4_NONVOLATILE_MEM=ON", "-DSC2_VECTORIZE_CHUNK11=ON")
    os.environ.update(SC2_JOBS=jobs, PS4_STACK=str(stack))
    (work / "build-ps4/runtime/eboot.bin").unlink(missing_ok=True)
    run(work, "bash", "tools/build-ps4.sh")
    return work / "build-ps4/runtime/eboot.bin"


def media(folder, files, work, eboot):
    data = folder / "Local/sc2"
    data.mkdir(parents=True)
    for name, sha in SHADERS.items():
        require(work / "extracted" / name, sha)
    pack = runpy.run_path(str(ROOT / "tools/package-ps4.py"))["package"]
    meta = argparse.Namespace(title="StarCraft II", title_id="SCTW00001",
                              content_id="IV0000-SCTW00001_00-STARCRAFT2RECOMP")
    pack(eboot, {"sce_sys/icon0.png": HERE / "assets/art.png"}, meta, PACKAGE,
         dist=folder / "Local/pkg")
    sources = dict(files)
    for kind in ("spirv", "gcn"):
        sources[f"sc2-{kind}.pak"] = work / f"extracted/sc2-{kind}-ps4-full.pak"
    for i, (name, src) in enumerate(sources.items(), 1):
        print(f"[{i}/{len(sources)}] {name}", flush=True)
        dst = data / name
        dst.parent.mkdir(parents=True, exist_ok=True)
        subprocess.run(["cp", "--reflink=auto", src, dst], check=True)
    for name, sha in INPUTS.items():
        require(data / name, sha)
    convert = runpy.run_path(str(ROOT / "tools/convert_melee_wol.py"))["convert_map"]
    for path in sorted((data / "Maps/Melee").glob("*.SC2Map")):
        dest = path.with_name(path.stem + "_WoL.SC2Map")
        convert(str(path), str(dest))
        for required in ("MapInfo", "Objects", "MapScript.galaxy"):
            find(dest, required)
    inventory = {}
    for path in sorted((folder / "Local").rglob("*")):
        if path.is_dir():
            continue
        name = path.relative_to(folder / "Local").as_posix()
        if path.is_symlink() or not path.stat().st_size or any(c in name for c in "\r\n\\") or ".." in name:
            raise ValueError(f"Invalid media entry: {name}")
        if path.stat().st_size >= 100_000_000:
            print(f"SHA-256 {name} ({path.stat().st_size // 1_000_000} MB)", flush=True)
        inventory[name] = dict(size=path.stat().st_size, sha=digest(path))
    (folder / "media.json").write_text(json.dumps(inventory, indent=2))
    (folder / "allowed.tsv").write_text("".join(
        f"{v['size']} {v['sha']} {name}\n" for name, v in inventory.items()))
    print(f"Inventory: {len(inventory)} files, {sum(v['size'] for v in inventory.values())} bytes", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("game", type=Path)
    parser.add_argument("--dvd-build", action="store_true", help=argparse.SUPPRESS)
    parser.add_argument("--maps", type=Path, help="Folder containing the original Simple and Flat maps")
    parser.add_argument("--stack", type=Path, default=os.environ.get("PS4_STACK"))
    parser.add_argument("--provisioner", type=Path, default=os.environ.get("EUTHERPORT_ROOT"))
    parser.add_argument("-j", type=int, default=os.environ.get("SC2_JOBS", min(6, os.cpu_count() or 1)))
    parser.add_argument("--check", action="store_true", help="Only check the player files and dependencies")
    args = parser.parse_args()
    if args.j < 1:
        parser.error("Use a positive job count")
    game = args.game.resolve(strict=True)
    files = inputs(game, args.maps)
    if args.maps is None:
        print("Campaign and co-op only. For skirmish add --maps /path/to/Maps/Melee.")
    print(f"Verified Base15405 and Shaders14513. Found {len(files)} player files.", flush=True)
    if not args.stack or not args.provisioner:
        parser.error("Set PS4_STACK and EUTHERPORT_ROOT or pass --stack and --provisioner")
    stack = args.stack.resolve(strict=True)
    ep = args.provisioner.resolve(strict=True)
    sdk = Path(os.environ.setdefault("OO_PS4_TOOLCHAIN", "/opt/openorbis/OpenOrbis/PS4Toolchain"))
    for item in (sdk / "bin/linux/create-fself", sdk / "bin/linux/PkgTool.Core",
                 ep / "cmake/OrbisToolchain.cmake", stack / "opengnm-psbc/libpsbc.a",
                 stack / "opengnm-psbc/libpsbc.orbis.a", stack / "opengnm/libopengnm.a",
                 stack / "vulkan-ps4/libvulkan_ps4.a"):
        if not item.is_file():
            raise ValueError(f"Missing dependency: {item}")
    for tool in ("clang", "clang++", "ld.lld", "llvm-strip", "ninja", "cmake", "patch",
                 "glslangValidator", "c++", "cp"):
        if not shutil.which(tool):
            raise ValueError(f"Missing tool: {tool}")
    if args.check:
        with tempfile.TemporaryDirectory() as tmp:
            build_worker(Path(tmp))
        print("Input and dependency checks passed.")
        return
    os.umask(0o077)
    base = ROOT / "build-ps4" / ("eutherport-iso" if args.dvd_build else "eutherport-local")
    base.mkdir(parents=True, exist_ok=True)
    target = base / "release"
    if target.exists():
        raise ValueError(f"Move {target} before creating another installer")
    work = base / "work"
    work.mkdir(exist_ok=True)
    print("[1/4] Building graphics", flush=True)
    graphics(work, files[CACHE], stack, str(args.j))
    print("[2/4] Recompiling the game", flush=True)
    eboot = compile_game(work, files[EXE], stack, str(args.j))
    pair(base, files, work, eboot, ep)


def pair(base, files, work, eboot, ep):
    target = base / "release"
    with tempfile.TemporaryDirectory(dir=base) as tmp:
        folder = Path(tmp)
        print("[3/4] Packaging the game and indexing media", flush=True)
        media(folder, files, work, eboot)
        print("[4/4] Building the paired installer", flush=True)
        build_installer.build(ep, folder, local=True)
        folder.rename(target)
    print("Install", target / "EutherPort-SC2-Installer-Local.pkg")
    print("Select in Firefox", target / "Local")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(str(error))
