"""Run three Simple64 games with two real Linux clients and a temporary relay."""
from contextlib import ExitStack
import argparse
import sys
import os
from pathlib import Path
import re
import select
import subprocess
import tempfile
import time

from Xlib import X, XK, display
from Xlib.ext import xtest

ROOT = Path(__file__).resolve().parents[1]
GAME = ROOT / "build-gcc/sc2_recomp"
DATA = ROOT / "extracted/game"
PACK = ROOT / "extracted/sc2-spirv-full.pak"
RELAY = ROOT.parent / "EutherSphere/build/euthersphere-server"
INIT = r"SDL2\+OpenGL initialized"


def stop(process):
    if process.poll() is None:
        process.terminate()
        try:
            process.wait(timeout=3)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()


def launch(stack, *args, **kwargs):
    process = subprocess.Popen(args, **kwargs)
    stack.callback(stop, process)
    return process


class Client:
    def __init__(self, stack, work, name, port, private=False):
        self.name = name
        root = work / name
        root.mkdir()
        for folder in ("Users", "Temp"):
            (root / folder).mkdir()
        for asset in DATA.iterdir():
            if asset.name.lower() not in {"users", "temp", "saves", "logs"}:
                (root / asset.name).symlink_to(asset)
        # Xvfb selects an unused display. Never send input to the user's desktop.
        server = launch(stack, "Xvfb", "-displayfd", "1", "-noreset", "-screen", "0",
                        "1024x768x24", "-nolisten", "tcp", stdout=subprocess.PIPE)
        if not select.select([server.stdout], [], [], 10)[0]:
            raise TimeoutError("Xvfb startup")
        number = ":" + str(int(server.stdout.readline()))
        self.x = display.Display(number)
        stack.callback(self.x.close)
        env = {k: v for k, v in os.environ.items()
               if not k.startswith(("SC2_", "EUTHERSPHERE_"))}
        env.update(DISPLAY=number, SDL_VIDEODRIVER="x11", SDL_AUDIODRIVER="dummy",
                   SC2_FRAMES="0", SC2_SPIRV_PACK=str(PACK), EUTHERSPHERE_NAME=name,
                   EUTHERSPHERE_HOST=f"127.0.0.1:{port}")
        if private:
            env["EUTHERSPHERE_LOCAL_BRIDGE"] = "1"
        self.log = root / "client.log"
        with self.log.open("wb") as stream:
            self.process = launch(stack, GAME, "--menu", root, cwd=root, env=env,
                                  stderr=stream, stdout=subprocess.DEVNULL)
        self.offset = 0
        self.wait(INIT)

    def wait(self, pattern, seconds=45):
        deadline = time.monotonic() + seconds
        with self.log.open("rb") as stream:
            while time.monotonic() < deadline and self.process.poll() is None:
                stream.seek(self.offset)
                data = stream.read()
                match = re.search(pattern.encode(), data)
                if match:
                    self.offset += match.end()
                    return tuple(s.decode() for s in match.groups())
                time.sleep(.15)
        raise RuntimeError(f"{self.name} failed waiting for {pattern}, exit={self.process.poll()}")

    def keys(self, *keys):
        for chord in keys:
            codes = [self.x.keysym_to_keycode(XK.string_to_keysym(k))
                     for k in chord.split("+")]
            for code in codes:
                xtest.fake_input(self.x, X.KeyPress, code)
            for code in reversed(codes):
                xtest.fake_input(self.x, X.KeyRelease, code)
            self.x.sync()
            time.sleep(.12)


def tls_relay(stack, work, port):
    sys.path.insert(0, str(ROOT / "tools"))
    from online_bridge import Bridge, ES

    cert, key = work / "cert.pem", work / "key.pem"
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
                    "-subj", "/CN=localhost", "-addext", "subjectAltName=IP:127.0.0.1",
                    "-keyout", key, "-out", cert], check=True, stderr=subprocess.DEVNULL)
    log = work / "relay.log"
    with log.open("wb") as stream:
        relay = launch(stack, sys.executable, ES / "online/relay.py", "serve", "--relay", RELAY,
                       "--base", str(port), "--port", str(port+4), "--cert", cert, "--key", key,
                       cwd=work, stdout=stream)
    for _ in range(100):
        if b"READY serve " in log.read_bytes():
            break
        if relay.poll() is not None:
            raise RuntimeError("TLS relay exited during startup")
        time.sleep(.1)
    else:
        raise TimeoutError("TLS relay startup")
    remote = f"127.0.0.1:{port+4}"
    shared, private = Bridge(), Bridge()
    stack.callback(shared.stop)
    stack.callback(private.stop)
    try:
        private.start(remote, lan=False)
    except ValueError as exc:
        if "Certificate verification failed" not in str(exc):
            raise
    else:
        raise RuntimeError("Untrusted certificate accepted")
    shared.start(remote, ca=cert)
    private.start(remote, lan=False, ca=cert)
    print("TLS certificate rejection and both bridge startups OK", flush=True)
    return relay


