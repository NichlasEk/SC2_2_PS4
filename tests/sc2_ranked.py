"""Private controller-only ranked test. The result is simulated."""
from contextlib import ExitStack
from pathlib import Path
import os
import select
import subprocess
import sys
import tempfile
import time
from sc2_rematch import Client, RELAY, ROOT, launch


def capture(client, name):
    dest = ROOT / "build-ps4/league"
    dest.mkdir(parents=True, exist_ok=True)
    subprocess.run(["import", "-display", client.x.get_display_name(), "-window", "root",
                    dest / (name + ".png")], check=True)


def run(work, stack):
    port = 31000 + os.getpid() % 10000
    relay = launch(stack, sys.executable, RELAY.parents[1] / "league/league.py",
                   "--relay", RELAY, "--relay-base", str(port), "--data", work,
                   "--port", "0", cwd=work, env=dict(os.environ, ES_LOOPBACK_ONLY="1"))
    online = "--online" in sys.argv
    if online:
        gateway = RELAY.parents[1] / "online/wss.py"
        cert, key = work / "cert.pem", work / "key.pem"
        subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
                        "-subj", "/CN=localhost", "-addext", "subjectAltName=IP:127.0.0.1",
                        "-keyout", key, "-out", cert], check=True, stderr=subprocess.DEVNULL)
        # Supply TLS directly to the real gateway in place of the production reverse proxy.
        server = """
import asyncio, functools, ssl, sys
from types import SimpleNamespace
sys.path.insert(0,sys.argv[1])
import wss
ctx=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
ctx.load_cert_chain(sys.argv[2],sys.argv[3])
wss.serve=functools.partial(wss.serve,ssl=ctx)
asyncio.run(wss.gateway(SimpleNamespace(base=int(sys.argv[4]),port=int(sys.argv[5]),invite_file=None)))
"""
        for args in (["-c", server, gateway.parent, cert, key, str(port), str(port+4)],
                     [gateway, "bridge", "--remote", "127.0.0.1", "--ca", cert, "--port", str(port+4)]):
            proc = launch(stack, sys.executable, *args,
                          cwd=work, stdout=subprocess.PIPE)
            assert select.select([proc.stdout], [], [], 10)[0] and proc.stdout.readline().startswith(b"READY")
    host, guest = players = [Client(stack, work, name, port, private=online) for name in ("Host", "Guest")]
    assert relay.poll() is None
    time.sleep(.6)
    for player in players:
        player.keys("Up", "Return")
        if player == guest:
            player.keys("Up")
        player.keys("Return")
        player.wait(r"\[league\] idle rating=1200")
    host.keys("Return")
    host.wait(r"\[league\] waiting")
    guest.keys("Return")
    for p in players:
        p.wait(r"Room #\d+ .*?\(2/2 players")
    guest.keys("Return")
    host.keys("Return")
    ticks = [c.wait(r"Synced tick=100 inputs=([0-9a-f]{8})") for c in players]
    assert ticks[0] == ticks[1]
    print("Paired automatically, tick 100", ticks[0], flush=True)
    if "--concede" in sys.argv:
        guest.keys("Control_L+Shift_L+F10")
        host.keys("Control_L+F8")
    else:
        for p in players:
            p.keys("Control_L+F8")
        for p in players:
            p.wait(r"\[league\] report rating=1200")
        time.sleep(.5)
        host.keys("Return")
        guest.keys("Right","Return")
    host.wait(r"\[league\] idle rating=1216")
    guest.wait(r"\[league\] idle rating=1184")
    time.sleep(.3)
    capture(host, "ranked")
    host.keys("Up","Return","Down","Return")
    time.sleep(.4)
    capture(host, "friends")
    print("Controller reports and rating persisted")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="sc2-ranked-") as directory, ExitStack() as stack:
        try:
            run(Path(directory), stack)
        except Exception:
            for log in Path(directory).rglob("client.log"):
                print(log, log.read_text(errors="replace")[-950:])
            raise
