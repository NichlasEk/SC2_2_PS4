"""Install a freshly generated Local kit in Firefox against its paired host."""
import json
from pathlib import Path
import socket
import subprocess
import sys
import tempfile

from playwright.sync_api import sync_playwright

root = Path(sys.argv[1]).resolve(strict=True)
index = json.loads((root / "media.json").read_text())
assert len(index) >= 42 and "pkg/StarCraft2-PS4-Local.pkg" in index
with tempfile.TemporaryDirectory(dir=root.parent) as tmp, sync_playwright() as pw:
    dest = Path(tmp)
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        port = sock.getsockname()[1]
    receiver = subprocess.Popen([root / "host/sc2_installer", root, dest, str(port)], stdout=subprocess.PIPE)
    try:
        assert b"EutherPort" in receiver.stdout.readline()
        browser = pw.firefox.launch(headless=True)
        page = browser.new_page()
        page.goto(f"http://127.0.0.1:{port}/")
        page.wait_for_function("!!inventory")
        page.locator("#folderInput").set_input_files(str(root / "Local"))
        page.locator("#btnDeploy").click()
        for _ in range(120):
            print(page.locator("#stFiles").inner_text(), page.locator("#pctText").inner_text(), flush=True)
            if not page.evaluate("busy"):
                break
            page.wait_for_timeout(5000)
        assert page.evaluate("complete"), page.locator("#logbox").inner_text()
        assert receiver.wait(timeout=5) == 0
        assert page.locator("#stSkip").inner_text() == "0"
        assert {p.relative_to(dest).as_posix():p.stat().st_size for p in dest.rglob("*") if p.is_file()} == {
            k:v["size"] for k, v in index.items()}
        assert (dest / "sc2/Users").is_dir() and (dest / "sc2/Temp").is_dir()
        print("Verified", len(index), "files with paired host receiver, empty target")
        browser.close()
    finally:
        if receiver.poll() is None:
            receiver.terminate()
            receiver.wait()
