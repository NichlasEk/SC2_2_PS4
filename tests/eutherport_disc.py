"""DVD import checks without proprietary input, a PS4 or the SDK."""
from hashlib import sha256
from io import BytesIO
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "eutherport"))
import disc
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools/eutherport-installer"))
import dvd_job


class DVDTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        mock = patch.multiple(disc, SIZE=4, TOME_SHA=sha256(b"disc").hexdigest())
        mock.start()
        self.addCleanup(mock.stop)

    def test_windows_selection(self):
        path = r"D:\A & B\StarCraft's DVD.iso"
        reader = self.root / "reader"
        reader.write_text("#!/bin/sh\nprintf disc")
        reader.chmod(0o700)
        with patch.object(disc, "BASE", self.root), patch.object(dvd_job, "worker") as worker:
            worker.side_effect = lambda ctx, tome: self.assertEqual(tome.read_bytes(), b"disc")
            dvd_job.windows_import(path, str(reader))
            worker.assert_called_once()
            self.assertFalse(worker.call_args.args[1].exists())
            worker.reset_mock()
            reader.write_text("#!/bin/sh\nprintf nope")
            dvd_job.windows_import(path, str(reader))
            worker.assert_not_called()
            self.assertFalse(dvd_job.status()["ready"])
            self.assertIn("Unexpected DVD", dvd_job.status()["error"])

    def test_exact_extent(self):
        src = BytesIO(b"disctail")
        messages = []
        dest = self.root / "tome"
        disc.receive(src, dest, messages.append)
        self.assertEqual(dest.read_bytes(), b"disc")
        self.assertEqual(src.read(), b"tail")
        self.assertTrue(messages[-1].endswith("100%"))

    def test_bad_disc(self):
        for data in (b"bad!", b"di"):
            with self.assertRaises(ValueError):
                disc.receive(BytesIO(data), self.root / str(len(data)), print)

    def test_published_only_after_verified_repack(self):
        def fake_extract(src, dest):
            (dest / "partial").write_bytes(b"unfinished")
            raise ValueError("failed")
        with patch.object(disc, "BASE", self.root), patch.object(disc, "ROOT", self.root), \
                patch.object(disc, "extract", fake_extract), patch("subprocess.run") as run:
            with self.assertRaises(ValueError):
                disc.build(self.root / "disc")
            self.assertFalse((self.root / "game").exists())
            run.assert_not_called()

    def test_validated_cache_selects_build(self):
        with patch.object(disc, "BASE", self.root), patch.object(disc, "ROOT", self.root), \
                patch.object(disc, "game_hash", return_value=disc.GAME_SHA), \
                patch.object(disc, "verify_release") as verify, patch("subprocess.run") as run:
            (self.root / "game").mkdir()
            disc.build(self.root / "disc")
            self.assertIn("--dvd-build", run.call_args.args[0])
            verify.assert_called_once_with(self.root / "release")


if __name__ == "__main__":
    unittest.main()
