#!/usr/bin/env python3
"""
EutherPort Installer — StarCraft II: Wings of Liberty (PS4)
Zero-dependency Python 3 local web server + GoldHEN FTP deployer.
"""

import argparse
import errno
import ftplib
import hashlib
import http.server
import json
import os
import posixpath
import threading
import time
import urllib.parse
import sys
import subprocess
from pathlib import Path

ROOT_DIR = Path(__file__).resolve().parent
REPO_DIR = ROOT_DIR.parent.parent
sys.path.insert(0, str(REPO_DIR / "tools"))
from online_bridge import Bridge
sys.path.insert(0, str(ROOT_DIR))
import dvd_job

BRIDGE = Bridge()

# Default paths auto-detected from the workspace
def detect_defaults():
    pkg_cands = [
        REPO_DIR / "build-ps4/dist/StarCraft2-PS4-NoData.pkg",
        REPO_DIR / "build-ps4/pkg/IV0000-SC2R00001_00-STARCRAFT2RECOMP.pkg",
    ]
    pak_cands = [
        REPO_DIR / "extracted/sc2-spirv-ps4-full.pak",
        REPO_DIR / "extracted/sc2-spirv-ps4.pak",
        REPO_DIR / "extracted/sc2-spirv.pak",
    ]
    gcn_cands = [
        REPO_DIR / "extracted/sc2-gcn-ps4-full.pak",
        REPO_DIR / "extracted/sc2-gcn.pak",
    ]
    # Prefer the retained hardware build even when a test build is newer.
    named = REPO_DIR / "build-ps4/dist/StarCraft2-PS4-Online-Alpha5l.pkg"
    if named.is_file():
        pkg_cands.insert(0, named)
    game_dir = REPO_DIR / "extracted/game"
    return {
        "pkg_name": next((p.name for p in pkg_cands if p.is_file()), "StarCraft2-PS4.pkg"),
        "ps4_ip": os.environ.get("PS4_IP", ""),
        "ps4_port": int(os.environ.get("PS4_FTP_PORT", "2121")),
        "pkg_path": str(next((p for p in pkg_cands if p.is_file()), pkg_cands[0])),
        "spirv_pak": str(next((p for p in pak_cands if p.is_file()), pak_cands[0])),
        "gcn_pak": str(next((p for p in gcn_cands if p.is_file()), gcn_cands[0])),
        "game_dir": str(game_dir),
        "pkg_exists": any(p.is_file() for p in pkg_cands),
        "spirv_exists": any(p.is_file() for p in pak_cands),
        "gcn_exists": any(p.is_file() for p in gcn_cands),
        "game_exists": game_dir.is_dir(),
    }


STATE_LOCK = threading.Lock()
INSTALL_STATE = {
    "running": False,
    "done": False,
    "error": "",
    "phase": "IDLE",
    "current_file": "",
    "files_done": 0,
    "files_total": 0,
    "bytes_done": 0,
    "bytes_total": 0,
    "speed_mbps": 0.0,
    "eta_sec": 0,
    "sha256_ok": None,
    "cancel": False,
    "logs": [],
}


def log_msg(msg: str):
    ts = time.strftime("%H:%M:%S")
    line = f"[{ts}] {msg}"
    with STATE_LOCK:
        INSTALL_STATE["logs"].append(line)
        if len(INSTALL_STATE["logs"]) > 200:
            INSTALL_STATE["logs"] = INSTALL_STATE["logs"][-200:]


def ftp_mkdirs(ftp: ftplib.FTP, remote_dir: str, created_cache: set):
    remote_dir = remote_dir.rstrip("/")
    if not remote_dir or remote_dir in created_cache:
        return
    parts = [p for p in remote_dir.split("/") if p]
    cur = ""
    for p in parts:
        cur += "/" + p
        if cur in created_cache:
            continue
        try:
            ftp.mkd(cur)
        except ftplib.error_perm:
            pass
        created_cache.add(cur)


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while True:
            chunk = f.read(1024 * 1024)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def game_files(gdir, maps_only):
    roots = [gdir]
    if maps_only:
        roots = [d for d in sorted((gdir / "Maps/Melee").glob("*.SC2Map"))
                 if all((d / f).is_file() for f in ("MapInfo", "Objects", "MapScript.galaxy"))]
    for folder in roots:
        if folder.is_symlink():
            continue
        for root, dirs, files in os.walk(folder):
            dirs[:] = [d for d in dirs if d.lower() not in {"users", "temp", "saves", "logs"}]
            for name in sorted(files):
                fp = Path(root) / name
                rel = fp.relative_to(gdir).as_posix()
                if fp.is_symlink() or rel.lower() in {"sc2_args.txt", "euthersphere.txt", "sc2_es_lobby.txt"}:
                    continue
                yield fp, rel


