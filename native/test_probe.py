import unittest
from assess_probe import parse_report
from localization.build_catalog import build
from prepare_overlays import wrap
from pathlib import Path


class ProbeTest(unittest.TestCase):
    def test_overlay_wrappers_preserve_exact_payload_and_reject_bad_layout(self):
        root = Path(__file__).resolve().parents[1] / 'work/original/OVL'
        for path in root.glob('*.BIN'):
            data = path.read_bytes()
            image, info = wrap(data)
            self.assertEqual(image[4096:4096 + len(data)], data)
            self.assertEqual(info['end'], info['base'] + len(data))
        damaged = bytearray(data)
        damaged[12] ^= 1
        with self.assertRaises(ValueError): wrap(damaged)

    def test_tool_success_does_not_hide_translation_errors(self):
        result = parse_report('Warnings: 212, errors: 24066\nRecompilation completed successfully')
        self.assertFalse(result['passes_generation_gate'])
        self.assertEqual(result['errors'], 24066)
        self.assertFalse(parse_report('Recompilation completed successfully')['passes_generation_gate'])
        self.assertFalse(parse_report('Warnings: 0, errors: 0')['passes_generation_gate'])
        self.assertTrue(parse_report('Warnings: 2, errors: 0\nRecompilation completed successfully')['passes_generation_gate'])

    def test_all_extracted_keyed_messages_have_spanish_drafts(self):
        catalog = build()
        self.assertEqual(len(catalog['rows']), 197)
        self.assertEqual(len({r['id'] for r in catalog['rows']}), 197)
        self.assertEqual(catalog['runtime_integration'], 'pending')
        self.assertEqual(catalog['rows'][124]['target'], '¡Juega en el escenario 25!')
        self.assertEqual(catalog['rows'][145]['target'], '¡Juega en el escenario 46!')


if __name__ == '__main__':
    unittest.main()
