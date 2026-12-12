"""Check the retail file boundary with synthetic game data."""
import hashlib
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "eutherport"))
import from_game as recipe


class SourceTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.game = Path(tmp.name)
        self.names = (recipe.HERE / "retail-files.txt").read_text().splitlines()
        for name in self.names + ["Users/save", "Temp/log", "Maps/Melee/Other.SC2Map"]:
            src = self.game / name.lower()
            src.parent.mkdir(parents=True, exist_ok=True)
            src.write_bytes(b"fixture")
        pins = dict.fromkeys(recipe.INPUTS, hashlib.sha256(b"fixture").hexdigest())
        mock = patch.object(recipe, "INPUTS", pins)
        mock.start()
        self.addCleanup(mock.stop)

    def test_only_selected_files(self):
        self.assertEqual(set(recipe.inputs(self.game, None)), set(self.names))
        maps = self.game / "maps/melee"
        with self.assertRaises(ValueError):
            recipe.inputs(self.game, maps)
        for name in recipe.MAPS:
            (maps / (name + ".SC2Map")).write_bytes(b"map")
        self.assertEqual(len(recipe.inputs(self.game, maps)), len(self.names) + 4)

    def test_wrong_version(self):
        (self.game / recipe.EXE.lower()).write_bytes(b"other")
        with self.assertRaisesRegex(ValueError, "SHA-256"):
            recipe.inputs(self.game, None)

    def test_ambiguous_or_linked(self):
        duplicate = self.game / "Versions"
        duplicate.mkdir()
        with self.assertRaises(ValueError):
            recipe.inputs(self.game, None)
        duplicate.rmdir()
        exe = self.game / recipe.EXE.lower()
        exe.unlink()
        exe.symlink_to(self.game / "users/save")
        with self.assertRaises(ValueError):
            recipe.inputs(self.game, None)


if __name__ == "__main__":
    unittest.main()
