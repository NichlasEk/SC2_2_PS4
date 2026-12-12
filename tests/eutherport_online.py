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
    assert installer["INSTALL_STATE"]["phase"] == "ERROR"
    ftp.assert_not_called()
    config["ps4_ip"] = "192.0.2.10"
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

    # Full install should fail before connecting if a component is missing.
    setup = dict(ps4_ip="192.0.2.10", game_dir=tmp, first_install=True, upload_game=True, upload_pkg=True,
                 upload_spirv=True, upload_gcn=True, map_arg="", skip_existing=False,
                 pkg_name="Alpha5.pkg", pkg_path=str(data / "other"),
                 spirv_pak=str(data / "other"), gcn_pak=str(data / "other"))
    ftp.reset_mock()
    installer["run_install_worker"](setup)
    assert installer["INSTALL_STATE"]["phase"] == "ERROR"
    ftp.assert_not_called()
    for path in (folder / "Objects", data / "Versions/Base15405/SC2.exe",
                 data / "Campaigns/Liberty.SC2Campaign/Base.SC2Maps"):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(b"map")
    installer["run_install_worker"](dict(setup, gcn_pak=""))
    assert installer["INSTALL_STATE"]["phase"] == "ERROR"
    ftp.assert_not_called()
    ftp.return_value.retrbinary.side_effect = lambda cmd, callback, **kw: callback(b"data")
    installer["run_install_worker"](setup)
    assert installer["INSTALL_STATE"]["sha256_ok"]
    assert uploaded["STOR /data/pkg/Alpha5.pkg"] == b"data"
    assert uploaded["STOR /data/sc2/sc2_args.txt"] == b""
    assert uploaded["STOR /data/sc2/sc2-gcn.pak"] == b"data"
    assert uploaded["STOR /data/sc2/sc2-spirv.pak"] == b"data"
    assert not any("/Users/" in name or "/Temp/" in name for name in uploaded)
    ftp.return_value.mkd.assert_any_call("/data/sc2/Users")
    ftp.return_value.mkd.assert_any_call("/data/sc2/Temp")
    print("First install, missing components and package verification passed")

    # The DVD contains no extra Melee maps. Both shader packs are already in sc2/.
    (folder / "Objects").unlink()
    for name in ("sc2-gcn.pak", "sc2-spirv.pak"):
        (data / name).write_bytes(b"pack")
    uploaded.clear()
    ftp.return_value.storbinary.reset_mock()
    installer["run_install_worker"](dict(setup, dvd=True, write_args=False,
                                         gcn_pak=str(data / "sc2-gcn.pak"),
                                         spirv_pak=str(data / "sc2-spirv.pak")))
    assert installer["INSTALL_STATE"]["sha256_ok"]
    assert ftp.return_value.storbinary.call_count == len(uploaded)
    assert "STOR /data/sc2/sc2_args.txt" not in uploaded
    assert uploaded["STOR /data/sc2/sc2-gcn.pak"] == b"pack"
    print("DVD plan queues each shader once and preserves launch settings")
