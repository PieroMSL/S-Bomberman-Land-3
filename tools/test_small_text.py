import unittest

import small_text


class SmallText(unittest.TestCase):
    def test_letters_change_only_their_own_glyphs(self):
        font = bytes(range(256)) * 18
        result = small_text.add_letters(font)
        changed = {i // 12 for i, (a, b) in enumerate(zip(font, result)) if a != b}
        self.assertEqual(len(result), len(font))
        self.assertLessEqual(changed, {number for _, number in small_text.LETTERS.values()})

    def test_text_is_replaced_in_its_slot(self):
        data = bytes(0x300) + 'ﾊｲｽｺｱ:%d点'.encode('cp932').ljust(16, b'\0') + b'NEXT\0'
        result = small_text.translate(data, {'100000': ['ﾊｲｽｺｱ:%d点', 'Récord:%d']})
        self.assertEqual(len(result), len(data))
        self.assertEqual(result[0x300:0x310], b'R\xc8cord:%d'.ljust(16, b'\0'))
        self.assertEqual(result[0x310:], data[0x310:])
        for wrong in ('Demasiado largo para el hueco %d', 'Récord'):
            with self.assertRaises(ValueError):
                small_text.translate(data, {'100000': ['ﾊｲｽｺｱ:%d点', wrong]})


if __name__ == '__main__':
    unittest.main()
