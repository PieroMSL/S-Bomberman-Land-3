"""Check that generated fragments only leave to registered addresses (branches, fall-through and calls).

Takes about half a minute: it reads all the generated C++ with four processes.
"""
import json
import os
import re
import sys
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

import audit_main_callbacks as main_audit
import audit_story_banks as banks

GENERATED = banks.NATIVE / "generated"
BRANCH = re.compile(r"if \(branch_taken_\w+\) \{\s*ctx->pc = 0x" + banks.HEX + r"u;\s*return;")
FALL = re.compile(r"ctx->pc = 0x" + banks.HEX + r"u;\s*\}\s*$")
CALL = re.compile(r"dispatchGuestBranch\(rdram, ctx, 0x" + banks.HEX + "u")
WORD = re.compile(r"// 0x([0-9a-f]+): 0x([0-9a-f]+) ")


def exits(text):
    result = {(int(m[1], 16), "branch") for m in BRANCH.finditer(text)}
    result |= {(int(m[1], 16), "call") for m in CALL.finditer(text)}
    fall = FALL.search(text)
    if fall:
        end = int(fall[1], 16)
        words = {int(a, 16): int(b, 16) for a, b in WORD.findall(text)}
        last = end - 4
        while words.get(last) == 0:
            last -= 4
        dead = any(op & 0xfc1fffff == 8 or op >> 26 == 2 or op >> 16 == 0x1000
                   for op in (words.get(last, 0) if last < end - 4 else 0, words.get(last - 4, 0)))
        if not dead:
            result.add((end, "fall"))
    return result


def scan(paths):
    return [(os.path.basename(p), pc, kind) for p in paths
            for pc, kind in exits(Path(p).read_text(encoding="utf-8", errors="replace"))]


def main():
    source = (banks.NATIVE / "game_main.cpp").read_text(encoding="utf-8")
    overrides = banks.callback_entries(source)
    main_entries = set(main_audit.registered())
    groups = [("main", [GENERATED / "main_native", GENERATED / "main_flow"], main_entries)]
    for bank in sorted((GENERATED / "banks").iterdir()):
        if bank.is_dir():
            table = (bank / "register_functions.cpp").read_text()
            entries = {int(a, 16) for a in re.findall("// 0x" + banks.HEX, table)}
            entries |= overrides.get(bank.name, set()) | banks.bank_bindings(bank.name)
            groups.append((bank.name, [bank], entries if bank.name == "BATTLES" else entries | main_entries))
    report, total = {}, 0
    with ProcessPoolExecutor(4) as pool:
        for name, folders, entries in groups:
            # Overlay entries kept in main_flow are checked with their own bank.
            files = [e.path for f in folders for e in os.scandir(f)
                     if e.name.endswith(".cpp") and e.name != "register_functions.cpp"
                     and not re.match(r"entry_[A-Z]", e.name)]
            files += [str(p) for p in (GENERATED / "main_flow").glob(f"entry_{name}_*.cpp")]
            total += len(files)
            for rows in pool.map(scan, [files[i:i+100] for i in range(0, len(files), 100)]):
                for file, pc, kind in rows:
                    if name == "main" and (pc >= main_audit.TEXT_END or
                                           int(file.rsplit("_0x", 1)[-1][:-4], 16) >= main_audit.TEXT_END):
                        continue  # data after the program text, disassembled as code
                    if pc not in entries and pc >= main_audit.BASE:
                        report.setdefault(name, []).append(dict(target=hex(pc), file=file, kind=kind))
    (banks.ROOT / "reports/fragment_exits.json").write_text(json.dumps(report, indent=2))
    for name, rows in report.items():
        for row in rows:
            print(name, row)
    print(total, "files,", sum(map(len, report.values())), "exits to unregistered addresses")
    return int(bool(report))


if __name__ == "__main__":
    sys.exit(main())
