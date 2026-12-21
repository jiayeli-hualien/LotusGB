import unittest

from ci_matrix import suites


class Scope(unittest.TestCase):
    def test_paths(self):
        for path, expected in [
            ("docs/design.md", ["docs"]),
            ("src/gba/gba_system.cpp", ["gba"]),
            ("src/unit_test/gba_bios_sqrt_test.cpp", ["gba"]),
            ("src/unit_test/cpu_cycle_test.cpp", ["gb"]),
            ("src/lib/dmg_apu.cpp", ["gb", "gba"]),
            ("src/libretro/include/libretro.h", ["gb", "gba"]),
            ("Makefile", ["gb", "gba"]),
        ]:
            with self.subTest(path=path):
                self.assertEqual(suites(["README.md", path]), expected)
        self.assertEqual(suites(["src/gba/x", "src/unit_test/x"]), ["gb", "gba"])


if __name__ == "__main__":
    unittest.main()
