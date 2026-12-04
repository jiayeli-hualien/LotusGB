import struct
import unittest
from types import SimpleNamespace
from unittest.mock import patch
import emerald_map as m

class SaveBlockTests(unittest.TestCase):
    def setUp(self):
        self.data = bytearray(m.EWRAM_SIZE)
        self.maps = [[{'layout_id': 1, 'layout_width': 20, 'layout_height': 20}]]
        self.pointers = [(0x10, m.EWRAM_BASE + 0x100), (0x20, m.EWRAM_BASE + 0x5000)]
        for off in (0x100, 0x5000):
            struct.pack_into('<hhbb', self.data, off, 9, 4, 0, 0)
            struct.pack_into('<H', self.data, off + m.SAVE_BLOCK1_MAP_LAYOUT_ID_OFFSET, 1)
    def test_unequal_heuristic_scores_still_reject_multiple_blocks(self):
        actor = SimpleNamespace(is_player=True, x=9, y=4)
        with patch.object(m, 'parse_actors', side_effect=[[actor], []]):
            with self.assertRaisesRegex(m.MemoryReadError, 'multiple SaveBlock1'):
                m.find_save_block(self.data, self.pointers, self.maps)
    def test_diagnostics_lists_distinct_blocks_and_slots(self):
        with patch.object(m, 'parse_actors', return_value=[]):
            rows = m.diagnose_save_blocks(self.data, self.pointers + [self.pointers[0]], self.maps)
        self.assertEqual([r['address'] for r in rows], ['0x02000100', '0x02005000'])
        self.assertEqual(rows[1]['pointer_slots'], ['0x03000020'])

    def test_source_layout_reads_fixed_global_and_validates_pointers(self):
        iwram = bytearray(m.IWRAM_SIZE)
        sb1 = m.EWRAM_BASE + 0x5000
        triple = (sb1, sb1 - 0xFAC, sb1 + 0x3E08)
        expected_slot = m.BPEE_RETAIL_SAVE_BLOCK1_PTR_SLOT - m.IWRAM_BASE
        struct.pack_into('<III', iwram, expected_slot, *triple)
        with patch.object(m, 'parse_actors', return_value=[]):
            slot, block = m.source_layout_save_block(iwram, self.data, self.maps)
            self.assertEqual((slot, block.offset), (expected_slot, 0x5000))
            struct.pack_into('<III', iwram, expected_slot, sb1, sb1 - 0xFAC, 0)
            with self.assertRaisesRegex(m.MemoryReadError, 'structural checks'):
                m.source_layout_save_block(iwram, self.data, self.maps)

    def test_source_layout_does_not_accept_partial_triple(self):
        with self.assertRaisesRegex(m.MemoryReadError, 'structural checks'):
            m.source_layout_save_block(bytes(m.IWRAM_SIZE), self.data, self.maps)

    def test_multiple_player_arrays_do_not_select_a_stale_facing(self):
        data = bytearray(4096)
        for start in (0, 1024):
            struct.pack_into('<I', data, start, 0x10001)
            data[start + 8] = 255
            struct.pack_into('<hh', data, start + 0x10, 16, 11)
        save = m.SaveBlock(0, 0, 0, 9, 4, 1)
        grid = m.BackupMap(m.EWRAM_BASE, 35, 34, 20, 20, 0)
        actor = SimpleNamespace(is_player=True)
        with patch.object(m, 'parse_actors', return_value=[actor]):
            with self.assertRaisesRegex(m.MemoryReadError, 'multiple player object arrays'):
                m.find_live_object_events(data, save, grid)

    def test_checked_snapshot_retries_after_pointer_change(self):
        slot = m.BPEE_RETAIL_SAVE_BLOCK1_PTR_SLOT - m.IWRAM_BASE
        sb1 = m.EWRAM_BASE + 0x5000
        pointers = struct.pack('<III', sb1, sb1 - 0xFAC, sb1 + 0x3E08)
        changed = struct.pack('<III', sb1 + 4, sb1 - 0xFA8, sb1 + 0x3E0C)
        iwram = bytearray(m.IWRAM_SIZE); iwram[slot:slot+12] = pointers
        header = bytes(self.data[0x5000:0x5034])
        # First snapshot relocates; second stays stable.
        reads = [pointers, header, changed, pointers, header, pointers, header, pointers]
        with patch.object(m, 'read_core_memory', side_effect=reads), patch.object(m, 'read_snapshot', return_value=(iwram, self.data)) as snapshot:
            result = m.read_checked_source_snapshot(None)
        self.assertEqual(result, (iwram, self.data))
        self.assertEqual(snapshot.call_count, 2)

    def test_checked_snapshot_rejects_changing_location(self):
        sb1 = m.EWRAM_BASE + 0x5000
        pointers = struct.pack('<III', sb1, sb1 - 0xFAC, sb1 + 0x3E08)
        slot = m.BPEE_RETAIL_SAVE_BLOCK1_PTR_SLOT - m.IWRAM_BASE
        iwram = bytearray(m.IWRAM_SIZE); iwram[slot:slot+12] = pointers
        before = bytes(self.data[0x5000:0x5034]); after = bytes([before[0] ^ 1]) + before[1:]
        reads = [pointers, before, pointers, after, pointers] * 3
        with patch.object(m, 'read_core_memory', side_effect=reads), patch.object(m, 'read_snapshot', return_value=(iwram, self.data)):
            with self.assertRaisesRegex(m.MemoryReadError, 'changed during snapshot'):
                m.read_checked_source_snapshot(None)

    def test_source_objects_validate_avatar_and_player_position(self):
        data = bytearray(m.EWRAM_SIZE)
        start = m.BPEE_RETAIL_OBJECT_EVENTS - m.EWRAM_BASE
        struct.pack_into('<I', data, start, 0x10001)
        data[start + 8] = 255
        struct.pack_into('<hh', data, start + 0x10, 16, 11)
        struct.pack_into('<H', data, start + 0x18, 2)
        save = m.SaveBlock(0, 0, 0, 9, 4, 1)
        grid = m.BackupMap(m.EWRAM_BASE, 35, 34, 20, 20, 0)
        actors, avatar = m.source_live_object_events(data, save, grid)
        self.assertEqual((actors[0].x, actors[0].y, actors[0].facing), (9, 4, 2))
        self.assertEqual(avatar['object_event_id'], 0)
        struct.pack_into('<h', data, start + 0x10, 18)
        with self.assertRaisesRegex(m.MemoryReadError, 'disagrees'):
            m.source_live_object_events(data, save, grid)

    def test_checked_snapshot_rejects_changing_object_data(self):
        sb1 = m.EWRAM_BASE + 0x5000
        pointers = struct.pack('<III', sb1, sb1 - 0xFAC, sb1 + 0x3E08)
        slot = m.BPEE_RETAIL_SAVE_BLOCK1_PTR_SLOT - m.IWRAM_BASE
        iwram = bytearray(m.IWRAM_SIZE); iwram[slot:slot+12] = pointers
        header = bytes(self.data[0x5000:0x5034])
        length = m.OBJECT_EVENT_COUNT * m.OBJECT_EVENT_SIZE + m.PLAYER_AVATAR_SIZE
        obj = bytes(length); changed = bytes([1]) + obj[1:]
        reads = [pointers, header, obj, pointers, header, changed, pointers] * 3
        with patch.object(m, 'read_core_memory', side_effect=reads), patch.object(m, 'read_snapshot', return_value=(iwram, self.data)):
            with self.assertRaisesRegex(m.MemoryReadError, 'changed during snapshot'):
                m.read_checked_source_snapshot(None, check_objects=True)

if __name__ == '__main__': unittest.main()
