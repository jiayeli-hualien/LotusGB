"""Run with python3 docs/test_generate.py."""
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = Path(__file__).resolve().parent


class SiteTest(unittest.TestCase):
    def test_verified_pairings(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for name in ("generate.py", "template-zh.html", "template-en.html"):
                shutil.copy(HERE / name, root)
            data = json.loads((HERE / "data.json").read_text(encoding="utf-8"))
            rows = data["verified"]
            pages = ("index.html", "en/index.html")

            def generate(entries):
                (root / "data.json").write_text(json.dumps(dict(data, verified=entries)))
                return subprocess.run([sys.executable, str(root / "generate.py")],
                                      capture_output=True, text=True)

            result = generate(rows)
            self.assertEqual(result.returncode, 0, result.stderr)
            for page in pages:
                self.assertEqual((root / page).read_bytes(), (HERE / page).read_bytes())
                (root / page).write_bytes(b"unchanged")

            for invalid in (rows[1:], rows + rows[:1],
                            [dict(rows[0], platform="GBA"), *rows[1:]],
                            [*rows[:-1], dict(rows[-1], status="fail")]):
                with self.subTest(entries=invalid):
                    result = generate(invalid)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn("verified", result.stderr)
                    for page in pages:
                        self.assertEqual((root / page).read_bytes(), b"unchanged")


if __name__ == "__main__":
    unittest.main()
