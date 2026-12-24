"""Redraw the words that the menus draw as images.

A label is a cell of a sprite map: a box and a list of pieces, each one a rectangle of a texture. The Japanese labels
reuse the same letters in several cells, so the Spanish word is drawn in the texture space those letters took and the
pieces of the cell are pointed at it. Cells that are not translated must look exactly the same afterwards.
"""
from __future__ import annotations
import json
from pathlib import Path
import struct

import numpy as np
from PIL import Image, ImageDraw, ImageFont

from dig_inspect import resources
from main_font import address32

TYPEFACE = Path('C:/Windows/Fonts/comicbd.ttf')
BLOCK8 = [[0, 1, 4, 5, 16, 17, 20, 21], [2, 3, 6, 7, 18, 19, 22, 23],
          [8, 9, 12, 13, 24, 25, 28, 29], [10, 11, 14, 15, 26, 27, 30, 31]]
_HALF = [[0, 4, 16, 20, 32, 36, 48, 52, 2, 6, 18, 22, 34, 38, 50, 54],
         [8, 12, 24, 28, 40, 44, 56, 60, 10, 14, 26, 30, 42, 46, 58, 62],
         [33, 37, 49, 53, 1, 5, 17, 21, 35, 39, 51, 55, 3, 7, 19, 23],
         [41, 45, 57, 61, 9, 13, 25, 29, 43, 47, 59, 63, 11, 15, 27, 31],
         [96, 100, 112, 116, 64, 68, 80, 84, 98, 102, 114, 118, 66, 70, 82, 86],
         [104, 108, 120, 124, 72, 76, 88, 92, 106, 110, 122, 126, 74, 78, 90, 94],
         [65, 69, 81, 85, 97, 101, 113, 117, 67, 71, 83, 87, 99, 103, 115, 119],
         [73, 77, 89, 93, 105, 109, 121, 125, 75, 79, 91, 95, 107, 111, 123, 127]]
COLUMN8 = np.array(_HALF + [[value + 128 for value in row] for row in _HALF])


