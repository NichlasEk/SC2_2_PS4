"""Private end-to-end Firefox test of the PS4 receiver on loopback. Needs a US ISO."""
import json
from pathlib import Path
import socket
import subprocess
import sys
import tempfile

from playwright.sync_api import sync_playwright

root = Path(__file__).resolve().parents[1] / "build-ps4/eutherport-trial"
index = json.loads((root / "media.json").read_text())
with tempfile.TemporaryDirectory(dir=root) as tmp, sync_playwright() as pw:
    dest = Path(tmp) / "data"
    dest.mkdir()
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        port = sock.getsockname()[1]
    receiver = subprocess.Popen([root / "host/sc2_installer", root, dest, str(port)], stdout=subprocess.PIPE)
    try:
        assert b"EutherPort" in receiver.stdout.readline()
        browser = pw.firefox.launch(headless=True)
        page = browser.new_page()
        page.on("pageerror", lambda e: print(e, flush=True))
        page.goto(f"http://127.0.0.1:{port}/")
        page.wait_for_function("!!inventory")
        assert page.locator("#pickDisc").is_visible()
        chooser = page.locator("#discFile")
        chooser.set_input_files(str(root / "media.json"))
        page.wait_for_function("!busy")
        assert "disc-size" in page.locator("#discStatus").inner_text()
        assert not list(dest.iterdir())
        chooser.set_input_files(str(Path(sys.argv[1]).resolve()))
        page.wait_for_function("!busy", timeout=180000)
        message = page.locator("#discStatus").inner_text()
        print(message, flush=True)
        assert "2/2" in message
        assert len(list(dest.rglob("*.*"))) >= 2
        page.locator("#folderInput").set_input_files(str(root / "Local"))
        page.locator("#btnDeploy").click()
        for _ in range(120):
            print(page.locator("#stFiles").inner_text(), page.locator("#pctText").inner_text(), flush=True)
            if page.evaluate("complete"):
                break
            if not page.evaluate("busy"):
                raise RuntimeError(page.locator("#logbox").inner_text())
            page.wait_for_timeout(5000)
        assert page.evaluate("complete") and receiver.wait(timeout=5) == 0
        assert page.locator("#stSkip").inner_text() == "2"
        assert {p.relative_to(dest).as_posix() for p in dest.rglob("*") if p.is_file()} == set(index)
        print("Verified", len(index), "files with two DVD inputs reused")
        browser.close()
    finally:
        if receiver.poll() is None:
            receiver.terminate()
            receiver.wait()
