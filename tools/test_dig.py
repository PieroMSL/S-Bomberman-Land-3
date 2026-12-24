import struct
import unittest
from digtool import compress, decompress, entries
from dig_inspect import resources
from main_messages import build_table, decode, message_table, font_map


def tokens(values):
    packed = sum(value << (9 * i) for i, value in enumerate(values))
    return packed.to_bytes((9 * len(values) + 7) // 8 + 1, 'little')


class DigTests(unittest.TestCase):
    def test_font_table_character_codes_and_bounds(self):
        packed = struct.pack('<I6H', 0x10000, 2, 160, 160, 16, 16, 0)
        packed += struct.pack('<H', 0) + b'\x81\x40' + struct.pack('<I', 17)
        packed += struct.pack('<H', 1) + b'\x82\xa0' + struct.pack('<I', 17)
        glyphs, info = font_map(packed)
        self.assertEqual(glyphs, {0: '\u3000', 1: 'あ'})
        self.assertEqual(info['height'], 16)
        with self.assertRaises(ValueError):
            font_map(packed[:-1])

    def test_message_table_round_trip_and_control_arguments(self):
        words = [[13, 0x8001, 0x8000], [0x8100, 239, 25, 0x8000]]
        packed = struct.pack('<3I3H4H', 2, 12, 18, *words[0], *words[1])
        self.assertEqual(build_table(words), packed)
        self.assertEqual([r['words'] for r in message_table(packed)], words)
        # 8100 takes no argument: the disc has it right before the end code, and 8101 before the first letter of a word.
        self.assertEqual(decode(words[1], {239: 'の', 25: 'く'}), ('<8100>のく<END>', 0))
        self.assertEqual(decode([0x8100, 0x8000], {}), ('<8100><END>', 0))
        with self.assertRaises(ValueError):
            message_table(packed[:-2])
        with self.assertRaises(ValueError):
            message_table(packed[:4] + struct.pack('<I', 14) + packed[8:])

    def test_literals_and_context_reference(self):
        self.assertEqual(decompress(tokens([0x141, 0x142, 0x141, 0x142]), 4), b'ABAB')
        # After ABAB, context B's first dictionary entry points to the third byte.
        self.assertEqual(decompress(tokens([0x141, 0x142, 0x141, 0x142, 1]), 6), b'ABABAB')
        with self.assertRaises(ValueError):
            decompress(tokens([0]), 1)
        with self.assertRaises(ValueError):
            decompress(b'\x01', 2)

    def test_compressor_never_uses_unwritten_dictionary_entries(self):
        # The game keeps the dictionary of the previous block, so such a reference decodes to garbage.
        data = bytes(40) + b'abcabcabc' * 9 + bytes(range(256)) + bytes(40)
        self.assertEqual(decompress(compress(data), len(data)), data)
        with self.assertRaisesRegex(ValueError, 'unwritten'):
            decompress(bytes(8), 8)

    def test_outer_index_bounds(self):
        data = bytearray(4096)
        struct.pack_into('<4I', data, 0, 1, 1, 1, 0)
        self.assertEqual(entries(data, 1)[0]['stored_size'], 2048)
        struct.pack_into('<I', data, 0, 2)
        with self.assertRaises(ValueError):
            entries(data, 1)

    def test_resource_bounds(self):
        data = struct.pack('<4I', 123, 4, 16, 0) + b'test'
        self.assertEqual(resources(data, 1)[0]['id'], 123)
        with self.assertRaises(ValueError):
            resources(data[:-1], 1)
        with self.assertRaises(ValueError):
            resources(struct.pack('<4I', 123, 4, 12, 0) + b'test', 1)


if __name__ == '__main__':
    unittest.main()