def run(work, stack, online, public=False, quick=False, watch=False):
    port = 31000 + os.getpid() % 10000
    if public:
        port = 24811
        relay = launch(stack, sys.executable, ROOT.parent / "EutherSphere/online/wss.py",
                       "bridge", "--remote", "apothictech.se", "--local-port", str(port),
                       stdout=subprocess.PIPE)
        if not select.select([relay.stdout], [], [], 15)[0] or not relay.stdout.readline().startswith(b"READY bridge "):
            raise RuntimeError("Public WSS bridge unavailable")
    elif online:
        relay = tls_relay(stack, work, port)
    else:
        relay = launch(stack, RELAY, "--tcp-port", str(port), "--udp-port", str(port+1),
                       "--discover-port", str(port+2), "--http-port", str(port+3),
                       cwd=work, stdout=subprocess.DEVNULL)
    host = Client(stack, work, "Host", port, private=public)
    guest = Client(stack, work, "Guest", port, private=online or public)
    players = [host, guest]
    watcher = Client(stack, work, "Visitor", port) if watch else None
    if relay.poll() is not None:
        raise RuntimeError("Test relay exited during startup")
    time.sleep(.6)
    for client in players:
        client.keys("Down", "Return")
    if online:
        host.keys("n")  # Same discovery route as Square on the console.
    if quick:
        host.keys("Left")
    if watcher:
        host.keys(*(["Right"] * 4))
    host.keys("Up", "Return")
    if online:
        host.wait(r"Connecting to [0-9.]+:24810 ")
    code, = host.wait(r"CODE (\d{4})")
    if watcher:
        watcher.keys("Down","Return","Left","Left","Left","Down","Down","Return",*code,"Return")
        watcher.wait(r"Room #")
    if quick:
        guest.keys("Left", "Up", "Return")
    else:
        guest.keys("Right", "Down", "Down", "Right", "Down", "Return", *code, "Return")

    rooms = set()
    for game in range(3):
        if game:
            first, second = players if game == 1 else players[::-1]
            first.keys("Control_L+F9")
            first.wait(INIT)
            second.keys("Control_L+F9")
            second.wait(INIT)
        if online:
            if game:
                host.wait(r"Connecting to [0-9.]+:24810 ")
            guest.wait(r"Connecting to 127.0.0.1:24811 ")
        pairs = [p.wait(r"Room #(\d+) \[CODE (\d{4})\].*?\(2/2 players") for p in players]
        room, invite = pairs[0]
        if pairs[0] != pairs[1] or room in rooms or (not game and invite != code):
            raise RuntimeError("Expected two players in the same fresh room")
        rooms.add(room)
        guest.keys("Return")
        host.keys("Return")
        prefix = "sc2-next-" if game else ("sc2-wol-start2-" if public or online else "sc2-wol-start1-")
        boots = [p.wait(rf"BOOT room={invite} slot={slot} id=({prefix}\S+) fixedseed=(\d+)\s")
                 for slot, p in enumerate(players)]
        if boots[0] != boots[1]:
            raise RuntimeError("Game ID or seed mismatch")
        ticks = [p.wait(r"Synced tick=100 inputs=([0-9a-f]{8})") for p in players]
        if ticks[0] != ticks[1]:
            raise RuntimeError("Turn 100 input digest mismatch")
        print(f"Game {game+1}/3, room #{room}, turn 100, digest {ticks[0][0]} OK", flush=True)

        if watcher and game == 0:
            assert watcher.wait(r"Synced tick=100 inputs=([0-9a-f]{8})") == ticks[0]
            print("Watcher matched turn 100", flush=True)
            stop(watcher.process)
            return
        if public and game == 0:
            began = time.monotonic()
            later = [p.wait(r"Synced tick=400 inputs=([0-9a-f]{8})", seconds=80) for p in players]
            elapsed = time.monotonic() - began
            if later[0] != later[1]:
                raise RuntimeError("Turn 400 input digest mismatch")
            print(f"Turns 100 to 400: {elapsed:.2f} seconds, {300 / elapsed:.1f} turns/s, digest {later[0][0]}", flush=True)

    for client in players:
        client.keys("Control_L+F8")
        client.wait(INIT)
    # Verify both menus accept input by opening multiplayer again.
    time.sleep(.6)
    for client in players:
        client.keys("Down", "Return", "Up", "Return")
        client.wait(r"Room #\d+ \[CODE \d{4}\].*?\(1/2 players")
    print("Both clients returned to interactive menus OK")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--public", action="store_true", help="Run two local clients through the live apothictech.se WSS relay")
    mode.add_argument("--online", action="store_true", help="Use a temporary TLS relay and both Alpha 5 bridges")
    routes = parser.add_mutually_exclusive_group()
    routes.add_argument("--watch", action="store_true")
    routes.add_argument("--quick", action="store_true")
    args = parser.parse_args()
    for path in (GAME, RELAY, PACK, DATA / "Maps/Melee/Simple64_WoL.SC2Map/MapInfo"):
        if not path.is_file():
            raise SystemExit(f"Missing test prerequisite: {path}")
    with tempfile.TemporaryDirectory(prefix="sc2-rematch-") as directory, ExitStack() as stack:
        run(Path(directory), stack, args.online, args.public, args.quick, args.watch)
