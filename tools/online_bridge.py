"""Lifecycle for one EutherSphere TLS bridge owned by this launcher."""
import importlib.util
import os
from pathlib import Path
import re
import select
import subprocess
import sys
import threading

ES = Path(os.environ.get("EUTHERSPHERE_DIR", Path(__file__).resolve().parents[2] / "EutherSphere")).resolve()


def endpoint(value):
    host, sep, port = value.strip().partition(":")
    if len(host) > 253 or not all(re.fullmatch(r"[a-zA-Z0-9](?:[a-zA-Z0-9-]{0,61}[a-zA-Z0-9])?", label)
                                 for label in host.split(".")):
        raise ValueError("Enter a server name without a URL, path or credentials.")
    if sep and (not re.fullmatch(r"[0-9]{1,5}", port) or not 1 <= int(port) <= 65535):
        raise ValueError("Port must be between 1 and 65535.")
    return host, int(port) if sep else (443 if host.lower() == "apothictech.se" else 24443)


class Bridge:
    lan_port = 24810
    discovery_port = 24812

    def __init__(self):
        self.lock = threading.RLock()
        self.process = None
        self.remote = ""

    def status(self):
        with self.lock:
            running = self.process is not None and self.process.poll() is None
            return dict(running=running, remote=self.remote, exited=bool(self.process and not running))

    def start(self, remote, *, lan=True, ca=None):
        host, port = endpoint(remote)
        public = host.lower() == "apothictech.se" and port == 443
        script = ES / "online" / ("wss.py" if public else "relay.py")
        if public and importlib.util.find_spec("websockets") is None:
            raise ValueError("Install Python websockets 17.x for the public server.")
        if not script.is_file():
            raise ValueError(f"Missing EutherSphere/online/{script.name}. Check EUTHERSPHERE_DIR.")
        cmd = [sys.executable, script, "bridge", "--remote", host, "--port", str(port),
               "--local-port", str(self.lan_port) if lan else "24811"]
        if lan:
            cmd.extend(["--lan", "--discover-port", str(self.discovery_port)])
        if ca:
            cmd.extend(["--ca", ca])
        with self.lock:
            if self.status()["running"]:
                raise ValueError("Stop the current bridge before changing servers.")
            self.stop()
            proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            self.process = proc
            try:
                if not select.select([proc.stdout], [], [], 15)[0]:
                    raise ValueError("Bridge startup timed out. Check the server and port.")
                first = proc.stdout.readline()
                if not first.startswith("READY bridge "):
                    if "CERTIFICATE_VERIFY_FAILED" in first:
                        raise ValueError("Certificate verification failed. Check the server name and CA.")
                    if "already in use" in first:
                        raise ValueError("Bridge port in use. Check other EutherPort instances.")
                    raise ValueError("Cannot connect. Check the server name, port and TLS configuration.")
                self.remote = f"{host}:{port}"
                # Drain subsequent transport messages so a full pipe cannot stall the child.
                threading.Thread(target=self._drain, args=(proc,), daemon=True).start()
                return proc
            except BaseException:
                self.stop()
                raise

    @staticmethod
    def _drain(proc):
        for line in proc.stdout:
            print(line.rstrip(), file=sys.stderr)

    def stop(self):
        with self.lock:
            proc = self.process
            if proc is None:
                return
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=4)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()
            proc.stdout.close()
            self.process = None
            self.remote = ""
