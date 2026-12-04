import struct
import unittest
from unittest.mock import patch
import emerald_map as m
import emerald_player as p

class PositionTests(unittest.TestCase):
    def test_position_stable_and_pointer_change_rejected(self):
        addr=m.EWRAM_BASE+0x5000
        ptr=struct.pack('<III',addr,addr-0xFAC,addr+0x3E08)
        header=bytearray(0x34);struct.pack_into('<hhbb',header,0,5,8,25,25);struct.pack_into('<H',header,0x32,222)
        with patch.object(m,'read_core_memory',side_effect=[ptr,bytes(header),ptr,bytes(header),ptr]):
            result=p.read_position(None)
        self.assertEqual(result['position'],{'x':5,'y':8})
        changed=struct.pack('<III',addr+4,addr-0xFA8,addr+0x3E0C)
        with patch.object(m,'read_core_memory',side_effect=[ptr,bytes(header),changed]*3):
            with self.assertRaises(m.MemoryReadError):p.read_position(None)

if __name__=='__main__':unittest.main()
