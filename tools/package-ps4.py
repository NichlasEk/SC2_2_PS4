#!/usr/bin/env python3
"""Build a PS4 fPKG for StarCraft II (static recomp), following SC_2_PS4 OpenOrbis layout."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import xml.etree.ElementTree as ET


def find_pkgtool(sdk: Path) -> Path:
    candidates = [sdk / "bin/linux/PkgTool.Core"]
    if tool := shutil.which("PkgTool.Core"):
        candidates.append(Path(tool))
    for c in candidates:
        if c.is_file() and os.access(c, os.X_OK):
            return c
    raise SystemExit("Missing PkgTool.Core")


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--title", default="StarCraft II")
    ap.add_argument("--title-id", default="SCTW00001")
    ap.add_argument("--content-id", default="IV0000-SCTW00001_00-STARCRAFT2RECOMP")
    args = ap.parse_args()

    recomp_dir = Path(__file__).resolve().parents[1]
    eboot = recomp_dir / "build-ps4/runtime/eboot.bin"
    if not eboot.is_file():
        raise SystemExit(f"Missing {eboot} — run tools/build-ps4.sh first")
    files = {}
    for name in ("icon0.png", "pic1.png"):
        image = recomp_dir / "assets" / name
        if image.is_file():
            files["sce_sys/" + name] = image
    package(eboot, files, args, "StarCraft2-PS4-NoData.pkg")


def package(eboot: Path, extra_files: dict, args, output: str, *, dist=None) -> None:
    recomp_dir = Path(__file__).resolve().parents[1]
    sdk = Path(os.environ.get("OO_PS4_TOOLCHAIN", "/opt/openorbis/OpenOrbis/PS4Toolchain"))
    tool = find_pkgtool(sdk)
    dist = dist or recomp_dir / "build-ps4/dist"
    dist.mkdir(parents=True, exist_ok=True)
    stage = Path(tempfile.mkdtemp(prefix="sc2-pkg-", dir=recomp_dir / "build-ps4"))

    files: list[str] = []
    env = os.environ.copy()
    if libs := env.get("EUTHERPORT_PKG_LIB"):
        env["LD_LIBRARY_PATH"] = libs
        env["DOTNET_SYSTEM_GLOBALIZATION_INVARIANT"] = "1"
    extract_dir = recomp_dir / "build-ps4/.dotnet-extract"
    extract_dir.mkdir(parents=True, exist_ok=True)
    env["DOTNET_BUNDLE_EXTRACT_BASE_DIR"] = str(extract_dir)

    def run(*cmd):
        subprocess.run([str(x) for x in cmd], cwd=stage, env=env, check=True)

    def copy(src: Path, rel: str):
        dst = stage / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(src, dst)
        files.append(rel)

    copy(eboot, "eboot.bin")

    # Standard OpenOrbis runtime PRX modules (identical to SC_2_PS4)
    hello = sdk / "samples/hello_world"
    for rel in ("sce_sys/about/right.sprx", "sce_module/libc.prx", "sce_module/libSceFios2.prx"):
        src = hello / rel
        if src.is_file():
            copy(src, rel)

    for rel, src in extra_files.items():
        copy(src, rel)

    # Generate param.sfo
    sfo = stage / "sce_sys/param.sfo"
    sfo.parent.mkdir(parents=True, exist_ok=True)
    run(tool, "sfo_new", sfo)
    for key, kind, size, val in [
        ("APP_TYPE", "Integer", "4", "1"),
        ("APP_VER", "Utf8", "8", "01.00"),
        ("ATTRIBUTE", "Integer", "4", "0"),
        ("CATEGORY", "Utf8", "4", "gd"),
        ("CONTENT_ID", "Utf8", "48", args.content_id),
        ("DOWNLOAD_DATA_SIZE", "Integer", "4", "0"),
        ("SYSTEM_VER", "Integer", "4", "0"),
        ("TITLE", "Utf8", "128", args.title),
        ("TITLE_ID", "Utf8", "12", args.title_id),
        ("VERSION", "Utf8", "8", "01.00"),
    ]:
        run(tool, "sfo_setentry", sfo, key, "--type", kind, "--maxsize", size, "--value", val)
    files.append("sce_sys/param.sfo")

    # Build GP4 project XML directly (identical to SC_2_PS4)
    project = ET.Element("psproject", fmt="gp4", version="1000")
    volume = ET.SubElement(project, "volume")
    ET.SubElement(volume, "volume_type").text = "pkg_ps4_app"
    ET.SubElement(volume, "volume_id").text = "PS4VOLUME"
    ET.SubElement(volume, "volume_ts").text = "2026-12-02 00:00:00"
    ET.SubElement(
        volume,
        "package",
        content_id=args.content_id,
        passcode="0" * 32,
        storage_type="digital50",
        app_type="full",
    )
    nodes = ET.SubElement(project, "files", img_no="0")
    dirs = ET.SubElement(project, "rootdir")
    for rel in files:
        ET.SubElement(nodes, "file", targ_path=rel, orig_path=str(stage / rel))
        parent = dirs
        for part in Path(rel).parts[:-1]:
            child = next((x for x in parent if x.get("targ_name") == part), None)
            if child is None:
                child = ET.SubElement(parent, "dir", targ_name=part)
            parent = child
    tree = ET.ElementTree(project)
    ET.indent(tree)
    tree.write(stage / "project.gp4", encoding="utf-8", xml_declaration=True)

    run(tool, "pkg_build", "project.gp4", stage)

    pkg_out = dist / output
    shutil.copyfile(stage / f"{args.content_id}.pkg", pkg_out)
    run(tool, "pkg_validate", pkg_out)

    with pkg_out.open("rb") as f:
        digest = hashlib.file_digest(f, "sha256").hexdigest()
    shutil.rmtree(stage, ignore_errors=True)
    print(f"Built & validated: {pkg_out} ({pkg_out.stat().st_size / (1024*1024):.1f} MB)")
    print(f"SHA-256: {digest}")


if __name__ == "__main__":
    main()
