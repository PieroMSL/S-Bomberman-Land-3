"""Spanish for the capsule (Gacha App) mode, whose texts are stored inside the executable.

This mode has its own routine (211DC0) and fonts: Shift-JIS pairs use 12x12 cells and single bytes use 6x12 cells,
12 bytes per glyph and one bit per pixel. Spanish is written with single bytes, so it fits in the Japanese slots.
The accented letters take the place of half-width kana that no translated text needs.
"""
import json
from pathlib import Path

BASE = 0x100000 - 0x300  # address minus file offset of the only segment
FONT = ('CDDATA', 16, 0)  # archive, block, resource
GLYPHS, CELL = 384, 12
LINE = 38  # single-byte columns of the 240-pixel panel, with a small margin
# letter: (byte, glyph number that the game gives to that byte)
LETTERS = {'á': (0xc7, 335), 'é': (0xc8, 336), 'í': (0xc9, 337), 'ó': (0xcf, 353), 'ú': (0xd0, 354),
           'ñ': (0xd1, 356), '¿': (0xd2, 357), '¡': (0xd3, 358), 'º': (0xd4, 360), 'ü': (0xd5, 362)}
BASIC = {'a': 183, 'e': 187, 'i': 191, 'n': 196, 'o': 197, 'u': 203, '?': 8, '!': 9}
BUTTONS = '①②③④⑤'


def encode(text):
    result = bytearray()
    for letter in text:
        if letter in LETTERS:
            result.append(LETTERS[letter][0])
        elif letter in BUTTONS:
            result += letter.encode('cp932')
        elif letter == '\n' or ' ' <= letter <= '~' and letter not in '\\':
            result.append(ord(letter))
        else:
            raise ValueError(f'{letter!r} is not in the small font: {text}')
    return bytes(result)


def slot(data, address):
    """(original bytes, bytes available without the terminator) of a zero-padded text."""
    start = address - BASE
    end = after = data.index(b'\0', start)
    while after < len(data) and data[after] == 0 and after - end < 16:
        after += 1
    return data[start:end], after - start - 1


def translate(data, texts):
    """Same-size copy of the executable with {hex address: [Japanese, Spanish]} written in place."""
    result = bytearray(data)
    for address, (japanese, spanish) in texts.items():
        address = int(address, 16)
        original, room = slot(data, address)
        if original != japanese.encode('cp932'):
            raise ValueError(f'unexpected text at {address:x}')
        new = encode(spanish)
        if len(new) > room or max(map(len, new.split(b'\n'))) > LINE:
            raise ValueError(f'too long at {address:x}: {spanish}')
        if original.count(b'%') != new.count(b'%'):
            raise ValueError(f'different format fields at {address:x}')
        result[address - BASE:address - BASE + room] = new.ljust(room, b'\0')
    return bytes(result)


def load(path):
    return json.loads(Path(path).read_text(encoding='utf8'))


def glyph(font, number):
    return bytearray(font[number * CELL:(number + 1) * CELL])


def add_letters(font):
    """Draw the Spanish letters over the kana of LETTERS, starting from the glyphs of the game itself."""
    if len(font) != GLYPHS * CELL:
        raise ValueError('not the 6x12 font')
    shapes = {}
    for letter, base in zip('áéíóú', 'aeiou'):
        shape = glyph(font, BASIC[base])
        shape[0:4] = bytes([0, 0b00010000, 0b00100000, 0])  # also removes the dot of the i
        shapes[letter] = shape
    shapes['ñ'] = glyph(font, BASIC['n'])
    shapes['ñ'][1:3] = bytes([0b01010000, 0b10100000])
    shapes['ü'] = glyph(font, BASIC['u'])
    shapes['ü'][2] = 0b10010000
    mirrored = lambda row: sum((row >> (7 - bit) & 1) << (bit + 3) for bit in range(5))
    question, exclamation = glyph(font, BASIC['?']), glyph(font, BASIC['!'])
    shapes['¿'] = bytearray([0, *(mirrored(row) for row in question[9:0:-1]), 0, 0])
    shapes['¡'] = bytearray([0, *exclamation[9:0:-1], 0, 0])
    shapes['º'] = bytearray([0, 0b01100000, 0b10010000, 0b10010000, 0b01100000, 0, 0b11110000, 0, 0, 0, 0, 0])
    result = bytearray(font)
    for letter, shape in shapes.items():
        number = LETTERS[letter][1]
        result[number * CELL:(number + 1) * CELL] = shape
    return bytes(result)
