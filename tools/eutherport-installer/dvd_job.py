"""One loopback-only DVD build per installer process."""
from pathlib import Path
import subprocess
import sys
import tempfile
import threading

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "eutherport"))
import disc

lock = threading.Lock()
state = dict(running=False, message="", ready=False, error="")


def status():
    with lock:
        return state.copy()


def update(**fields):
    with lock:
        state.update(fields)


def worker(tmp, tome):
    try:
        with tmp:
            if not disc.selected_release().exists() and not (disc.TOOLS / "repack").exists():
                raise RuntimeError("Run ./eutherport/web.sh to build DVD support first.")
            with subprocess.Popen([sys.executable, "-u", disc.__file__, tome],
                                  stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                  text=True, errors="replace") as proc:
                last = ""
                for line in proc.stdout:
                    if line.strip():
                        last = line.strip()[:300]
                        print("[DVD]", last, flush=True)
                        update(message=last)
                if proc.wait():
                    raise RuntimeError(last or "DVD preparation failed")
        release = disc.selected_release()
        update(running=False, ready=True, message="DVD verified. Ready to install.",
               paths=disc.release_paths(release))
    except Exception as exc:
        update(running=False, ready=False, error=str(exc))


def upload(handler, length):
    origin = f"http://127.0.0.1:{handler.server.server_port}"
    if (handler.headers.get("Origin") != origin or handler.headers.get("Host") != origin[7:]
            or handler.headers.get("X-EutherPort") != "DVD"):
        return handler.send_error(403)
    if length != disc.SIZE:
        return handler._send_json({"error": "Unsupported disc size"}, 400)
    with lock:
        if state["running"]:
            return handler._send_json({"error": "DVD build already running"}, 409)
        state.clear()
        state.update(running=True, ready=False, error="", message="Reading DVD")
    tmp = None
    try:
        disc.BASE.mkdir(parents=True, exist_ok=True, mode=0o700)
        tmp = tempfile.TemporaryDirectory(dir=disc.BASE)
        tome = Path(tmp.name) / "Installer Tome 1.MPQE"
        handler.connection.settimeout(120)
        disc.receive(handler.rfile, tome, lambda line: update(message=line))
        update(message="Checking disc and preparing game files…")
        threading.Thread(target=worker, args=(tmp, tome)).start()
    except Exception as exc:
        if tmp:
            tmp.cleanup()
        update(running=False, error=str(exc))
        return handler._send_json({"error": str(exc)}, 400)
    handler._send_json({"ok": True}, 202)
