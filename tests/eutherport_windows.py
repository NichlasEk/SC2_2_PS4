"""Offline Windows ZIP smoke test on Linux. Simulate WSL identity and installed packages."""
from hashlib import sha256
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from zipfile import ZipFile

from eutherport_archive import audit


def check(filename):
    with tempfile.TemporaryDirectory() as tmp:
        bundle = Path(tmp) / "Windows setup"
        with ZipFile(filename) as archive:
            assert sorted(archive.namelist()) == sorted([
                "Install.cmd", "Enable-WSL.cmd", "README.txt", "setup.sh",
                "toolchain.sh", "source.tar.gz", "source.sha256"])
            archive.extractall(bundle)
        for path in bundle.glob("*.cmd"):
            assert b"\n" not in path.read_bytes().replace(b"\r\n", b"")
        src = bundle / "source.tar.gz"
        audit(src)
        digest = sha256(src.read_bytes()).hexdigest()
        setup = bundle / "setup.sh"
        # Only change the temporary test copy. No network, sudo or real host installs.
        script = setup.read_text().replace("source /etc/os-release", """
ID=ubuntu
VERSION_ID=24.04
uname() { if [[ $1 == -m ]]; then echo x86_64; else echo 6-microsoft-standard-WSL2; fi; }
dpkg-query() { echo installed; }
df() { echo "test 0 0 60000000"; }
sudo() { exit 90; }
""")
        setup.write_text(script)
        (bundle / "toolchain.sh").write_text("""
[[ -x "$project/install.sh" && -x "$project/eutherport/web.sh" ]] || exit 91
[[ "$EUTHERPORT_NO_BROWSER" == 1 ]] || exit 92
exit 0
""")
        def run():
            return subprocess.run(["bash", setup], env=dict(os.environ, HOME=tmp, LC_ALL="C"),
                                  capture_output=True, text=True)
        project = Path(tmp) / ".local/share/eutherport-sc2" / digest
        first = run()
        assert first.returncode == 0, first.stderr
        (project / "marker").touch()
        assert run().returncode == 0 and (project / "marker").exists()
        src.write_bytes(b"damaged")
        bad = run()
        assert bad.returncode != 0 and "FAILED" in bad.stdout, bad
        print("Windows ZIP, extraction, reuse and corruption checks passed")


if __name__ == "__main__":
    check(sys.argv[1])
