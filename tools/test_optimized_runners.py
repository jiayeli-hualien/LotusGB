"""A failed runner must fail the test even when Python strips assert."""

from pathlib import Path
import subprocess
import sys
import unittest


class OptimizedRunnerTests(unittest.TestCase):
    def test_failed_runner(self):
        runner = Path("/usr/bin/false")
        for script, extra in (
            ("test_ppu_frame_runner.py", []),
            ("test_rom_runner_snapshot.py", ["--core", str(runner)]),
        ):
            with self.subTest(script=script):
                result = subprocess.run(
                    [sys.executable, "-O", str(Path(__file__).with_name(script)),
                     "--runner", str(runner), *extra],
                    capture_output=True, text=True, timeout=15,
                )
                self.assertNotEqual(result.returncode, 0, result.stdout)
                # A missing executable or an argument error must not count.
                self.assertIn("AssertionError", result.stderr, result.stderr)


if __name__ == "__main__":
    unittest.main()
