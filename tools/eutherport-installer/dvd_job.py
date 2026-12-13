"""One loopback-only DVD build per installer process."""
from contextlib import nullcontext
import os
from pathlib import Path, PureWindowsPath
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


# Optical and removable Windows drives need not be mounted in WSL.
# Keep the full path out of command text and the HTTP API.
WINDOWS_READ = """
$ErrorActionPreference = 'Stop'
$file = [IO.File]::OpenRead($env:EP_SELECTED)
try {
    if ($file.Length -ne DISC_SIZE) { throw 'Unexpected DVD size' }
    $file.Position = DISC_START
    $remaining = DISC_BYTES
    $out = [Console]::OpenStandardOutput()
    $buf = New-Object byte[] 1048576
    while ($remaining -gt 0) {
        $n = $file.Read($buf, 0, [int][Math]::Min([long]$buf.Length, $remaining))
        if (!$n) { throw 'Incomplete DVD' }
        $out.Write($buf, 0, $n)
        $remaining -= $n
    }
    $out.Flush()
} finally { $file.Dispose() }
"""


def start_iso(path, reader):
    """Import the Windows launcher's selection through the normal DVD job."""
    name = PureWindowsPath(path).name
    update(running=True, ready=False, message=f"Reading {name}", error="")
    threading.Thread(target=windows_import, args=(path, reader)).start()


def windows_import(path, reader):
    name = PureWindowsPath(path).name
    script = (WINDOWS_READ.replace("DISC_SIZE", str(disc.DISC_SIZE))
              .replace("DISC_START", str(disc.START)).replace("DISC_BYTES", str(disc.SIZE)))
    env = dict(os.environ, EP_SELECTED=path, WSLENV="EP_SELECTED")
    try:
        disc.BASE.mkdir(parents=True, exist_ok=True, mode=0o700)
        with tempfile.TemporaryDirectory(dir=disc.BASE) as tmp:
            tome = Path(tmp) / "Installer Tome 1.MPQE"
            with subprocess.Popen([reader, "-NoProfile", "-NonInteractive", "-Command", script],
                                  env=env, stdout=subprocess.PIPE) as proc:
                disc.receive(proc.stdout, tome, lambda line: update(message=f"{name} · {line}"))
                if proc.wait():
                    raise RuntimeError("Cannot read the selected ISO. Select it again in Firefox.")
            worker(nullcontext(), tome)
    except Exception as exc:
        update(running=False, ready=False, error=str(exc))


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
