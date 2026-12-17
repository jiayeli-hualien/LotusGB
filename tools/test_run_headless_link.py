import unittest

from run_headless_link import Link


class FakeWorker:
    """Synthetic worker whose memory byte changes after a set frame count."""

    def __init__(self, match_frame=None):
        self.frames = 0
        self.match_frame = match_frame
        self.pending_reply = None

    def send(self, command):
        if command.startswith(("step ", "press ")):
            self.frames += 1
        elif command.startswith("READ_CORE_MEMORY "):
            _, address, _count = command.split()
            value = 0x01 if (self.match_frame is not None
                             and self.frames >= self.match_frame) else 0x00
            self.pending_reply = f"READ_CORE_MEMORY {address} {value:02X}"

    def receive(self, prefix):
        if prefix.startswith("READ_CORE_MEMORY "):
            return self.pending_reply, []
        return prefix, []


class WaitMemoryTest(unittest.TestCase):
    def make_link(self, match_frame=None):
        workers = [FakeWorker(match_frame), FakeWorker()]
        return Link(workers, delay_frames=0, trace=False), workers

    def assert_equal_frames(self, workers):
        self.assertEqual(workers[0].frames, workers[1].frames)

    def test_small_max_frames_without_poll_frames(self):
        for max_frames in (1, 5, 9):
            with self.subTest(max_frames=max_frames):
                link, workers = self.make_link(match_frame=max_frames)
                waited = link.wait_memory(0, 0xC000, b"\x01", max_frames)
                self.assertEqual(waited, max_frames)
                self.assert_equal_frames(workers)

    def test_already_matching_waits_zero_frames(self):
        link, workers = self.make_link(match_frame=0)
        waited = link.wait_memory(0, 0xC000, b"\x01", 5)
        self.assertEqual(waited, 0)
        self.assertEqual([worker.frames for worker in workers], [0, 0])

    def test_delayed_arrival_matches(self):
        link, workers = self.make_link(match_frame=5)
        waited = link.wait_memory(0, 0xC000, b"\x01", 20, poll_frames=2)
        self.assertEqual(waited, 6)
        self.assert_equal_frames(workers)

    def test_match_exactly_at_last_frame(self):
        link, workers = self.make_link(match_frame=5)
        waited = link.wait_memory(0, 0xC000, b"\x01", 5, poll_frames=5)
        self.assertEqual(waited, 5)
        self.assert_equal_frames(workers)

    def test_timeout_reports_last_bytes_seen(self):
        link, workers = self.make_link(match_frame=None)
        with self.assertRaises(RuntimeError) as caught:
            link.wait_memory(0, 0xC000, b"\x01", 5)
        self.assertIn("timed out after 5 frames", str(caught.exception))
        self.assertIn("last saw 00", str(caught.exception))
        self.assert_equal_frames(workers)

    def test_explicit_illegal_poll_frames_rejected(self):
        for poll_frames in (0, -1, 11):
            with self.subTest(poll_frames=poll_frames):
                link, workers = self.make_link(match_frame=0)
                with self.assertRaises(ValueError):
                    link.wait_memory(0, 0xC000, b"\x01", 10,
                                     poll_frames=poll_frames)
                self.assertEqual([worker.frames for worker in workers], [0, 0])


if __name__ == "__main__":
    unittest.main()
