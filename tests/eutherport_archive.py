"""Audit the Linux source download without extracting it or following links."""
from hashlib import sha256
from pathlib import PurePosixPath
import sys
import tarfile

ASSETS = {
    "eutherport/assets/art.png": "fdee9144171e5731d66c1796124a66a6be74a818faa7d7ac41876c56c0a9ed52",
    "eutherport/assets/bg.jpg": "aa0adb6e21883bb1103727ebd8e7ec25a7439611b82be82d9fc0b44f74668bb6",
    "eutherport/assets/sc2-hyperion.mod": "4ef48f249639a0454f55c9e6182127bf2a063725843cdf49d4c6957e762cfa4c",
    "eutherport/assets/sc2-mar-sara.mod": "b5a24140caa46298dc85f040d981710d24b7e0474ef978d96fb26063d9fcf8d7",
    "eutherport/assets/sc2-zero-hour.mod": "5e57ffa22fa90a11a31a0fa98bce408bc44b3beee8482b91ac7192c140ef119c",
}
TEXT = set(".h .py .c .cpp .sh .md .js .html .txt .hpp .tsv .patch .cmake .inc .frag .cmd".split())
REQUIRED = {"install.sh", "README.md", "THIRD_PARTY_NOTICES.md", "eutherport/iso.py",
            "eutherport/assets/render.sh", "eutherport/assets/compose_sc2.py", *ASSETS}


def audit(filename):
    seen = set()
    with tarfile.open(filename, "r:gz") as archive:
        for item in archive:
            path = PurePosixPath(item.name)
            if path.is_absolute() or ".." in path.parts or path.parts[:1] != ("EutherPort-SC2-Linux-1.0",):
                raise ValueError(item.name)
            if item.isdir():
                continue
            name = "/".join(path.parts[1:])
            if not item.isfile() or name in seen or item.size > 1_000_000:
                raise ValueError(item.name)
            seen.add(name)
            data = archive.extractfile(item).read()
            if name in ASSETS:
                if sha256(data).hexdigest() != ASSETS[name]:
                    raise ValueError(name)
            elif path.suffix in TEXT or name in {".gitignore", ".gitattributes"}:
                if "\0" in data.decode("utf-8"):
                    raise ValueError(name)
            else:
                raise ValueError(name)
            if name == "install.sh" and not item.mode & 0o100:
                raise ValueError("install.sh is not executable")
    if REQUIRED - seen:
        raise ValueError(REQUIRED - seen)
    print(f"Checked {len(seen)} files including {len(ASSETS)} pinned installer assets")


if __name__ == "__main__":
    audit(sys.argv[1])
