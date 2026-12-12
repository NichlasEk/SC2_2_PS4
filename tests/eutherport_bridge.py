"""Start and stop the actual bridge through the local installer with a test certificate."""
import http.server
import json
import os
from pathlib import Path
import runpy
import socket
import ssl
import subprocess
import tempfile
import threading
import urllib.error
import urllib.request

installer = runpy.run_path(str(Path(__file__).resolve().parents[1] / "tools/eutherport-installer/server.py"))


# Leave any running game bridge on the default ports alone.
def reserve_test_port(kind):
    with socket.socket(type=kind) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


bridge = installer["BRIDGE"]
bridge.lan_port = reserve_test_port(socket.SOCK_STREAM)
bridge.discovery_port = reserve_test_port(socket.SOCK_DGRAM)


def request(action="", remote="", expected=200):
    url = origin + "/api/bridge" + action
    headers = {"Content-Type": "application/json", "Origin": origin}
    body = json.dumps({"remote": remote}).encode() if action else None
    try:
        response = urllib.request.urlopen(urllib.request.Request(url, body, headers), timeout=20)
    except urllib.error.HTTPError as error:
        response = error
    with response:
        result = json.load(response)
        assert response.status == expected, result
        return result


def echo(listener, context):
    for _ in range(2):  # TLS startup probe followed by one forwarded connection
        conn, _ = listener.accept()
        with context.wrap_socket(conn, server_side=True) as secure:
            data = secure.recv(128)
            if data:
                secure.sendall(data)


with tempfile.TemporaryDirectory() as tmp, socket.socket() as tls, http.server.ThreadingHTTPServer(
        ("127.0.0.1", 0), installer["EutherPortHandler"]) as web:
    cert, key = Path(tmp) / "cert.pem", Path(tmp) / "key.pem"
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
                    "-subj", "/CN=localhost", "-addext", "subjectAltName=IP:127.0.0.1",
                    "-keyout", key, "-out", cert], check=True, stderr=subprocess.DEVNULL)
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(cert, key)
    tls.bind(("127.0.0.1", 0))
    tls.listen()
    tls.settimeout(15)
    os.environ["ES_CA"] = str(cert)
    origin = f"http://127.0.0.1:{web.server_port}"
    remote = f"127.0.0.1:{tls.getsockname()[1]}"
    threading.Thread(target=echo, args=(tls, context), daemon=True).start()
    threading.Thread(target=web.serve_forever, daemon=True).start()
    try:
        assert not request()["running"]
        for invalid in ("", "server:0", "server:65536", "https://server/", "host:port"):
            assert request("/start", invalid, 400)["error"]
        assert request("/start", remote)["running"]
        assert request("/start", remote, 400)["error"]
        assert request()["remote"] == remote
        with socket.create_connection(("127.0.0.1", bridge.lan_port), timeout=5) as client:
            client.sendall(b"hello")
            assert client.makefile("rb").read(5) == b"hello"
        assert not request("/stop")["running"]
        assert not request()["running"]
    finally:
        web.shutdown()
        installer["BRIDGE"].stop()
print("EutherPort bridge validation, TLS forwarding, status and shutdown OK")
