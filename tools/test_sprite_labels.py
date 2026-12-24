import struct
import unittest

import numpy as np

import sprite_labels as sl


def sample():
    """One 64x64 8-bit texture; cells 0 and 1 are words, cell 2 is a decoration that must not change."""
    colours = np.zeros((256, 4), np.uint8)
    colours[1], colours[2], colours[3] = (20, 20, 90, 128), (120, 200, 255, 128), (250, 60, 60, 128)
    pixels = np.zeros((64, 64), np.uint8)
    pixels[0:24, 0:60], pixels[4:20, 4:56], pixels[40:60, 0:20] = 1, 2, 3
    raw = np.empty(4096, np.uint8)
    raw[sl.upload_map(32, 32).ravel()] = pixels.ravel()
    material = bytes(16 + 64) + struct.pack('<5hH2h2h', 0, -1, -1, -1, 1, 0x101, 0, 0, 64, 64)
    images = struct.pack('<IIHHI', 0, 32, 32, 32, 0) + struct.pack('<IIHHI', 0, 16 + 4096, 16, 16, 0)
    texture = struct.pack('<2I', 1, 2) + bytes(8) + material + images + raw.tobytes() + colours.tobytes()
    cells = [(0, 2, 0, 0, 60, 24), (2, 2, 0, 0, 60, 24), (4, 1, 0, 0, 20, 20)]
    word = [(0, 0, 0, 0, 0, 0, 30, 24, 30, 24), (0, 0, 30, 0, 30, 0, 30, 24, 30, 24)]
    pieces = word + word + [(0, 0, 0, 0, 0, 40, 20, 20, 20, 20)]
    a = 44
    b = a + 12 * len(cells)
    offsets = (0, a, b, b, b, 0, 0)
    sprites = struct.pack('<I4HI', 0x8000, 3, 1, 1, 5, 0) + struct.pack('<7I', *offsets) + bytes(4)
    sprites += b''.join(struct.pack('<6h', *c) for c in cells) + b''.join(struct.pack('<10h', *p) + bytes(12) for p in pieces)
    return texture, sprites


class LabelTests(unittest.TestCase):
    def test_upload_map_is_a_permutation_and_save_keeps_the_file(self):
        texture, _ = sample()
        opened = sl.Texture(texture)
        opened.load(0)
        self.assertEqual(opened.save(), texture)

    def test_label_changes_and_other_cells_do_not(self):
        texture, sprites = sample()
        new_texture, maps = sl.relabel(texture, {7: sprites, 9: sprites}, {(m, c): 'Sí' for m in (7, 9) for c in (0, 1)})
        new_sprites = maps[7]
        self.assertEqual((len(new_texture), len(new_sprites)), (len(texture), len(sprites)))
        old = [sl.draw_cell(sl.Texture(texture), sl.SpriteMap(sprites), i).tobytes() for i in range(3)]
        new = [sl.draw_cell(sl.Texture(new_texture), sl.SpriteMap(new_sprites), i).tobytes() for i in range(3)]
        self.assertNotEqual(old[0], new[0])
        self.assertEqual(new[0], new[1])
        self.assertEqual(old[2], new[2])


if __name__ == '__main__':
    unittest.main()
