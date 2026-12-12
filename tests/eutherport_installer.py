"""Exercise the native installer on loopback with synthetic files only."""
from hashlib import sha256
from pathlib import Path
import http.client
import json
import socket
import sys
import subprocess
import tempfile
from urllib.parse import quote

ROOT = Path(__file__).resolve().parents[1]
APP = ROOT / "build-ps4/eutherport/host/sc2_installer"
PKG = "pkg/StarCraft2-PS4-Online-Alpha5l.pkg"
if "--local" in sys.argv:
    APP = ROOT / "build-ps4/eutherport-local/release/host/sc2_installer"
    PKG = "pkg/StarCraft2-PS4-Local.pkg"
FILES = {"sc2/Versions/Base15405/SC2.exe": b"executable",
         "sc2/sc2-spirv.pak": b"s" * 800000, "sc2/sc2-gcn.pak": b"gcn",
         "sc2/Maps/Test file": b"test", PKG: b"package"}


def request(path, data=None, expected=200):
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=10)
    try:
        conn.request("GET" if data is None else "POST", path, data)
        response = conn.getresponse()
        body = response.read()
        assert response.status == expected, (path, response.status, body[:100])
        return json.loads(body) if expected == 200 else None
    finally:
        conn.close()


with tempfile.TemporaryDirectory() as work:
    root = Path(work)
    dest = root / "data"
    (root / "allowed.tsv").write_text("".join(
        f"{len(data)} {sha256(data).hexdigest()} {name}\n" for name, data in FILES.items()))
    saved = dest / "sc2/Users/save"
    saved.parent.mkdir(parents=True)
    saved.write_bytes(b"keep")
    previous = dest / PKG
    previous.parent.mkdir()
    previous.write_bytes(b"olddata")
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        port = sock.getsockname()[1]
    receiver = subprocess.Popen([APP, root, dest, str(port)], stdout=subprocess.PIPE)
    try:
        assert b"EutherPort" in receiver.stdout.readline()
        request("/finish", b"", 409)
        request("/upload/file?path=sc2/Users/save", b"lost", 400)
        request("/upload/file?path=" + PKG, b"wrong!!", 400)
        assert previous.read_bytes() == b"olddata"
        assert not list(dest.rglob("*.part"))
        for name, data in FILES.items():
            path = "?path=" + quote(name, safe="")
            assert not request("/has" + path)["has"]
            assert request("/upload/file" + path, data)["ok"]
            assert request("/has" + path)["has"]
            assert (dest / name).read_bytes() == data
        assert request("/finish", b"")["done"]
        assert receiver.wait(timeout=5) == 0
        assert saved.read_bytes() == b"keep"
        assert (dest / "sc2/Temp").is_dir()
        print("Native installer verified hashes, repair, resume, completion and save preservation")
    finally:
        if receiver.poll() is None:
            receiver.terminate()
            receiver.wait()