def upload_map(width, height):
    """For an 8-bit image sent as width x height 32-bit pixels: file position of every pixel of the image."""
    pages = max(1, (width + 63) // 64)
    memory = np.full(pages * ((height + 31) // 32) * 8192, -1, np.int64)
    for y in range(height):
        for x in range(width):
            start = ((y >> 5) * pages + (x >> 6)) * 8192 + address32(x & 63, y & 31)
            memory[start:start + 4] = np.arange(4) + (y * width + x) * 4
    y, x = np.mgrid[0:height * 2, 0:width * 2]
    address = ((y >> 6) * pages + (x >> 7)) * 8192 + np.array(BLOCK8)[y >> 4 & 3, x >> 4 & 7] * 256 + COLUMN8[y & 15, x & 15]
    result = memory[address]
    if (result < 0).any() or len(np.unique(result)) != result.size:
        raise ValueError(f'unsupported 8-bit upload {width}x{height}')
    return result


class Texture:
    def __init__(self, data):
        self.data = bytearray(data)
        self.materials, count = struct.unpack_from('<2I', data)
        base = 16 + self.materials * 100
        self.images = [struct.unpack_from('<IIHH', data, base + 16 * i) for i in range(count)]
        self.images = [(offset + base + 16 * i, width, height) for i, (_, offset, width, height) in enumerate(self.images)]
        self.maps, self.pixels = {}, {}

    def material(self, index):
        values = struct.unpack_from('<5h', self.data, 16 + 80 * self.materials + 20 * index)
        return values[0], values[4]

    def load(self, index):
        """(image number, pixels, palette) of a material, else None.

        An 8-bit image has palette indices as pixels. One without palette has RGBA pixels and None as palette.
        """
        image, palette = self.material(index)
        if palette == -1 and 0 <= image < len(self.images):
            offset, width, height = self.images[image]
            if image not in self.pixels:
                self.maps[image] = None
                raw = np.frombuffer(bytes(self.data[offset:offset + width * height * 4]), np.uint8)
                self.pixels[image] = raw.reshape(height, width, 4).copy()
            return image, self.pixels[image], None
        if not (0 <= image < len(self.images) and 0 <= palette < len(self.images)) or self.images[palette][1:] != (16, 16):
            return None
        offset, width, height = self.images[image]
        if image not in self.pixels:
            self.maps[image] = upload_map(width, height)
            self.pixels[image] = np.frombuffer(bytes(self.data[offset:offset + width * height * 4]), np.uint8)[self.maps[image]].copy()
        start = self.images[palette][0]
        colours = np.frombuffer(bytes(self.data[start:start + 1024]), np.uint8).reshape(256, 4).astype(int)
        order = [(i & ~0x18) | (i & 8) << 1 | (i & 16) >> 1 for i in range(256)]
        colours = colours[order]
        colours[:, 3] = np.minimum(255, colours[:, 3] * 2)
        return image, self.pixels[image], colours

    def save(self):
        for image, pixels in self.pixels.items():
            offset, width, height = self.images[image]
            if self.maps[image] is None:
                self.data[offset:offset + pixels.size] = pixels.tobytes()
                continue
            raw = np.empty(width * height * 4, np.uint8)
            raw[self.maps[image].ravel()] = pixels.ravel()
            self.data[offset:offset + len(raw)] = raw.tobytes()
        return bytes(self.data)


class SpriteMap:
    def __init__(self, data):
        self.data = bytearray(data)
        offsets = [value for value in struct.unpack_from('<7I', data, 16) if value]
        self.cells = [struct.unpack_from('<6h', data, offsets[0] + 4 + 12 * i) for i in range((offsets[1] - offsets[0]) // 12)]
        self.first = offsets[3] + 4

    def pieces(self, cell):
        start, count = self.cells[cell][:2]
        return [struct.unpack_from('<10h', self.data, self.first + 32 * i) for i in range(start, start + count)]

    def set_piece(self, cell, number, values):
        struct.pack_into('<10h', self.data, self.first + 32 * (self.cells[cell][0] + number), *values)


def visible(pixels, colours):
    if colours is not None:
        return colours[pixels].astype(np.uint8)
    result = pixels.astype(int)
    result[..., 3] = np.minimum(255, result[..., 3] * 2)
    return result.astype(np.uint8)


def stored(picture, colours):
    if colours is not None:
        return quantise(picture, colours)
    result = np.clip(np.round(picture), 0, 255)
    result[..., 3] = np.round(result[..., 3] * 128 / 255)
    return result.astype(np.uint8)


class SpriteMaps:
    """Every sprite map of one texture, with (map, cell) as cell name."""
    def __init__(self, data):
        self.maps = {name: SpriteMap(value) for name, value in data.items()}
        self.cells = {(name, i): cell for name, one in self.maps.items() for i, cell in enumerate(one.cells)}

    def pieces(self, cell):
        return self.maps[cell[0]].pieces(cell[1])

    def set_piece(self, cell, number, values):
        self.maps[cell[0]].set_piece(cell[1], number, values)


def draw_cell(texture, sprites, cell):
    _, _, left, top, width, height = sprites.cells[cell]
    canvas = Image.new('RGBA', (max(1, width), max(1, height)))
    for piece in reversed(sprites.pieces(cell)):
        loaded = texture.load(piece[0])
        if loaded is None or piece[6] <= 0 or piece[7] <= 0:
            continue
        _, pixels, colours = loaded
        part = visible(pixels[piece[5]:piece[5] + piece[7], piece[4]:piece[4] + piece[6]], colours)
        if part.size:
            image = Image.fromarray(part, 'RGBA').resize((max(1, piece[8]), max(1, piece[9])))
            canvas.alpha_composite(image, (max(0, piece[2] - left), max(0, piece[3] - top)))
    return canvas


def word(text, original, scale):
    """The Spanish label in the colours of the Japanese one, no larger than its box."""
    old = np.asarray(original).astype(float)
    solid = old[..., 3] > 200
    if not solid.any():
        raise ValueError('empty original label')
    rows = np.where(solid.any(1))[0]
    top, bottom = rows[0], rows[-1] + 1
    light = old[..., :3] @ [.3, .59, .11]
    low, high = np.percentile(light[solid], [15, 65])
    outline = np.median(old[solid & (light <= low)][:, :3], 0)
    bright = solid & (light >= high)
    middle = old[bright][:, :3].mean(0)
    stroke = 0 if high - low < 40 else max(1, round((bottom - top) / 14))
    lines = text.split('|')
    zoom, limit = 4, original.width
    height = max(9, round((bottom - top) * scale))
    each = height // len(lines)
    size = each * zoom * 2
    while True:  # largest letters whose capital height, accents and tails fit
        font = ImageFont.truetype(str(TYPEFACE), size)
        boxes = [font.getbbox(line, stroke_width=stroke * zoom) for line in lines]
        capital = font.getbbox('E')
        if max(b[3] - b[1] for b in boxes) <= each * zoom and capital[3] - capital[1] <= each * zoom * .82:
            break
        size -= 2
    wide = max(b[2] - b[0] for b in boxes)
    ink = Image.new('L', (wide, each * zoom * len(lines)))
    edge = ink.copy()
    for number, (line, box) in enumerate(zip(lines, boxes)):
        where = (-box[0], number * each * zoom + (each * zoom - (box[3] - box[1])) // 2 - box[1])
        ImageDraw.Draw(edge).text(where, line, 255, font=font, stroke_width=stroke * zoom, stroke_fill=255)
        ImageDraw.Draw(ink).text(where, line, 255, font=font)
    width = min(limit, round(wide / zoom))
    if width < wide / zoom * .62:
        raise NoRoom(f'{text!r} does not fit in {limit} pixels')
    ink, edge = (np.asarray(m.resize((width, each * len(lines)), Image.LANCZOS)).astype(float) / 255 for m in (ink, edge))
    result = np.zeros(ink.shape + (4,))
    for y in range(ink.shape[0]):
        source = top + int(y * (bottom - top) / ink.shape[0])
        colour = old[source][bright[source]][:, :3].mean(0) if bright[source].any() else middle
        result[y, :, :3] = outline * (1 - ink[y, :, None]) + colour * ink[y, :, None]
    result[..., 3] = edge * 255
    columns = np.where(solid.any(0))[0]
    return result, min(int(columns[0]), limit - width), int(top) + (bottom - top - ink.shape[0]) // 2


def quantise(picture, colours):
    def weigh(values):
        alpha = values[..., 3:] / 255
        return np.concatenate([values[..., :3] * alpha, values[..., 3:] * 1.5], -1)
    distance = ((weigh(picture)[..., None, :] - weigh(colours.astype(float))) ** 2).sum(-1)
    return distance.argmin(-1).astype(np.uint8)


def fits(free, width, height):
    """First free width x height rectangle as (x, y), or None."""
    if height > free.shape[0] or width > free.shape[1]:
        return None
    total = np.pad(free.astype(int).cumsum(0).cumsum(1), ((1, 0), (1, 0)))
    area = total[height:, width:] - total[:-height, width:] - total[height:, :-width] + total[:-height, :-width]
    found = np.argwhere(area == width * height)
    return (int(found[0][1]), int(found[0][0])) if len(found) else None


def relabel(texture_data, sprite_data, labels, ignored=()):
    """Return the new texture and sprite maps with `labels` ({(map, cell): text}) drawn in place of the originals.

    `ignored` cells show a whole texture and are not drawn by the game as such, so they may change.
    """
    for scale in (1, .94, .88, .82, .76, .7, .64, .58):
        try:
            return _relabel(texture_data, sprite_data, labels, scale, ignored)
        except NoRoom as error:
            last = error
    raise ValueError(f'no texture space: {last}')


class NoRoom(Exception):
    pass


def _relabel(texture_data, sprite_data, labels, scale, ignored):
    texture, sprites = Texture(texture_data), SpriteMaps(sprite_data)
    before = {cell: draw_cell(texture, sprites, cell) for cell in sprites.cells if 0 < sprites.cells[cell][4] < 1024}
    free = {}
    for wanted in (True, False):  # space of the translated labels, minus whatever another cell shows
        for cell in sprites.cells:
            if (cell in labels) != wanted or cell in ignored:
                continue
            for piece in sprites.pieces(cell):
                loaded = texture.load(piece[0])
                if loaded is None:
                    continue
                mask = free.setdefault(loaded[0], np.zeros(loaded[1].shape[:2], bool))
                mask[max(0, piece[5]):piece[5] + piece[7], max(0, piece[4]):piece[4] + piece[6]] = wanted
    drawn = {}
    used_by = {cell: list(dict.fromkeys(p[0] for p in sprites.pieces(cell) if texture.load(p[0]))) for cell in labels}
    for cell, materials in used_by.items():
        for material in materials:
            image, pixels, colours = texture.load(material)
            pixels[free[image]] = 0 if colours is None else int(colours[:, 3].argmin())
    for cell in sorted(labels, key=lambda c: -before[c].width):
        picture, dx, dy = word(labels[cell], before[cell], scale)
        _, count, left, top, _, _ = sprites.cells[cell]
        key = (labels[cell], picture.shape, tuple(used_by[cell]))
        chunks = drawn.get(key)
        if chunks is None or len(chunks) > count:
            chunks, done = [], 0
            height, width = picture.shape[:2]
            while done < width:
                best = None
                for material in used_by[cell]:
                    image, pixels, _ = texture.load(material)
                    low, high = 0, width - done
                    while low < high:
                        middle = (low + high + 1) // 2
                        low, high = (middle, high) if fits(free[image], middle, height) else (low, middle - 1)
                    if low and (best is None or low > best[0]):
                        best = (low, material, fits(free[image], low, height))
                if best is None or (best[0] < 6 and best[0] < width - done) or len(chunks) == count:
                    raise NoRoom(labels[cell])
                size, material, (x, y) = best
                image, pixels, colours = texture.load(material)
                pixels[y:y + height, x:x + size] = stored(picture[:, done:done + size], colours)
                free[image][y:y + height, x:x + size] = False
                chunks.append((material, done, x, y, size, height))
                done += size
            drawn[key] = chunks
        for number, old in enumerate(sprites.pieces(cell)):
            if number < len(chunks):
                material, offset, x, y, width, height = chunks[number]
                values = (material, old[1], left + dx + offset, top + dy, x, y, width, height, width, height)
            else:
                values = (chunks[0][0], old[1], left, top, 0, 0, 0, 0, 0, 0)
            sprites.set_piece(cell, number, values)
    result = Texture(texture.save())
    for cell, picture in before.items():
        if cell not in labels and cell not in ignored and draw_cell(result, sprites, cell).tobytes() != picture.tobytes():
            raise ValueError(f'cell {cell} is not translated and changed')
    return bytes(result.data), {name: bytes(one.data) for name, one in sprites.maps.items()}


def texture_for(rows, block, sprite_id, strict=False):
    """The texture resource a sprite map uses: the closest one, first before it, where the pieces fit.

    With `strict`, a map whose pieces fit nowhere has no texture here: the game loads its pictures separately.
    """
    sprites = SpriteMap(block[rows[sprite_id]['offset']:rows[sprite_id]['offset'] + rows[sprite_id]['size']])
    pieces = {p for cell in range(len(sprites.cells)) for p in sprites.pieces(cell)}

    def outside(start, count):
        sizes = [struct.unpack_from('<2h', block, start + 16 + 80 * count + 20 * i + 16) for i in range(count)]
        return sum(p[4] + p[6] > sizes[p[0]][0] or p[5] + p[7] > sizes[p[0]][1] for p in pieces)

    found = {}
    for name, row in rows.items():
        start = row['offset']
        if row['size'] > 116 and struct.unpack_from('<I', block, start + 16)[0] == 0x8004:
            count = struct.unpack_from('<I', block, start)[0]
            if max(p[0] for p in pieces) < count <= 64:
                found[name] = outside(start, count)
    if not found:
        raise ValueError(f'no texture for sprite map {sprite_id}')
    # A few maps have some piece that reaches past the edge even in their own texture.
    limit = len(pieces) // 10
    if min(found.values()) > limit:
        if strict:
            raise ValueError(f'no texture for sprite map {sprite_id}')
        limit = min(found.values())
    found = [name for name, count in found.items() if count <= limit]
    before = [name for name in found if name < sprite_id]
    return max(before) if before else min(found)


def patch_block(block, count, labels_by_map):
    """{resource id: new bytes} for one unpacked block."""
    rows = {row['id']: row for row in resources(block, count)}
    data = {i: block[r['offset']:r['offset'] + r['size']] for i, r in rows.items()}
    owner = {}
    for name, row in rows.items():
        head = data[name][:24]
        if len(head) == 24 and struct.unpack_from('<I', head)[0] == 0x8000 and struct.unpack_from('<I', head, 20)[0] == 0x2c:
            try:
                owner[name] = texture_for(rows, block, name, strict=name not in labels_by_map)
            except ValueError:  # its texture is in another block
                pass
    changed = {}
    for texture in {owner[name] for name in labels_by_map}:
        maps = {name: data[name] for name, used in owner.items() if used == texture}
        labels = {(name, cell): text for name in maps if name in labels_by_map for cell, text in labels_by_map[name][0].items()}
        ignored = {(name, cell) for name in maps if name in labels_by_map for cell in labels_by_map[name][1]}
        changed[texture], new_maps = relabel(data[texture], maps, labels, ignored)
        changed.update({name: value for name, value in new_maps.items() if value != maps[name]})
    return changed


def redraw(texture_data, changes):
    """Draw words over fixed areas of a texture: [{material, box: [x, y, width, height], text, flip, keep}].

    `flip` is for pictures stored upside down. `keep` leaves the old picture around the new letters.
    """
    texture = Texture(texture_data)
    for change in changes:
        loaded = texture.load(change['material'])
        if loaded is None:
            raise ValueError(f"material {change['material']} is not an image")
        _, pixels, colours = loaded
        x, y, width, height = change['box']
        area = pixels[y:y + height, x:x + width]
        if area.shape[:2] != (height, width):
            raise ValueError(f"area outside the texture: {change['box']}")
        original = visible(area, colours)
        if change.get('flip'):
            original = original[::-1]
        result = original.astype(float) if change.get('keep') else np.zeros(original.shape)
        if change['text']:
            for scale in (1, .94, .88, .82, .76, .7, .64, .58, .52, .46):
                try:
                    picture, dx, dy = word(change['text'], Image.fromarray(original, 'RGBA'), scale)
                    break
                except NoRoom as error:
                    last = error
            else:
                raise ValueError(str(last))
            target = result[dy:dy + picture.shape[0], dx:dx + picture.shape[1]]
            picture = picture[:target.shape[0], :target.shape[1]]
            if change.get('keep'):  # a plain band hides the old letters
                band = result[dy:dy + picture.shape[0]]
                shade = picture[picture[..., 3] > 200][:, :3]
                band[..., :3] = np.where(band[..., 3:] > 100, shade[shade.sum(1).argmin()], band[..., :3])
            alpha = picture[..., 3:] / 255
            target[..., :3] = np.where(target[..., 3:] > 0, target[..., :3] * (1 - alpha) + picture[..., :3] * alpha, picture[..., :3])
            target[..., 3:] = np.maximum(target[..., 3:], picture[..., 3:])
        if change.get('flip'):
            result = result[::-1]
        area[...] = stored(result, colours)
    return texture.save()


def load_redraws(path):
    """{(archive, block): {resource: changes}}"""
    result = {}
    for name, changes in json.loads(Path(path).read_text(encoding='utf8')).items():
        archive, block, resource = name.split('/')
        result.setdefault((archive, int(block)), {})[int(resource)] = changes
    return result


def load_labels(path):
    result = {}
    for name, labels in json.loads(Path(path).read_text(encoding='utf8')).items():
        block, sprite_id = map(int, name.split('/'))
        ignored = labels.pop('ignore', [])
        result.setdefault(block, {})[sprite_id] = {int(cell): text for cell, text in labels.items()}, ignored
    return result
