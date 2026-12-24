"""Translation book: codes survive, foreign fonts are recognised, bad rows are refused."""
import unittest

import translation_book as book


class TranslationBook(unittest.TestCase):
    def test_reading_keeps_controls_and_counts_unknown_glyphs(self):
        self.assertEqual(book.reading([1, 0x8001, 7, 0x8000], {'1': 'あ'}), ('あ<8001><GLYPH:0007><END>', 1))

    def test_shared_font_wins_over_own_font_that_reads_nonsense(self):
        words = 'ゲームをつづけるはじめからあそぶ'
        letters = sorted(set(words))
        index = {c: i for i, c in enumerate(letters)}
        right = {str(i): c for i, c in enumerate(letters)}
        wrong = {str(i): c for i, c in enumerate(reversed(letters))}
        message = [index[c] for c in words] + [0x8000]

        def table(number, fonts):
            rows = {k: list(book.reading(message, f)) for k, f in fonts.items()}
            return dict(block=f'work/dig/CDDATA/{number:05d}.bin', block_index=number, resource=dict(id=1), local_fonts={k: dict(glyphs=f) for k, f in fonts.items()},
                        messages=[dict(index=i, words=message, readings=rows) for i in range(20)])

        # Block 3 stays loaded, so other tables may use its fonts. The second font of the good table lacks glyphs, so its first one trains the language model.
        tables = [table(3, {'local:2:24px': right, 'local:3:16px': {'0': 'x'}}), table(900, {'local:5:24px': wrong})]
        chosen = book.choose_fonts(tables)
        self.assertEqual([(c[1], c[2]) for c in chosen], [('work/dig/CDDATA/00003.bin', 'local:2:24px')] * 2)
        self.assertEqual(chosen[1][3][0][0], words + '<END>')

    def test_check_refuses_lost_controls_and_missing_glyphs(self):
        source = 'はい<8001>いいえ<8001><END>'
        self.assertEqual(book.problems(dict(source=source, target='Sí<8001>No<8001><END>')), [])
        self.assertTrue(book.problems(dict(source=source, target='Sí<8001>No<END>')))
        self.assertTrue(book.problems(dict(source=source, target='Sí→<8001>No<8001><END>')))


if __name__ == '__main__':
    unittest.main()
