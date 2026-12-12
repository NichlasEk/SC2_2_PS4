"""Optional local Firefox smoke test. Pass a path to the original US DVD."""
from functools import partial
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import struct
import sys
import threading
from playwright.sync_api import sync_playwright

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / "eutherport"))
from from_game import INPUTS

assets = root / "build-ps4/disc-tools/browser"
handler = partial(SimpleHTTPRequestHandler, directory=assets)
with ThreadingHTTPServer(("127.0.0.1", 0), handler) as server, sync_playwright() as pw:
    threading.Thread(target=server.serve_forever, daemon=True).start()
    browser = pw.firefox.launch(headless=True)
    page = browser.new_page()
    page.goto(f"http://127.0.0.1:{server.server_port}/")
    page.set_content('<!doctype html><input type=file>')
    page.locator("input").set_input_files(str(Path(sys.argv[1]).resolve()))
    page.add_script_tag(url="/shader-index.js")
    result = page.evaluate("""() => new Promise((resolve, reject) => {
        const worker = new Worker("read-disc.js"), hashes = {};
        setTimeout(() => reject(Error("DVD timeout")), 180000);
        worker.onerror = event => reject(Error(event.message));
        worker.onmessage = async ({data}) => {
            if (data.type === "error") reject(Error(data.message));
            if (data.type === "input") {
                if (data.name.endsWith("baselineCache.bin")) {
                    const entries = shaderIndex(data.bytes);
                    window.keys = entries.map(e => e.key + Number(e.pixel)).join("");
                    window.ui = entries.filter(e => !e.code).length;
                }
                hashes[data.name] = crypto.subtle.digest("SHA-256", data.bytes).then(h =>
                    Array.from(new Uint8Array(h), b => b.toString(16).padStart(2, "0")).join(""));
            }
            if (data.type === "done") {
                for (const name in hashes) hashes[name] = await hashes[name];
                resolve(hashes);
            }
        };
        worker.postMessage(document.querySelector("input").files[0]);
    })""")
    assert page.evaluate("window.ui") == 3
    keys = page.evaluate("window.keys")
    assert len(keys) == 75798 * 17
    if len(sys.argv) > 2:
        with Path(sys.argv[2]).open("rb") as f:
            assert f.read(8) == b"SC2SPV01"
            version, count, offset = struct.unpack("<IIQ", f.read(16))
            assert version == 1 and count == 75798
            f.seek(offset)
            reference = "".join(f"{h:016x}{ps}" for h, ps in struct.iter_unpack("<QB87x", f.read(count * 96)))
            assert keys == reference, "Shader selection or ordering differs from the private build"
        print("Matched all shader keys and stages against the local pack")
    browser.close()
    server.shutdown()
    assert result == INPUTS, result
    print("Firefox worker verified both DVD inputs")
