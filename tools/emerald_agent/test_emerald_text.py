import unittest
from unittest.mock import patch
import emerald_text as t

class TextTests(unittest.TestCase):
    def test_text_and_page_breaks(self):
        self.assertEqual(t.decode(bytes([0xBB,0xD6,0xFA,0xBD,0xFE,0xBE,0xFF]))['pages'],['Ab','C\nD'])
    def test_unknown_control_and_unterminated_stop(self):
        with self.assertRaisesRegex(ValueError,'unsupported'):t.decode(bytes([0xFC,0x01,0xFF]))
        with self.assertRaisesRegex(ValueError,'terminator'):t.decode(bytes([0xBB]))
    def test_unstable_buffer_retries_then_accepts(self):
        with patch.object(t,'read_core_memory',side_effect=[b'a',b'b',b'c',b'c']):
            self.assertEqual(t.read_stable(None),b'c')
    def test_unstable_buffer_stops(self):
        with patch.object(t,'read_core_memory',side_effect=[b'a',b'b']*3):
            with self.assertRaises(t.MemoryReadError):t.read_stable(None)

if __name__=='__main__':unittest.main()
