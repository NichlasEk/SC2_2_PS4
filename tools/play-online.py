#!/usr/bin/env python3
"""Start a Linux client or a console companion. Python 3.11+."""
import argparse
import os
from pathlib import Path
import select
import socket
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[1]
ES = Path(os.environ.get("EUTHERSPHERE_DIR", ROOT.parent / "EutherSphere")).resolve()
GAME = ROOT / "build-gcc/sc2_recomp"
DATA = ROOT / "extracted/game"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    modes = ["host", "lan", "online", "bridge", "relay"]
    parser.add_argument("mode", choices=modes, nargs="?")
    parser.add_argument("--menu", action="store_true", help="Open the campaign and multiplayer menu")
    parser.add_argument("--remote", default=os.environ.get("ES_REMOTE"))
    parser.add_argument("--ca", help="Private pilot CA file")
    args = parser.parse_args()
    if not args.mode:
        print("1  Starta LAN-server och spela på PC\n2  Spela på befintligt LAN"
              "\n3  Spela online på PC\n4  Onlinebrygga för PS4\n5  LAN-server för två konsoler")
        choice = input("Välj [1] ").strip() or "1"
        if choice not in list("12345"):
            parser.error("Välj 1–5")
        args.mode = modes[int(choice) - 1]

    play = args.mode not in ("bridge", "relay")
    if play:
        for path in (GAME, DATA / "Versions/Base15405/SC2.exe"):
            if not path.is_file():
                parser.error(f"Saknar {path}")
        if not args.menu and not any((DATA / "Maps/Melee").glob("*.SC2Map/MapInfo")):
            parser.error("Installera konverterade Melee-kartor först")

    env = os.environ.copy()
    env["EUTHERSPHERE_HOST"] = "auto" if args.mode == "lan" else "127.0.0.1:24800"
    service = None
    if args.mode in ("host", "relay"):
        service = [ES / "build/euthersphere-server"]
    if args.mode in ("online", "bridge"):
        remote = args.remote or input("Serverns DNS-namn ").strip()
        if not remote:
            parser.error("Ange en server")
        service = [sys.executable, ES / "online/relay.py", "bridge", "--remote", remote]
        if args.ca:
            service.extend(["--ca", args.ca])
        if play:
            service.extend(["--local-port", "24810"])
            env["EUTHERSPHERE_HOST"] = "127.0.0.1:24810"
        else:
            service.append("--lan")
    child = None
    try:
        if args.mode in ("online", "bridge"):
            child = subprocess.Popen(service, stdout=subprocess.PIPE, text=True)
            if not select.select([child.stdout], [], [], 20)[0] or not child.stdout.readline().startswith("READY "):
                parser.error("Kunde inte starta TLS-bryggan. Kontrollera server, certifikat och port.")
        elif service:
            child = subprocess.Popen(service)
            for _ in range(120):
                time.sleep(.1)
                if child.poll() is not None:
                    parser.error("Tjänsten stannade. Finns redan en server? Välj LAN för att ansluta.")
                try:
                    with socket.create_connection(("127.0.0.1", 24800), .3):
                        break
                except OSError:
                    continue
            else:
                parser.error("Servern svarar inte")
        if not play:
            print("Redo för PS4. Avsluta med Ctrl+C.", flush=True)
            return child.wait()
        return subprocess.call([GAME, "--menu" if args.menu else "--lobby", DATA], cwd=ROOT, env=env)
    finally:
        if child and child.poll() is None:
            child.terminate()
            child.wait()


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        sys.exit(130)
    except OSError as error:
        sys.exit(str(error))
