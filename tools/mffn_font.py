"""MFFN0100 font probe: grayscale atlas and fixed-size raw glyph replacement.

Nibble order is selectable and must be checked visually. Does not guess CLUT.
"""
import argparse
import struct
import zlib
from pathlib import Path
from ps2tool import save


def parse(data):
    if data[:8] != b'MFFN0100' or len(data) < 40:
        raise ValueError('Not MFFN0100')
    count = struct.unpack_from('<H', data, 8)[0]
    stride = struct.unpack_from('<H', data, 12)[0]
    width, height = data[14:16]
    table, bitmap = struct.unpack_from('<II', data, 32)
    if data[10] != 4 or width * height != stride * 2 or bitmap != table + count * 2 or bitmap + count * stride != len(data):
        raise ValueError('Unsupported font layout')
    codes = list(struct.unpack_from('>' + str(count) + 'H', data, table))
    return dict(count=count, stride=stride, width=width, height=height, table=table, bitmap=bitmap, codes=codes)


def png_gray(width, height, pixels):
    def chunk(name, data):
        return struct.pack('>I', len(data)) + name + data + struct.pack('>I', zlib.crc32(name + data))
    rows = b''.join(b'\0' + pixels[y * width:(y+1) * width] for y in range(height))
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 0, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(rows)) + chunk(b'IEND', b'')


def atlas(source, out, low_first):
    data = source.read_bytes()
    info = parse(data)
    cellw, cellh = info['width'] + 2, info['height'] + 2
    width, height = cellw * 16, cellh * ((info['count'] + 15) // 16)
    pixels = bytearray(width * height)
    mapping = []
    for index, code in enumerate(info['codes']):
        offset = info['bitmap'] + index * info['stride']
        glyph = data[offset:offset + info['stride']]
        values = []
        for byte in glyph:
            values.extend((byte & 15, byte >> 4) if low_first else (byte >> 4, byte & 15))
        x, y = index % 16 * cellw + 1, index // 16 * cellh + 1
        for gy in range(info['height']):
            for gx in range(info['width']):
                pixels[(y+gy)*width+x+gx] = values[gy*info['width']+gx] * 17
        raw_code = code.to_bytes(2, 'big').lstrip(b'\0') or b'\0'
        try:
            char = raw_code.decode('cp932')
        except UnicodeDecodeError:
            char = None
        mapping.append(dict(index=index, code=hex(code), cp932_candidate=char, bitmap_offset=offset))
    out.parent.mkdir(parents=True, exist_ok=True)
    if out.exists():
        raise ValueError('Atlas exists')
    with out.open('xb') as stream:
        stream.write(png_gray(width, height, pixels))
    save(str(out) + '.json', dict(font=info, low_nibble_first=low_first, glyphs=mapping))
    print(f'{info["count"]} glyphs, {info["width"]}x{info["height"]}, stride {info["stride"]}')


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    sub = p.add_subparsers(dest='command', required=True)
    q = sub.add_parser('atlas'); q.add_argument('source', type=Path); q.add_argument('out', type=Path); q.add_argument('--low-first', action='store_true')
    q = sub.add_parser('replace'); q.add_argument('source', type=Path); q.add_argument('index', type=int); q.add_argument('raw', type=Path); q.add_argument('out', type=Path)
    a = p.parse_args()
    try:
        if a.command == 'atlas':
            atlas(a.source, a.out, a.low_first)
        else:
            data = bytearray(a.source.read_bytes())
            info = parse(data)
            glyph = a.raw.read_bytes()
            if not 0 <= a.index < info['count'] or len(glyph) != info['stride'] or a.out.exists():
                raise ValueError('Invalid index, glyph size or existing output')
            offset = info['bitmap'] + a.index * info['stride']
            data[offset:offset + info['stride']] = glyph
            a.out.parent.mkdir(parents=True, exist_ok=True)
            with a.out.open('xb') as stream:
                stream.write(data)
            print('One raw glyph replaced; table and file size unchanged')
    except (ValueError, OSError, struct.error) as error:
        p.exit(1, str(error) + '\n')
