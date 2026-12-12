"""Create local PS4 media from one supported disc image on Linux."""
from argparse import ArgumentParser
import os
from pathlib import Path
import subprocess
import tempfile

import disc


def main():
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    args = parser.parse_args()
    os.umask(0o077)
    if args.iso.stat().st_size != disc.DISC_SIZE:
        parser.error("Use the US Wings of Liberty 1.0 DVD ISO.")
    disc.BASE.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=disc.BASE) as tmp:
        tome = Path(tmp) / "Installer Tome 1.MPQE"
        last = None

        def progress(message):
            nonlocal last
            if last != message:
                print(message, flush=True)
                last = message

        with args.iso.open("rb") as f:
            f.seek(disc.START)
            disc.receive(f, tome, progress)
        print("Verified DVD archive", flush=True)
        if not disc.selected_release().exists():
            subprocess.run([disc.ROOT / "eutherport/build-disc-tools.sh"], check=True)
        disc.build(tome)
    release = disc.selected_release()
    print("Verified local kit", release)
    print("Game package", release / "Local/pkg" / disc.PKG)


if __name__ == "__main__":
    main()