def run_install_worker(cfg: dict):
    t_start = time.monotonic()
    dry_run = bool(cfg.get("dry_run", False))
    ps4_ip = cfg.get("ps4_ip", "").strip()
    ps4_port = int(cfg.get("ps4_port", 2121))
    pkg_name = cfg.get("pkg_name", "StarCraft2-PS4.pkg").strip() or "StarCraft2-PS4.pkg"
    if not pkg_name.endswith(".pkg"):
        pkg_name += ".pkg"

    plan = []  # list of (local_path_or_bytes, remote_path, size, is_pkg)

    try:
        with STATE_LOCK:
            INSTALL_STATE.update({
                "running": True, "done": False, "error": "", "phase": "SCANNING",
                "current_file": "Scanning local files...", "files_done": 0, "files_total": 0,
                "bytes_done": 0, "bytes_total": 0, "speed_mbps": 0.0, "eta_sec": 0,
                "sha256_ok": None, "cancel": False, "logs": [],
            })

        log_msg(f"EutherPort Installer initialized ({'SIMULATION / DRY-RUN' if dry_run else f'PS4 FTP {ps4_ip}:{ps4_port}'})")

        if not ps4_ip and not dry_run:
            raise ValueError("Enter the PS4 address before transferring.")
        if any(c in pkg_name for c in "/\\\r\n"):
            raise RuntimeError("Use a filename without a directory.")
        if cfg.get("upload_pkg"):
            p = Path(cfg.get("pkg_path", ""))
            if p.is_file():
                plan.append((p, f"/data/pkg/{pkg_name}", p.stat().st_size, True))
                log_msg(f"Queued PKG: {p.name} ({p.stat().st_size / (1024*1024):.1f} MB)")
            elif not dry_run:
                raise RuntimeError(f"PKG not found: {p}")

        if cfg.get("upload_spirv"):
            p = Path(cfg.get("spirv_pak", ""))
            if p.is_file():
                plan.append((p, "/data/sc2/sc2-spirv.pak", p.stat().st_size, False))
                log_msg(f"Queued SPIR-V pack: {p.name} ({p.stat().st_size / (1024*1024):.1f} MB)")
            elif not dry_run:
                raise RuntimeError("Missing selected SPIRV pack.")

        if cfg.get("upload_gcn"):
            p = Path(cfg.get("gcn_pak", ""))
            if p.is_file():
                plan.append((p, "/data/sc2/sc2-gcn.pak", p.stat().st_size, False))
                log_msg(f"Queued GCN pack: {p.name} ({p.stat().st_size / (1024*1024):.1f} MB)")
            elif not dry_run:
                raise RuntimeError("Missing selected GCN pack.")

        if cfg.get("upload_game") or cfg.get("upload_maps"):
            gdir = Path(cfg.get("game_dir") or "")
            if not cfg.get("game_dir") or not gdir.is_dir():
                raise RuntimeError("Game directory missing")
            if cfg.get("first_install"):
                for required in ("Versions/Base15405/SC2.exe", "Campaigns/Liberty.SC2Campaign/Base.SC2Maps"):
                    if not (gdir / required).is_file():
                        raise RuntimeError(f"Missing game data: {required}")
                if not cfg.get("dvd") and not any(game_files(gdir, maps_only=True)):
                    raise RuntimeError("Missing complete converted Melee maps.")
            files = list(game_files(gdir, maps_only=not cfg.get("upload_game")))
            if cfg.get("upload_maps") and not any(rel.startswith("Maps/Melee/") for _, rel in files):
                raise RuntimeError("No converted Melee maps found")
            for fp, rel in files:
                if cfg.get("dvd") and rel in ("sc2-spirv.pak", "sc2-gcn.pak"):
                    continue
                plan.append((fp, f"/data/sc2/{rel}", fp.stat().st_size, False))
            log_msg(f"Queued {len(files)} game data files.")

        # Optional sc2_args.txt
        map_arg = cfg.get("map_arg", "").strip()
        if map_arg != "keep" and cfg.get("write_args", True):
            payload = b"-lobby\n" if map_arg == "-lobby" else (f"-run {map_arg}\n" if map_arg else "").encode()
            plan.append((payload, "/data/sc2/sc2_args.txt", len(payload), False))
            log_msg(f"Queued /data/sc2/sc2_args.txt ({map_arg or 'Main Menu'})")

        if dry_run and not plan:
            # Generate realistic synthetic dry-run workload so user can preview UI/game/music
            demo_files = [
                ("StarCraft2-PS4.pkg", 115 * 1024 * 1024),
                ("sc2-spirv.pak", 280 * 1024 * 1024),
                ("Campaigns/Liberty.SC2Campaign/base.SC2Assets", 650 * 1024 * 1024),
                ("Campaigns/Liberty.SC2Campaign/enUS.SC2Assets", 320 * 1024 * 1024),
                ("Mods/Liberty.SC2Mod/base.SC2Assets", 480 * 1024 * 1024),
                ("Versions/Base15405/patch.SC2Archive", 180 * 1024 * 1024),
            ]
            for name, sz in demo_files:
                plan.append((b"DEMO", f"/data/sc2/{name}", sz, name.endswith(".pkg")))

        if not plan:
            raise RuntimeError("Select files or launch settings to transfer.")
        total_bytes = sum(item[2] for item in plan)
        with STATE_LOCK:
            INSTALL_STATE["files_total"] = len(plan)
            INSTALL_STATE["bytes_total"] = total_bytes
            INSTALL_STATE["phase"] = "SIMULATING" if dry_run else "CONNECTING"

        if dry_run:
            done_bytes = 0
            for idx, (src, rpath, sz, is_pkg) in enumerate(plan, 1):
                with STATE_LOCK:
                    if INSTALL_STATE["cancel"]:
                        raise RuntimeError("Cancelled by user.")
                    INSTALL_STATE["current_file"] = rpath
                log_msg(f"[DRY-RUN] Transferring {rpath} ({sz / (1024*1024):.1f} MB)")
                steps = max(1, min(20, 100 // len(plan)))
                previous = done_bytes
                for s in range(steps):
                    with STATE_LOCK:
                        if INSTALL_STATE["cancel"]:
                            raise RuntimeError("Cancelled by user.")
                    time.sleep(min(0.18, 12 / (len(plan) * steps)))
                    done_bytes = previous + sz * (s + 1) // steps
                    elapsed = max(0.01, time.monotonic() - t_start)
                    spd = (done_bytes / (1024 * 1024)) / elapsed
                    rem = max(0, total_bytes - done_bytes)
                    eta = int((rem / (1024 * 1024)) / max(0.1, spd))
                    with STATE_LOCK:
                        INSTALL_STATE["bytes_done"] = done_bytes
                        INSTALL_STATE["speed_mbps"] = round(spd, 2)
                        INSTALL_STATE["eta_sec"] = eta
                with STATE_LOCK:
                    INSTALL_STATE["files_done"] = idx
            with STATE_LOCK:
                INSTALL_STATE["bytes_done"] = total_bytes
                INSTALL_STATE["sha256_ok"] = None
                INSTALL_STATE["phase"] = "COMPLETE"
                INSTALL_STATE["done"] = True
                INSTALL_STATE["running"] = False
            log_msg("[DRY-RUN] Simulation complete! Ready for real PS4 deploy.")
            return

        # Real GoldHEN FTP upload
        ftp = ftplib.FTP()
        log_msg(f"Connecting to GoldHEN FTP {ps4_ip}:{ps4_port} ...")
        ftp.connect(ps4_ip, ps4_port, timeout=15)
        ftp.login("anonymous", "eutherport")
        ftp.voidcmd("TYPE I")
        log_msg("Connected to PS4 GoldHEN FTP!")

        created_dirs = set()
        if cfg.get("upload_game"):
            for folder in ("Users", "Temp"):
                ftp_mkdirs(ftp, "/data/sc2/" + folder, created_dirs)
        done_bytes = 0
        skip_existing = bool(cfg.get("skip_existing", True))
        pkg_verify = None

        with STATE_LOCK:
            INSTALL_STATE["phase"] = "TRANSFERRING"

        for idx, (src, rpath, sz, is_pkg) in enumerate(plan, 1):
            with STATE_LOCK:
                if INSTALL_STATE["cancel"]:
                    raise RuntimeError("Cancelled by user.")
                INSTALL_STATE["current_file"] = rpath

            rdir = posixpath.dirname(rpath)
            ftp_mkdirs(ftp, rdir, created_dirs)

            # Skip unchanged files if requested (never skip PKG or sc2_args.txt)
            if skip_existing and not is_pkg and isinstance(src, Path) and "/Maps/Melee/" not in rpath:
                try:
                    rsz = ftp.size(rpath)
                    if rsz == sz:
                        done_bytes += sz
                        with STATE_LOCK:
                            INSTALL_STATE["files_done"] = idx
                            INSTALL_STATE["bytes_done"] = done_bytes
                        continue
                except Exception:
                    pass

            if isinstance(src, bytes):
                import io
                bio = io.BytesIO(src)
                ftp.storbinary(f"STOR {rpath}", bio, blocksize=65536)
                done_bytes += sz
            else:
                log_msg(f"Uploading {rpath} ({sz / (1024*1024):.2f} MB)")
                if is_pkg:
                    pkg_verify = (src, rpath)

                def _cb(buf):
                    nonlocal done_bytes
                    done_bytes += len(buf)
                    elapsed = max(0.01, time.monotonic() - t_start)
                    spd = (done_bytes / (1024 * 1024)) / elapsed
                    rem = max(0, total_bytes - done_bytes)
                    eta = int((rem / (1024 * 1024)) / max(0.1, spd))
                    with STATE_LOCK:
                        if INSTALL_STATE["cancel"]:
                            raise RuntimeError("Cancelled by user.")
                        INSTALL_STATE["bytes_done"] = done_bytes
                        INSTALL_STATE["speed_mbps"] = round(spd, 2)
                        INSTALL_STATE["eta_sec"] = eta

                with open(src, "rb") as f:
                    ftp.storbinary(f"STOR {rpath}", f, blocksize=262144, callback=_cb)

            with STATE_LOCK:
                INSTALL_STATE["files_done"] = idx
                INSTALL_STATE["bytes_done"] = done_bytes

        # Verify uploaded PKG SHA-256 on PS4
        if pkg_verify:
            local_pkg, remote_pkg = pkg_verify
            with STATE_LOCK:
                INSTALL_STATE["phase"] = "VERIFYING SHA-256"
                INSTALL_STATE["current_file"] = f"Verifying {remote_pkg} ..."
            log_msg(f"Computing local SHA-256 for {local_pkg.name} ...")
            local_sha = sha256_file(local_pkg)
            log_msg(f"Streaming {remote_pkg} back from PS4 for SHA-256 verification ...")
            h = hashlib.sha256()
            ftp.retrbinary(f"RETR {remote_pkg}", h.update, blocksize=262144)
            remote_sha = h.hexdigest()
            ok = (local_sha == remote_sha)
            with STATE_LOCK:
                INSTALL_STATE["sha256_ok"] = ok
            if ok:
                log_msg(f"SHA-256 VERIFIED OK: {remote_sha[:16]}...")
            else:
                raise RuntimeError(f"SHA-256 MISMATCH! local={local_sha[:12]} remote={remote_sha[:12]}")

        ftp.quit()
        with STATE_LOCK:
            INSTALL_STATE["phase"] = "COMPLETE"
            INSTALL_STATE["done"] = True
            INSTALL_STATE["running"] = False
            INSTALL_STATE["eta_sec"] = 0
        log_msg("Transfer complete. Install the package in GoldHEN Package Installer." if pkg_verify else "Transfer complete.")

    except Exception as e:
        log_msg(f"ERROR: {e}")
        with STATE_LOCK:
            INSTALL_STATE["error"] = str(e)
            INSTALL_STATE["phase"] = "ERROR"
            INSTALL_STATE["running"] = False


class EutherPortHandler(http.server.BaseHTTPRequestHandler):
    def log_message(self, fmt, *args):
        pass  # keep terminal clean

    def _send_json(self, obj, code=200):
        data = json.dumps(obj).encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        parsed = urllib.parse.urlparse(self.path)
        if parsed.path in ("/", "/index.html"):
            html = (ROOT_DIR / "index.html").read_bytes()
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(html)))
            self.end_headers()
            self.wfile.write(html)
            return
        if parsed.path == "/api/bridge":
            self._send_json(BRIDGE.status())
            return
        if parsed.path == "/api/dvd":
            self._send_json(dvd_job.status())
            return
        if parsed.path == "/api/defaults":
            self._send_json(detect_defaults())
            return
        if parsed.path == "/api/status":
            with STATE_LOCK:
                self._send_json(dict(INSTALL_STATE))
            return
        self.send_error(404)

    def do_POST(self):
        parsed = urllib.parse.urlparse(self.path)
        clen = int(self.headers.get("Content-Length", "0"))
        if parsed.path == "/api/dvd":
            return dvd_job.upload(self, clen)
        if not 0 <= clen <= 65536:
            return self.send_error(413)
        body = self.rfile.read(clen) if clen > 0 else b"{}"
        try:
            payload = json.loads(body.decode("utf-8") or "{}")
        except Exception:
            payload = {}

        if parsed.path in ("/api/bridge/start", "/api/bridge/stop", "/api/start"):
            origin = f"http://127.0.0.1:{self.server.server_port}"
            if (self.headers.get("Origin") != origin or self.headers.get("Host") != origin[7:]
                    or self.headers.get_content_type() != "application/json"):
                self._send_json({"error": "Use the local EutherPort page."}, 403)
                return
        if parsed.path in ("/api/bridge/start", "/api/bridge/stop"):
            try:
                if parsed.path.endswith("/start"):
                    remote = payload.get("remote") if isinstance(payload, dict) else None
                    if not isinstance(remote, str):
                        raise ValueError("Enter a server name.")
                    BRIDGE.start(remote, ca=os.environ.get("ES_CA"))
                else:
                    BRIDGE.stop()
                self._send_json(BRIDGE.status())
            except (OSError, ValueError) as error:
                self._send_json({"error": str(error)}, 400)
            return

        if parsed.path == "/api/test-ftp":
            ip = payload.get("ps4_ip", "").strip()
            if not ip:
                return self._send_json({"error": "Enter the PS4 address."}, 400)
            port = int(payload.get("ps4_port", 2121))
            try:
                ftp = ftplib.FTP()
                ftp.connect(ip, port, timeout=4)
                banner = ftp.getwelcome()
                ftp.login("anonymous", "eutherport")
                ftp.quit()
                self._send_json({"ok": True, "banner": banner})
            except Exception as e:
                self._send_json({"ok": False, "error": str(e)})
            return

        if parsed.path == "/api/start":
            if payload.get("dvd"):
                dvd = dvd_job.status()
                if not dvd["ready"]:
                    return self._send_json({"error": "Verify the DVD first"}, 409)
                payload.update(dvd["paths"])
                payload.update(upload_game=True, upload_pkg=True, upload_spirv=True,
                               upload_gcn=True, upload_maps=False, skip_existing=False,
                               first_install=True, write_args=False)
            with STATE_LOCK:
                if INSTALL_STATE["running"]:
                    self._send_json({"ok": False, "error": "Installation already running."}, 409)
                    return
            t = threading.Thread(target=run_install_worker, args=(payload,), daemon=True)
            t.start()
            self._send_json({"ok": True})
            return

        if parsed.path == "/api/cancel":
            with STATE_LOCK:
                INSTALL_STATE["cancel"] = True
            self._send_json({"ok": True})
            return

        self.send_error(404)


