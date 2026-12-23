import unittest
from pathlib import Path
from unittest import mock

import audit_main_callbacks as audit


class MainCallbackTests(unittest.TestCase):
    def test_every_call_target_is_registered(self):
        _, found, switches, _, count = audit.audit()
        missing = {hex(t): s for t, s in found.items() if t not in audit.SDK_UNREGISTERED}
        self.assertFalse(missing)
        self.assertFalse(switches)
        self.assertGreater(count, 170)

    def test_detects_the_callback_that_closed_the_game(self):
        entries = audit.registered()
        for target in (0x1cdb10, 0x120048):
            entries.pop(target, None)
        with mock.patch.object(audit, "registered", return_value=entries):
            _, found, _, _, _ = audit.audit()
        self.assertEqual(found[0x1cdb10], [dict(source="0x1cdb9c", kind="constant")])
        self.assertEqual(found[0x120048], [dict(source="0x1200c0", kind="constant")])

    def test_detects_missing_switch_cases(self):
        entries = audit.registered()
        cases = [0x107774, 0x1077a4, 0x1077c8]
        for target in cases:
            entries.pop(target, None)
        with mock.patch.object(audit, "registered", return_value=entries):
            _, _, switches, _, _ = audit.audit()
        self.assertEqual([(s["source"], int(s["target"], 16)) for s in switches],
                         [("0x107758", t) for t in cases])

    def test_callback_continuations_are_registered(self):
        entries = audit.registered()
        for pc in (0x1cdb10, 0x1cdb28, 0x1cdb34, 0x1cdb48):
            self.assertEqual(entries[pc], "bl3_flow_entry_001cdb10_0x1cdb10")

    def test_sdk_list_has_no_stale_entries(self):
        self.assertFalse(audit.SDK_UNREGISTERED.keys() & audit.registered().keys())


class IopHeapBindings(unittest.TestCase):
    """The game frees its sound banks through the SDK: an unbound free fills IOP memory after some map changes."""

    def test_alloc_and_free_are_both_bound(self):
        root = Path(__file__).resolve().parents[1] / "native"
        for name in ("game_main.cpp", "battle_sdk_bindings.inc"):
            text = (root / name).read_text(encoding="utf-8", errors="replace")
            for function in ("sceSifAllocIopHeap", "sceSifFreeIopHeap", "sceSifFreeSysMemory"):
                self.assertIn("ps2_stubs::" + function, text, name)


if __name__ == "__main__":
    unittest.main()
