import unittest

from ci_matrix import needs_platform, sanitizer_suites, suites


class Scope(unittest.TestCase):
    def test_platforms(self):
        for path in ("Makefile", "src/lib/Makefile", "src/core_version.mk",
                     ".github/workflows/ci.yml", "tools/generate_decode_tables.py",
                     "src/libretro/include/libretro.h", "src/gba/gba_cartridge_rtc.cpp",
                     "src/gba_libretro/libretro_gba_core.cpp", "tools/verify_core_binary.py",
                     "tests/roms/gb-pong/gb-pong.gb", "src/platform/windows.cpp"):
            self.assertTrue(needs_platform(path), path)
        for path in ("docs/testing.md", "src/gba/gba_system.cpp", "src/lib/GBCPU.cpp",
                     "src/gba_libretro/gba_video_test.cpp", "src/libretro/libretro_core_test.cpp"):
            self.assertFalse(needs_platform(path), path)

    def test_sanitizers(self):
        gb = ["gb", "gb-pair-dmg", "gb-pair-cgb", "gb-pair-long"]
        self.assertEqual(sanitizer_suites(["docs"]), [])
        self.assertEqual(sanitizer_suites(["gb"]), gb)
        self.assertEqual(sanitizer_suites(["gba"]), ["gba"])
        self.assertEqual(sanitizer_suites(["gb", "gba"]), gb + ["gba"])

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
