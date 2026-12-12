"""Build the standalone EPRT00007 receiver without bundling the game."""
from argparse import ArgumentParser, Namespace
from pathlib import Path
import json
import os
import runpy
import subprocess
from prepare import OUT, ROOT, PACKAGE, PIN, prepare

DEFAULT = str(ROOT.parent / "OrbisRecompProvisioner")


def main():
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("--provisioner", type=Path, default=os.environ.get("EUTHERPORT_ROOT", DEFAULT))
    ep = parser.parse_args().provisioner.resolve(strict=True)
    os.environ.setdefault("OO_PS4_TOOLCHAIN", "/opt/openorbis/OpenOrbis/PS4Toolchain")
    if not (OUT / "Alpha5l").exists():
        prepare()
    inventory = json.loads((OUT / "media.json").read_text())
    expected = "".join(f"{e['size']} {e['sha']} {name}\n" for name, e in inventory.items())
    if inventory["pkg/" + PACKAGE]["sha"] != PIN or expected != (OUT / "allowed.tsv").read_text():
        raise SystemExit("Incorrect 5l inventory")
    build(ep, OUT)


def build(ep, out, local=False, trial=False, private_iso=False, public_iso=False):
    if public_iso:
        if trial or private_iso:
            raise ValueError("Conflicting installer variants")
        local = True
    if private_iso:
        local = trial = True
    for sub in ("host", "ps4"):
        opts = [f"-DCMAKE_TOOLCHAIN_FILE={ep}/cmake/OrbisToolchain.cmake"] if sub == "ps4" else []
        subprocess.run(["cmake", "-S", ROOT / "eutherport/installer", "-B", out / sub, "-G", "Ninja",
                        f"-DEUTHERPORT_ROOT={ep}", f"-DSC2_LOCAL={int(local)}", f"-DSC2_TRIAL={int(trial)}",
                        f"-DSC2_PRIVATE_ISO={int(private_iso)}", f"-DSC2_PUBLIC_ISO={int(public_iso)}", "-DCMAKE_BUILD_TYPE=Release", *opts], check=True)
        subprocess.run(["cmake", "--build", out / sub, "--target", "sc2_installer", "-j4"], check=True)

    assets = ROOT / "eutherport/assets"
    site = ROOT / "eutherport/installer/site.html"
    if local:
        page = site.read_text().replace(PACKAGE, "StarCraft2-PS4-Local.pkg")
        for label in ("Alpha5l", "Alpha 5l", "ALPHA 5l"):
            page = page.replace(label, "Local")
        if trial:
            page = page.replace('id="discTrial" hidden', 'id="discTrial"')
            page = page.replace("StarCraft2-PS4-Local.pkg", "StarCraft2-PS4-Local-MenuFix.pkg")
        if public_iso:
            page = page.replace('id="discTrial" hidden', 'id="discTrial"')
            page = page.replace('<button class="btn btn-primary" id="pickDisc"',
                '<input type="file" id="packs" accept=".pak" multiple hidden>'
                '<button class="btn" id="pickPacks" data-i18n="pickPacks"></button> '
                '<button class="btn btn-primary" id="pickDisc"')
            page = page.replace("PS4 • Local", "PS4 • EutherPort Alpha 1")
        if private_iso or public_iso:
            start = page.index("// BEGIN FOLDER INSTALL")
            end = page.index("// END FOLDER INSTALL")
            page = page[:start] + site.with_name("iso.js").read_text() + page[end:]
        site = out / "site.html"
        site.write_text(page)
    files = {"sce_sys/icon0.png": assets / "art.png",
             "assets/art.png": assets / "art.png", "assets/bg.jpg": assets / "bg.jpg",
             "sc2-hyperion.mod": assets / "sc2-hyperion.mod",
             "site.html": site,
             "allowed.tsv": out / "allowed.tsv", "media.json": out / "media.json"}
    if trial:
        for asset in ("read-disc.js", "disc.js", "disc.wasm"):
            files["build/" + asset] = out / "build" / asset
    metadata = Namespace(title="EutherPort - StarCraft II Installer", title_id="EPRT00007",
                         content_id="IV0000-EPRT00007_00-EUTHERPORTSC2001")
    pack = runpy.run_path(str(ROOT / "tools/package-ps4.py"))["package"]
    name = "EutherPort-SC2-Installer-" + ("Local" if local else "Alpha5l") + ".pkg"
    if trial:
        name = "EutherPort-SC2-Installer-ISO-Test.pkg"
        metadata.title = "EutherPort - SC2 ISO Test"
    if private_iso:
        name = "EutherPort-SC2-Private-ISO.pkg"
        metadata.title = "EutherPort - SC2 Private ISO"
        for rel in ("build/install-disc.js", "private/game.dat", "private/spirv.dat", "private/gcn.dat"):
            files[rel] = out / rel
    if public_iso:
        name = "EutherPort-SC2-Data-Alpha1.pkg"
        metadata.title = "EutherPort - SC2 Data Alpha 1"
        for asset in ("install-disc.js", "disc.js", "disc.wasm"):
            files["build/" + asset] = out / "build" / asset
        files["StormLib-LICENSE.txt"] = ROOT / "build-ps4/disc-tools/StormLib/LICENSE"
    pack(out / "ps4/app/eboot.bin", files, metadata, name, dist=out if local else None)


if __name__ == "__main__":
    main()
