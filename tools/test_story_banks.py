import unittest
from unittest import mock

import audit_fragment_exits as exits
import audit_story_banks as audit


class StoryBankTests(unittest.TestCase):
    def setUp(self):
        self.overrides = audit.callback_entries((audit.NATIVE / "game_main.cpp").read_text())
        self.images = audit.ROOT / "work/original/OVL"

    def test_nested_switch_targets_and_epilogue(self):
        result = audit.verify(self.images / "A314.BIN", self.overrides)
        self.assertFalse(result["missing"])
        self.assertFalse(result["unclassified"])
        bank = audit.BANKS / "A314"
        table = (bank / "register_functions.cpp").read_text().lower()
        self.assertIn("// 0x3fbb80", table)
        chunk = next(bank.glob("*_0x3fbb7c.cpp")).read_text().lower()
        self.assertIn("case 0x3fbb80u: goto label_3fbb80", chunk)

    def test_bomhouse_requires_both_callback_steps(self):
        result = audit.verify(self.images / "BOMHOUSE.BIN", {})
        missing = {int(m["target"], 16) for m in result["missing"]}
        self.assertTrue({0x3e2f80, 0x3e2f90} <= missing)
        self.assertFalse(audit.verify(self.images / "BOMHOUSE.BIN", self.overrides)["missing"])

    def test_timer_entries_are_overlay_specific(self):
        result = audit.verify(self.images / "MINIGAME.BIN", {})
        missing = {int(m["target"], 16) for m in result["missing"] if m["kind"] == "timer"}
        self.assertEqual(missing, {0x4519f0, 0x406080})
        self.assertFalse(audit.verify(self.images / "MINIGAME.BIN", self.overrides)["missing"])

    def test_overlay_entries_cover_every_pointer_and_switch(self):
        for name, count in (("BOMHOUSE", 3), ("KART", 71), ("MINIGAME", 14)):
            with self.subTest(name):
                path = self.images / f"{name}.BIN"
                self.assertFalse(audit.verify(path, self.overrides)["missing"])
                with mock.patch.object(audit, "bank_bindings", return_value=set()):
                    missing = audit.verify(path, self.overrides)["missing"]
                self.assertEqual(len({m["target"] for m in missing}), count)


class FragmentExitTests(unittest.TestCase):
    CODE = """    // 0x1000: 0x10400003  beqz
        if (branch_taken_0x1000) {
            ctx->pc = 0x2000u;
            return;
        }
    // 0x1008: 0x24020001  addiu
    ctx->pc = 0x100Cu;
}
"""

    def test_reports_branches_and_fall_through(self):
        self.assertEqual(exits.exits(self.CODE), {(0x2000, "branch"), (0x100c, "fall")})

    def test_ignores_the_end_after_a_return(self):
        code = "// 0x1000: 0x3e00008  jr\n// 0x1004: 0x0  nop\n    ctx->pc = 0x1008u;\n}\n"
        self.assertEqual(exits.exits(code), set())


if __name__ == "__main__":
    unittest.main()
