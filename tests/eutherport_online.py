"""Simulate EutherPort uploads without sending any files to a console."""
from pathlib import Path
import runpy
import tempfile
from unittest.mock import patch

installer = runpy.run_path(str(Path(__file__).resolve().parents[1] / "tools/eutherport-installer/server.py"))
with tempfile.TemporaryDirectory() as tmp, patch("ftplib.FTP") as ftp:
    data = Path(tmp)
    files = ("MapInfo", "Objects", "MapScript.galaxy")
    folder = data / "Maps/Melee/Test.SC2Map"
    folder.mkdir(parents=True)
    for name in files:
        (folder / name).write_bytes(b"map")
    for name in ("Users/profile", "Temp/tmp", "Saves/slot", "sc2_args.txt", "euthersphere.txt"):
        path = data / name
        path.parent.mkdir(exist_ok=True)
        path.write_bytes(b"old")
    (data / "other").write_bytes(b"data")
    uploaded = {}

    def record(command, stream, **kwargs):
        uploaded[command] = stream.read()

    ftp.return_value.storbinary.side_effect = record
    ftp.return_value.size.return_value = 3
    config = dict(game_dir=tmp, dry_run=False, upload_maps=True, map_arg="-lobby")
    installer["run_install_worker"](config)
    expected = {"STOR /data/sc2/Maps/Melee/Test.SC2Map/" + name: b"map" for name in files}
    assert uploaded == dict(expected, **{"STOR /data/sc2/sc2_args.txt": b"-lobby\n"}), uploaded
    uploaded.clear()
    installer["run_install_worker"](dict(config, upload_game=True, map_arg="keep"))
    assert uploaded == dict(expected, **{"STOR /data/sc2/other": b"data"}), uploaded
    (folder / "Objects").unlink()
    uploaded.clear()
    installer["run_install_worker"](config)
    assert not uploaded and installer["INSTALL_STATE"]["phase"] == "ERROR"
    print("Map updates, launch selection, profile preservation and incomplete map rejection passed")
