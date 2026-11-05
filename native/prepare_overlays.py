"""Wrap MWo3 overlays in analysis-only ELF containers without changing their bytes.

The main loader copies the complete MWo3 image and clears header[0x14] BSS bytes.
The header end fields equal load_base + file_size on every supplied overlay.
"""
import hashlib
import json
from pathlib import Path
import struct

ROOT = Path(__file__).resolve().parents[1]


def wrap(data):
    if len(data) < 128 or data[:4] != b'MWo3':
        raise ValueError('Not a supported MWo3 image')
    magic, module_id, base, code_size, data_size, bss_size, data_end, bss_start = struct.unpack_from('<8I', data)
    if 64 + code_size + data_size != len(data) or data_end != base + len(data) or bss_start != data_end:
        raise ValueError('MWo3 layout does not match the observed loader')
    if base + len(data) + bss_size > 32 * 1024 * 1024 or code_size < 64:
        raise ValueError('Overlay outside guest RAM')
    payload_offset = 0x1000
    names = b'\0.header\0.text\0.data\0.bss\0.shstrtab\0'
    strings_offset = payload_offset + len(data)
    sections_offset = (strings_offset + len(names) + 3) & ~3
    result = bytearray(sections_offset + 6 * 40)
    result[:16] = b'\x7fELF\x01\x01\x01' + b'\0' * 9
    struct.pack_into('<HHIIIIIHHHHHH', result, 16, 2, 8, 1, base + 128, 52,
                     sections_offset, 0x20924000, 52, 32, 1, 40, 6, 5)
    struct.pack_into('<8I', result, 52, 1, payload_offset, base, base, len(data), len(data) + bss_size, 7, 128)
    result[payload_offset:payload_offset + len(data)] = data
    result[strings_offset:strings_offset + len(names)] = names
    rows = [
        ('.header', 1, 2, base, payload_offset, 64, 16),
        ('.text', 1, 6, base + 64, payload_offset + 64, code_size, 16),
        ('.data', 1, 3, base + 64 + code_size, payload_offset + 64 + code_size, data_size, 16),
        ('.bss', 8, 3, base + len(data), strings_offset, bss_size, 16),
        ('.shstrtab', 3, 0, 0, strings_offset, len(names), 1),
    ]
    for index, (name, kind, flags, address, offset, size, alignment) in enumerate(rows, 1):
        struct.pack_into('<10I', result, sections_offset + index * 40,
                         names.index(name.encode()), kind, flags, address, offset, size, 0, 0, alignment, 0)
    assert result[payload_offset:payload_offset + len(data)] == data
    return result, dict(module_id=module_id, base=base, code_size=code_size,
                        data_size=data_size, bss_size=bss_size, end=data_end)


def build():
    out = ROOT / 'native/analysis/overlays'
    out.mkdir(parents=True, exist_ok=True)
    rows = []
    for source in sorted((ROOT / 'work/original/OVL').glob('*.BIN')):
        data = source.read_bytes()
        image, info = wrap(data)
        target = out / (source.stem + '.elf')
        target.write_bytes(image)
        info.update(source=source.name, source_sha256=hashlib.sha256(data).hexdigest(),
                    analysis_elf=str(target), original_size=len(data))
        rows.append(info)
    (ROOT / 'reports/overlay_layout.json').write_text(json.dumps(rows, indent=2), encoding='utf-8')
    print(f'{len(rows)} overlays wrapped; original payloads unchanged')
    return rows


if __name__ == '__main__':
    build()
