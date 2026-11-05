import random
import struct
import unittest
from digtool import compress, decompress, repack, entries
from main_font import address4, address32, indices_to_upload, upload_to_indices
from main_patch import encode, replace_resources
from dig_inspect import resources


class MainPatchTests(unittest.TestCase):
    def test_compressor_literal_dictionary_overlap_and_bit_boundaries(self):
        generator = random.Random(62643)
        for data in [b'A', bytes(range(256)), b'ABABABAB' * 100, b'\0' * 2048,
                     generator.randbytes(40000), b'abcdefgh\0' * 10000]:
            self.assertEqual(decompress(compress(data), len(data)), data)

    def test_gs_layout_permutations_and_exact_roundtrip(self):
        self.assertEqual(len({address4(x, y) for y in range(256) for x in range(256)}), 65536)
        self.assertEqual(len({address32(x, y) for y in range(64) for x in range(128)}), 8192)
        data = random.Random(165).randbytes(32768)
        self.assertEqual(indices_to_upload(upload_to_indices(data)), data)

    def test_repack_preserves_unchanged_blocks(self):
        source = bytearray(6144)
        struct.pack_into('<4I', source, 0, 1, 1, 1, 0)
        struct.pack_into('<4I', source, 16, 2, 1, 1, 0)
        source[2048:4096] = b'A' * 2048
        source[4096:] = b'B' * 2048
        patched = repack(bytes(source), 1, {0: b'C' * 4096})
        rows = entries(patched, 1)
        self.assertEqual(decompress(patched[rows[0]['sector'] * 2048:], 4096), b'C' * 4096)
        self.assertEqual(patched[rows[1]['sector'] * 2048:][:2048], b'B' * 2048)
        self.assertEqual(repack(bytes(source), 1, {}), source)
        with self.assertRaises(ValueError):
            repack(bytes(source), 1, {9: b'test'})

    def test_resource_expansion_and_controls(self):
        source = struct.pack('<8I', 10, 4, 32, 0, 11, 4, 48, 7) + b'abcd' + bytes(12) + b'efgh'
        output = replace_resources(source, 2, {10: b'longer replacement'})
        second = resources(output, 2)[1]
        self.assertEqual(output[second['offset']:second['offset'] + second['size']], b'efgh')
        self.assertEqual(encode('Ñ<8100:00EF><8001>í<END>', {'Ñ': 450, 'í': 451}),
                         [450, 0x8100, 239, 0x8001, 451, 0x8000])
        with self.assertRaises(ValueError):
            encode('á', {})


if __name__ == '__main__':
    unittest.main()
