#!/usr/bin/env python3
"""File-completion checks for the local RetroArch screenshot bridge."""
import struct
import tempfile
import threading
import time
import unittest
import zlib
from pathlib import Path

import nci


def chunk(kind: bytes, payload: bytes) -> bytes:
    return struct.pack('>I', len(payload)) + kind + payload + struct.pack('>I', zlib.crc32(kind + payload))


def png() -> bytes:
    header = struct.pack('>IIBBBBB', 1, 1, 8, 2, 0, 0, 0)
    pixels = zlib.compress(b'\x00\x00\x00\x00')
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', header) + chunk(b'IDAT', pixels) + chunk(b'IEND', b'')


def signature(path: Path) -> tuple[int, int]:
    stat = path.stat()
    return stat.st_mtime_ns, stat.st_size


class ScreenshotTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self.tmp.name)
    def tearDown(self):
        self.tmp.cleanup()

    def test_partial_and_corrupt_png_are_not_complete(self):
        path = self.dir/'frame.png'; data = png()
        path.write_bytes(data[:-8])
        self.assertFalse(nci.image_write_complete(path, signature(path)))
        damaged = bytearray(data); damaged[30] ^= 1
        path.write_bytes(damaged)
        self.assertFalse(nci.image_write_complete(path, signature(path)))
        path.write_bytes(data)
        self.assertTrue(nci.image_write_complete(path, signature(path)))
        self.assertFalse(nci.image_write_complete(path, (0, len(data))))

    def test_jpeg_and_bmp_completion(self):
        jpg = self.dir/'frame.jpg'; jpg.write_bytes(b'\xff\xd8abc')
        self.assertFalse(nci.image_write_complete(jpg, signature(jpg)))
        jpg.write_bytes(b'\xff\xd8abc\xff\xd9')
        self.assertTrue(nci.image_write_complete(jpg, signature(jpg)))
        bmp = self.dir/'frame.bmp'; bmp.write_bytes(b'BM' + struct.pack('<I', 20) + bytes(8))
        self.assertFalse(nci.image_write_complete(bmp, signature(bmp)))
        bmp.write_bytes(b'BM' + struct.pack('<I', 14) + bytes(8))
        self.assertTrue(nci.image_write_complete(bmp, signature(bmp)))

    def test_capture_waits_until_png_is_fully_written(self):
        path = self.dir/'frame.png'; data = png()
        partial = threading.Event(); finish = threading.Event(); result = []
        class Client:
            def send_only(self, command):
                self.command = command
                def write():
                    with path.open('wb') as stream:
                        stream.write(data[:-12]); stream.flush(); partial.set()
                        if not finish.wait(2): return
                        stream.write(data[-12:]); stream.flush()
                threading.Thread(target=write, daemon=True).start()
        client = Client()
        def capture():
            try: result.append(nci.capture_screenshot(client, self.dir, 3))
            except Exception as exc: result.append(exc)
        thread=threading.Thread(target=capture); thread.start()
        self.assertTrue(partial.wait(1))
        time.sleep(0.15)
        self.assertEqual(result, [], 'partial file must not be returned')
        finish.set(); thread.join(2)
        self.assertFalse(thread.is_alive())
        self.assertEqual(client.command, 'SCREENSHOT')
        self.assertEqual(result[0]['image_path'], str(path.resolve()))
        self.assertEqual(path.read_bytes(), data)

    def test_incomplete_file_times_out(self):
        path = self.dir/'frame.png'
        class Client:
            def send_only(self, command): path.write_bytes(png()[:-12])
        with self.assertRaisesRegex(RuntimeError, 'complete screenshot'):
            nci.capture_screenshot(Client(), self.dir, 0.15)

if __name__ == '__main__':
    unittest.main()
