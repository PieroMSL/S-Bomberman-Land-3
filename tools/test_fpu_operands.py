"""SQRT.S takes its operand from ft (fs is unused). Fails if any generated file reads another register.

Usage: python tools/test_fpu_operands.py
"""
import re
import sys
from pathlib import Path

GENERATED = Path(__file__).resolve().parents[1] / "native" / "generated"
SQRT = re.compile(r"// 0x([0-9a-f]+): 0x(46[0-9a-f]{6})[^\n]*\n(?:[^\n]*\n){0,3}?\s*"
                  r"ctx->f\[(\d+)\] = FPU_SQRT_S\(ctx->f\[(\d+)\]\);")


def main():
    checked, wrong = 0, []
    for path in GENERATED.rglob("*.cpp"):
        text = path.read_text(encoding="utf-8", errors="replace")
        for m in SQRT.finditer(text) if "FPU_SQRT_S(" in text else ():
            word = int(m[2], 16)
            checked += 1
            if (int(m[3]), int(m[4])) != ((word >> 6) & 31, (word >> 16) & 31):
                wrong.append(f"{path.relative_to(GENERATED)} 0x{m[1]}")
    print(f"SQRT.S checked={checked} wrong={len(wrong)}")
    print("\n".join(wrong[:20]))
    return 1 if wrong or not checked else 0


if __name__ == "__main__":
    sys.exit(main())
