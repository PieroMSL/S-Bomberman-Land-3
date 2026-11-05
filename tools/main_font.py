"""Offline main-engine font atlas conversion, using the runtime's GS address layout.

Font images upload as 128x64 PSMCT32, then are sampled as 256x256 PSMT4.
No GPU or window is used. This is distinct from the MFFN battle-engine fonts.
"""
from __future__ import annotations
import argparse
import struct
import math
from pathlib import Path

BLOCK32 = ((0,1,4,5,16,17,20,21),(2,3,6,7,18,19,22,23),
           (8,9,12,13,24,25,28,29),(10,11,14,15,26,27,30,31))
BLOCK4 = ((0,2,8,10),(1,3,9,11),(4,6,12,14),(5,7,13,15),
          (16,18,24,26),(17,19,25,27),(20,22,28,30),(21,23,29,31))


def address32(x, y):
    column = ((x & 1) | ((x & 2) << 1) | ((x & 4) << 1) |
              ((y & 1) << 1) | ((y & 2) << 3) | ((y & 4) << 3))
    return ((y >> 5) * 2 + (x >> 6)) * 8192 + BLOCK32[y >> 3 & 3][x >> 3 & 7] * 256 + column * 4


def address4(x, y):
    column = (((x & 1) << 3) ^ ((x & 2) << 4) ^ ((x & 4) << 4) ^
              ((x & 8) >> 2) ^ ((x & 16) >> 2) ^ ((y & 1) << 4) ^
              ((y & 2) * 65 // 2) ^ ((y & 4) * 48) ^ ((y & 8) << 5))
    return ((y >> 7) * 2 + (x >> 7)) * 16384 + BLOCK4[y >> 4 & 7][x >> 5 & 3] * 512 + column


def upload_to_indices(raw, width=128, height=64):
    if len(raw) != width * height * 4 or not 0 < width <= 128 or not 0 < height <= 64:
        raise ValueError('invalid font upload dimensions or byte count')
    vram = bytearray(32768)
    for y in range(height):
        for x in range(width):
            source, destination = (y * width + x) * 4, address32(x, y)
            vram[destination:destination + 4] = raw[source:source + 4]
    pixels = bytearray(65536)
    for y in range(256):
        for x in range(256):
            nibble = address4(x, y)
            pixels[y * 256 + x] = vram[nibble >> 1] >> ((nibble & 1) * 4) & 15
    return bytes(pixels)


def indices_to_upload(pixels):
    if len(pixels) != 65536 or any(value > 15 for value in pixels):
        raise ValueError('font page needs 256x256 4-bit palette indices')
    vram = bytearray(32768)
    for y in range(256):
        for x in range(256):
            nibble = address4(x, y)
            vram[nibble >> 1] |= pixels[y * 256 + x] << ((nibble & 1) * 4)
    raw = bytearray(32768)
    for y in range(64):
        for x in range(128):
            source, destination = address32(x, y), (y * 128 + x) * 4
            raw[destination:destination + 4] = vram[source:source + 4]
    return bytes(raw)


def texture_pages(data):
    if len(data) < 16:
        raise ValueError('truncated texture')
    sprites, images = struct.unpack_from('<2I', data)
    if not 0 < sprites <= 64 or not 0 < images <= 128:
        raise ValueError('unsupported texture counts')
    image_base = 16 + sprites * 100
    if image_base + images * 16 > len(data):
        raise ValueError('texture descriptors outside resource')
    pages, palettes = [], []
    for i in range(images):
        descriptor = image_base + i * 16
        mode, offset, width, height, _ = struct.unpack_from('<IIHHI', data, descriptor)
        offset += descriptor
        size = width * height * 4
        if mode != 0 or offset < image_base + images * 16 or offset + size > len(data):
            raise ValueError('unsupported font upload descriptor')
        if 0 < width <= 128 and width % 8 == 0 and height in (8, 16, 32, 64):
            pages.append(dict(offset=offset, size=size, width=width, height=height))
        elif (width, height) == (8, 2):
            palettes.append(dict(offset=offset, size=size))
        else:
            raise ValueError(f'unsupported font upload dimensions {width}x{height}')
    if len(pages) != sprites or len(palettes) != 1:
        raise ValueError('unexpected font image/palette arrangement')
    return pages, palettes[0]


def rebuild_texture(data, pages):
    """Extend a proven font texture; retain every original upload and palette byte."""
    original_pages, palette = texture_pages(data)
    sprites, images = struct.unpack_from('<2I', data)
    if len(pages) < sprites or any(len(page) != 65536 for page in pages):
        raise ValueError('font texture cannot lose pages')
    image_base = 16 + sprites * 100
    image_records = []
    for index in range(images):
        descriptor = image_base + index * 16
        record = bytearray(data[descriptor:descriptor + 16])
        offset = descriptor + struct.unpack_from('<I', record, 4)[0]
        width, height = struct.unpack_from('<HH', record, 8)
        image_records.append([record, data[offset:offset + width * height * 4]])
    for index, page in enumerate(original_pages):
        record_index = next(i for i in range(images)
                            if image_base + i * 16 + struct.unpack_from('<I', image_records[i][0], 4)[0] == page['offset'])
        image_records[record_index][1] = indices_to_upload(pages[index])
        struct.pack_into('<HH', image_records[record_index][0], 8, 128, 64)
        struct.pack_into('<I', image_records[record_index][0], 12, 128)
    # The former last partial page now has full height.
    render = [data[16:96] for _ in range(sprites)]
    uv_base = 16 + sprites * 80
    uv = [bytearray(data[uv_base + i * 20:uv_base + (i + 1) * 20]) for i in range(sprites)]
    full_width, full_height = struct.unpack_from('<HH', uv[0], 16)
    for descriptor in uv:
        struct.pack_into('<HH', descriptor, 16, full_width, full_height)
    for index in range(sprites, len(pages)):
        render.append(render[0])
        descriptor = bytearray(uv[0])
        struct.pack_into('<H', descriptor, 0, len(image_records))
        uv.append(descriptor)
        record = bytearray(image_records[0][0])
        image_records.append([record, indices_to_upload(pages[index])])
    header = bytearray(data[:16])
    struct.pack_into('<2I', header, 0, len(pages), len(image_records))
    header.extend(b''.join(render))
    header.extend(b''.join(uv))
    new_image_base = len(header)
    header.extend(bytes(16 * len(image_records)))
    header.extend(bytes(-len(header) % 128))
    for index, (record, payload) in enumerate(image_records):
        descriptor = new_image_base + index * 16
        struct.pack_into('<I', record, 4, len(header) - descriptor)
        header[descriptor:descriptor + 16] = record
        header.extend(payload)
    texture_pages(header)
    return bytes(header)


LATIN = ''.join(chr(code) for code in range(32, 127)) + '¡¿ÁÉÍÓÚÜÑáéíóúüñ'


def extend_font(font_data, texture_data, typeface):
    """Append Latin glyphs; preserve Japanese indices and every control-map record."""
    from PIL import Image, ImageDraw, ImageFont
    from main_messages import font_map
    glyphs, info = font_map(font_data)
    count = info['count']
    columns, rows = info['atlas_width'] // info['width'], info['atlas_height'] // info['height']
    capacity = columns * rows
    pages, _ = texture_pages(texture_data)
    if len(pages) != math.ceil(count / capacity):
        raise ValueError('font and texture page counts disagree')
    pixels = [bytearray(upload_to_indices(texture_data[p['offset']:p['offset'] + p['size']], p['width'], p['height'])) for p in pages]
    mapping = {}
    records = bytearray(font_data[16:16 + count * 8])
    face = ImageFont.truetype(str(typeface), info['height'] - 4)
    baseline = -min(face.getbbox(character, anchor='ls')[1] for character in LATIN)
    private_code = 0xF040
    existing_codes = {font_data[18 + i * 8:20 + i * 8] for i in range(count)}
    for character in LATIN:
        index = count + len(mapping)
        page, cell = divmod(index, capacity)
        while page >= len(pixels):
            pixels.append(bytearray(65536))
        x, y = (cell % columns) * info['width'], (cell // columns) * info['height']
        image = Image.new('L', (info['width'], info['height']))
        draw = ImageDraw.Draw(image)
        box = face.getbbox(character, anchor='ls')
        draw.text((1 - min(0, box[0]), baseline), character, fill=255, font=face, anchor='ls')
        # Never silently clip an accent or descender.
        if box[2] - min(0, box[0]) + 1 > info['width'] or baseline + box[1] < 0 or baseline + box[3] > info['height']:
            raise ValueError(f'glyph exceeds font cell: {character!r}')
        for cy in range(info['height']):
            for cx in range(info['width']):
                pixels[page][(y + cy) * 256 + x + cx] = (image.getpixel((cx, cy)) + 8) // 17
        try:
            code = character.encode('cp932').rjust(2, b'\0')
        except UnicodeEncodeError:
            while private_code.to_bytes(2, 'big') in existing_codes:
                private_code += 1
            code = private_code.to_bytes(2, 'big')
            private_code += 1
        existing_codes.add(code)
        advance = max(1, min(info['width'], math.ceil(face.getlength(character)) + 1))
        records.extend(struct.pack('<H', index) + code + struct.pack('<I', advance))
        mapping[character] = index
    header = bytearray(font_data[:16])
    struct.pack_into('<H', header, 4, count + len(mapping))
    output_font = bytes(header + records + font_data[16 + count * 8:])
    output_texture = rebuild_texture(texture_data, pixels)
    font_map(output_font)
    return output_font, output_texture, mapping


def export(texture, destination):
    from PIL import Image
    data = texture.read_bytes()
    pages, _ = texture_pages(data)
    canvas = Image.new('L', (256 * len(pages), 256))
    for index, page in enumerate(pages):
        raw = data[page['offset']:page['offset'] + page['size']]
        pixels = upload_to_indices(raw, page['width'], page['height'])
        image = Image.frombytes('L', (256, 256), bytes(value * 17 for value in pixels))
        canvas.paste(image, (index * 256, 0))
    destination.parent.mkdir(parents=True, exist_ok=True)
    canvas.save(destination)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('texture', type=Path)
    parser.add_argument('destination', type=Path)
    args = parser.parse_args()
    export(args.texture, args.destination)
