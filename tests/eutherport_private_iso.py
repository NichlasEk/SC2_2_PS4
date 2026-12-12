"""Run the private or public ISO page in Firefox against the host receiver."""
import argparse
import hashlib
import json
from pathlib import Path
import socket
import subprocess
import tempfile
from urllib.error import HTTPError
from urllib.parse import quote
from urllib.request import Request, urlopen

from playwright.sync_api import sync_playwright

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("iso", type=Path)
parser.add_argument("--resume", action="store_true", help="Preload large archives via the block protocol")
parser.add_argument("--public", action="store_true", help="Exercise the public data-only installer")
parser.add_argument("--kit", type=Path, help="Local kit containing Local/sc2")
args = parser.parse_args()
root = Path(__file__).resolve().parents[1] / "build-ps4" / ("eutherport-public" if args.public else "eutherport-private-iso")
kit = args.kit.resolve(strict=True) if args.kit else root.parent / "eutherport-local/release"
index = json.loads((root / "media.json").read_text())
block = 4194304


def post(path, body=b"", expected=200):
    try:
        with urlopen(Request(url + path, data=body), timeout=180) as response:
            assert response.status == expected
    except HTTPError as error:
        assert error.code == expected, (error, path)


with tempfile.TemporaryDirectory(dir=root) as tmp, sync_playwright() as pw:
    dest = Path(tmp) / "data"
    dest.mkdir()
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        port = sock.getsockname()[1]
    url = f"http://127.0.0.1:{port}"
    receiver = subprocess.Popen([root / "host/sc2_installer", root, dest, str(port)], stdout=subprocess.PIPE)
    try:
        assert b"EutherPort" in receiver.stdout.readline()
        browser = pw.firefox.launch(headless=True)
        page = browser.new_page()
        page.on("pageerror", lambda e: print(e, flush=True))
        page.goto(url)
        page.wait_for_function("!!inventory")
        assert page.locator("#pickDisc").is_visible() and not page.locator("#dropzone").is_visible()
        page.locator("#langEn").click()
        if args.public:
            assert len(index) == 41 and all(k.startswith("sc2/") for k in index)
            post("/copy?path=sc2/sc2-gcn.pak", expected=404)
            post("/upload/file?path=pkg/StarCraft2-PS4-Local.pkg", expected=400)
            assert page.locator("#pickPacks").is_visible()
            page.locator("#packs").set_input_files(str(root / "media.json"))
            assert not page.evaluate("validGraphics()")
            packs = [str(kit / "Local" / k)
                     for k, item in index.items() if item["source"] == "graphics"]
            page.locator("#packs").set_input_files(packs)
            assert page.evaluate("validGraphics()")
        chooser = page.locator("#discFile")
        chooser.set_input_files(str(root / "media.json"))
        page.wait_for_function("!busy")
        assert "Wrong image" in page.locator("#discStatus").inner_text()
        assert not list(dest.iterdir())
        post("/finish", expected=409)
        post("/copy?path=sc2/Versions/Base15405/SC2.exe", expected=404 if args.public else 400)
        post("/block?path=sc2/sc2-gcn.pak&at=0", b"bad", 400)
        skipped = 0
        if args.resume:
            for name, info in index.items():
                if info["source"] != "disc" or info["size"] < 32000000:
                    continue
                print("Preloading", name, flush=True)
                path = "/block?path=" + quote(name, safe="") + "&at="
                with (kit / "Local" / name).open("rb") as f:
                    header = f.read(block)
                    post(path + str(2 * block), b"bad", 400)
                    for at in range(block, info["size"], block):
                        post(path + str(at), f.read(block))
                    assert not (dest / name).exists()
                    post(path + "0", header)
                    assert (dest / name).is_file()
                skipped += 1
        chooser.set_input_files(str(args.iso.resolve()))
        page.wait_for_function("busy")
        for _ in range(720):
            print(page.locator("#stFiles").inner_text(), page.locator("#pctText").inner_text(),
                  page.locator("#curFile").inner_text(), flush=True)
            if not page.evaluate("busy"):
                break
            page.wait_for_timeout(5000)
        print(page.locator("#discStatus").inner_text(), flush=True)
        assert page.evaluate("complete") and receiver.wait(timeout=5) == 0
        assert page.locator("#stSkip").inner_text() == str(skipped)
        assert {p.relative_to(dest).as_posix() for p in dest.rglob("*") if p.is_file()} == set(index)
        for name, info in index.items():
            with (dest / name).open("rb") as f:
                assert hashlib.file_digest(f, "sha256").hexdigest() == info["sha"], name
        print("Verified", len(index), "files with", skipped, "reused")
        browser.close()
    finally:
        if receiver.poll() is None:
            receiver.terminate()
            receiver.wait()
