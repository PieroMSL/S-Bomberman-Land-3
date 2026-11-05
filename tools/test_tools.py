"""Small synthetic tests plus read-only validation of supplied disc artifacts."""
import argparse
import contextlib
import io
import json
from pathlib import Path
import struct
import tempfile
import unittest
from ps2tool import SECTOR, candidates, digest, extract, iso_files, patch, pointer_hits, safe_path
from mrgtool import entries, repack, unpack
from mgc_text import records, encode_target
from mffn_font import parse
from text_patch import build


def directory_record(lba, size, name, flags=0):
    length = 33 + len(name) + (len(name) % 2 == 0)
    data = bytearray(length)
    data[0] = length
    struct.pack_into('<I', data, 2, lba); struct.pack_into('>I', data, 6, lba)
    struct.pack_into('<I', data, 10, size); struct.pack_into('>I', data, 14, size)
    data[25] = flags
    struct.pack_into('<H', data, 28, 1); struct.pack_into('>H', data, 30, 1)
    data[32] = len(name); data[33:33+len(name)] = name
    return data


def fixture(path):
    data = bytearray(24 * SECTOR)
    pvd = memoryview(data)[16 * SECTOR:17 * SECTOR]
    pvd[:7] = b'\x01CD001\x01'; pvd[40:72] = b'TEST'.ljust(32)
    struct.pack_into('<H', pvd, 128, SECTOR); struct.pack_into('>H', pvd, 130, SECTOR)
    root = directory_record(20, SECTOR, b'\0', 2)
    pvd[156:156+len(root)] = root
    data[17*SECTOR:17*SECTOR+7] = b'\xffCD001\x01'
    directory = root + directory_record(20, SECTOR, b'\1', 2) + directory_record(21, 5, b'TEST.BIN;1')
    data[20*SECTOR:20*SECTOR+len(directory)] = directory
    data[21*SECTOR:21*SECTOR+5] = b'hello'
    path.write_bytes(data)


class ToolsTest(unittest.TestCase):
    def test_iso_roundtrip_patch_and_rejections(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp); iso = root/'source.iso'; fixture(iso)
            original = digest(iso)
            args = argparse.Namespace(iso=str(iso), out=str(root/'files'), manifest=str(root/'manifest.json'))
            with contextlib.redirect_stdout(io.StringIO()):
                extract(args)
            self.assertEqual((root/'files/TEST.BIN').read_bytes(), b'hello')
            mods = root/'mods'; mods.mkdir(); (mods/'TEST.BIN').write_bytes(b'world')
            args = argparse.Namespace(iso=str(iso), out=str(root/'patched.iso'), manifest=str(root/'manifest.json'), mods=str(mods))
            with contextlib.redirect_stdout(io.StringIO()):
                patch(args)
            before, after = iso.read_bytes(), (root/'patched.iso').read_bytes()
            self.assertEqual(before[:21*SECTOR], after[:21*SECTOR])
            self.assertEqual(before[21*SECTOR+5:], after[21*SECTOR+5:])
            self.assertEqual(after[21*SECTOR:21*SECTOR+5], b'world')
            self.assertEqual(digest(iso), original)
            (mods/'TEST.BIN').write_bytes(b'too long'); args.out = str(root/'invalid.iso')
            with self.assertRaises(ValueError): patch(args)
            self.assertFalse(Path(args.out).exists())
            corrupt = bytearray(before); corrupt[20*SECTOR+6] ^= 1; (root/'bad.iso').write_bytes(corrupt)
            with self.assertRaises(ValueError): iso_files(root/'bad.iso')
            with self.assertRaises(ValueError): safe_path(root, '../escape')

    def test_text_pointer_and_byte_budget(self):
        text = 'ゲームをはじめます'.encode('cp932')
        data = struct.pack('<I', 16) + b'\0' * 12 + text + b'\0'
        rows = list(candidates(data)); self.assertEqual(rows[0]['offset'], 16)
        hits = list(pointer_hits(data, rows, 'relative'))
        self.assertEqual(hits[0]['pointer_offset'], 0)
        rows = records(b'key\t' + text + b'\\n\r\n')
        row = rows[0]; row['target'] = 'Start!\\n'
        self.assertEqual(len(encode_target(row)), row['size'])
        row['target'] = 'Start!'
        with self.assertRaises(ValueError): encode_target(row)
        row['target'] = 'a' * 100 + '\\n'
        with self.assertRaises(ValueError): encode_target(row)
        row['target'] = 'niño\\n'
        with self.assertRaises(UnicodeEncodeError): encode_target(row)
        translated = build(text + b'\0tail', [dict(offset=0, hex=text.hex(), target='Start!')])
        self.assertTrue(translated.startswith(b'Start!\0'))
        self.assertTrue(translated.endswith(b'\0tail'))
        with self.assertRaises(ValueError): build(b'bad\0', [dict(offset=0, hex=text.hex(), target='Start!')])

    def test_real_containers_fonts_and_message_roundtrip(self):
        root = Path(__file__).resolve().parents[1]/'work/original'
        total = sum(len(entries(p.read_bytes())) for p in root.rglob('*.MRG'))
        self.assertEqual(total, 3152)
        for name in ['DFPOP1W9.18G', 'DFPOP1W9.24G']:
            info = parse((root/name).read_bytes()); self.assertGreater(info['count'], 300)
        data = (root/'MSG.MGC').read_bytes(); result = bytearray(data)
        for row in records(data):
            result[row['offset']:row['offset']+row['size']] = encode_target(row)
        self.assertEqual(data, result)
        with tempfile.TemporaryDirectory() as tmp:
            temp = Path(tmp)
            with contextlib.redirect_stdout(io.StringIO()):
                unpack(root/'FONT.MRG', temp/'font')
                repack(root/'FONT.MRG', temp/'font', temp/'roundtrip.mrg')
            self.assertEqual((temp/'roundtrip.mrg').read_bytes(), (root/'FONT.MRG').read_bytes())


if __name__ == '__main__':
    unittest.main()