def main():
    parser = argparse.ArgumentParser(description="Advanced EutherPort FTP installer")
    parser.add_argument("--release", type=Path, help="Verified Local kit containing media.json and Local/")
    args = parser.parse_args()
    if args.release:
        root = args.release.resolve(strict=True)
        dvd_job.disc.verify_release(root)
        dvd_job.update(ready=True, message="Local media verified.", paths=dvd_job.disc.release_paths(root))
    port = int(os.environ.get("EUTHERPORT_PORT", "8787"))
    for candidate in (port, 24805, 0):
        try:
            httpd = http.server.ThreadingHTTPServer(("127.0.0.1", candidate), EutherPortHandler)
            break
        except OSError as error:
            if "EUTHERPORT_PORT" in os.environ or error.errno != errno.EADDRINUSE or candidate == 0:
                raise
    url = f"http://127.0.0.1:{httpd.server_port}"
    print(f"=======================================================")
    print(f"  EutherPort Installer — StarCraft II PS4")
    print(f"  Open in browser: {url}", flush=True)
    print(f"=======================================================")
    if not args.release and os.environ.get("EP_DVD"):
        dvd_job.start_iso(os.environ["EP_DVD"], os.environ["EP_READER"])
    if os.environ.get("EP_FIREFOX"):
        try:
            subprocess.Popen([os.environ["EP_FIREFOX"], url])
        except OSError:
            print(f"Open Windows Firefox at {url}", flush=True)
    elif os.environ.get("EUTHERPORT_NO_BROWSER") != "1":
        threading.Timer(0.6, lambda: subprocess.Popen(["firefox", url])).start()
    try:
        httpd.serve_forever()
    except KeyboardInterrupt:
        print("\n[EutherPort] Shutting down.")
    finally:
        httpd.server_close()
        BRIDGE.stop()


if __name__ == "__main__":
    main()
