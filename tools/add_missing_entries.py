"""Generate native entries for guest addresses that no table registers, without regenerating a bank.

  python tools/add_missing_entries.py MAIN 0x1cdb10 ...        (dry run: prints the plan)
  python tools/add_missing_entries.py KART 0x3b8f88 ... --write

Each entry runs from its address to the next registered one. Every branch target and return address
that the new code reaches is added too, so a new fragment never leaves to an unregistered address.
The code is generated from the original ELF by ps2_recomp and only fills empty table entries:
main entries go to flow_bindings.inc and overlay entries to bank_bindings.inc.
"""
import argparse
import bisect
import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path

import audit_main_callbacks as main_audit
import audit_story_banks as banks

ROOT = Path(__file__).resolve().parents[1]
NATIVE = ROOT / "native"
FLOW = NATIVE / "generated/main_flow"
JR_RA = 0x03e00008


def bank_entries(name):
    """Addresses that the executable resolves inside one overlay."""
    source = (NATIVE / "game_main.cpp").read_text(encoding="utf-8")
    table = (NATIVE / "generated/banks" / name / "register_functions.cpp").read_text()
    result = {int(a, 16) for a in re.findall("// 0x" + banks.HEX, table)}
    result |= banks.callback_entries(source).get(name, set())
    return result | banks.bank_bindings(name)


def load(name):
    if name == "MAIN":
        return ROOT / "work/original/SLPM_626.43", main_audit.BASE, main_audit.main_words(), \
            main_audit.TEXT_END, set(main_audit.registered())
    data = (ROOT / f"work/original/OVL/{name}.BIN").read_bytes()
    _, _, base, size, _ = struct.unpack_from("<4s4I", data)
    words = struct.unpack(f"<{len(data)//4}I", data[:len(data)//4*4])
    return NATIVE / f"analysis/overlays/{name}.elf", base, words, base + size + 64, bank_entries(name)


def branch_target(pc, op):
    code, rt = op >> 26, op >> 16 & 31
    if code in (4, 5, 6, 7, 0x14, 0x15, 0x16, 0x17) or code == 1 and rt in (0, 1, 2, 3, 16, 17, 18, 19) \
            or code in (0x10, 0x11, 0x12) and op >> 21 & 31 == 8:
        return pc + 4 + 4*banks.signed16(op)
    return None


def leaves(op):
    """Unconditional jump: nothing runs after its delay slot."""
    return op & 0xfc1fffff == 8 or op >> 26 == 2 or op >> 16 == 0x1000


def jumps(pc, op):
    return leaves(op) or op >> 26 == 3 or op & 0xfc00003f == 9 or branch_target(pc, op) is not None


def plan(starts, words, base, stop, entries):
    """Close the set of new entries over the addresses their code can leave to."""
    word = lambda pc: words[(pc - base) // 4]
    new = set(starts)
    while True:
        known = sorted(entries | new | {stop})
        rows, found = [], set()
        for start in sorted(new):
            end = known[bisect.bisect_right(known, start)]
            last = end
            if jumps(last - 4, word(last - 4)):
                last += 4  # the next entry is this branch's delay slot
            while last - 4 > start and not word(last - 4):
                last -= 4
            if leaves(word(last - 4)):
                last += 4
            elif not (last - 8 >= start and leaves(word(last - 8))):
                last = max(end, last)  # not padding: the code falls through
                if last not in entries | new:
                    found.add(last)
            rows.append((start, last))
            for pc in range(start, last, 4):
                target = branch_target(pc, word(pc))
                if word(pc) >> 26 == 2:
                    target = (word(pc) & 0x3ffffff) << 2
                if target is not None and not start <= target < last and target not in entries | new:
                    if base <= target < stop:
                        found.add(target)
        if not found:
            return rows
        new |= found


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("module")
    parser.add_argument("addresses", nargs="+", type=lambda x: int(x, 16))
    parser.add_argument("--write", action="store_true")
    args = parser.parse_args()
    elf, base, words, stop, entries = load(args.module)
    already = set(args.addresses) & entries
    if already:
        raise ValueError(f"Already registered: {sorted(map(hex, already))}")
    rows = plan(args.addresses, words, base, stop, entries)
    print(args.module, len(args.addresses), "requested,", len(rows), "entries:",
          " ".join(f"{a:x}-{b:x}" for a, b in rows))

    prefix = "entry_" if args.module == "MAIN" else f"entry_{args.module}_"
    work = ROOT / "work/missing_entries" / args.module
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)
    lines = ["Name,Start,End,Size"] + [f"entry_{a:08x},0x{a:08X},0x{b:08X},{b - a}" for a, b in rows]
    entry = struct.unpack_from("<I", elf.read_bytes(), 24)[0]
    if entry not in dict(rows):
        following = min(x for x in entries | {stop} if x > entry)
        lines.append(f"entry,0x{entry:08X},0x{following:08X},{following - entry}")
    (work / "map.csv").write_text("\n".join(lines) + "\n")
    template = (ROOT / "work/callback_gen/callbacks.toml").read_text(encoding="utf-8")
    stubs = template[template.index("stubs = ["):template.index("[ghidra_export]")] if args.module == "MAIN" \
        else "stubs = []\nskip = []\n"
    (work / "map.toml").write_text("\n".join([
        "[general]", f'input = "{elf.as_posix()}"', f'output = "{(work / "out").as_posix()}/"',
        f'ghidra_output = "{(work / "map.csv").as_posix()}"', "single_file_output = false", "low_memory_mode = true",
        "output_worker_threads = 1", "patch_syscalls = false", "patch_cop0 = false", "patch_cache = false", stubs]),
        encoding="utf-8")
    with (work / "log.txt").open("w") as log:
        subprocess.run([str(NATIVE / "build/tools/ps2xRecomp/ps2_recomp.exe"), str(work / "map.toml")],
                       cwd=ROOT, stdout=log, stderr=subprocess.STDOUT, check=True, timeout=300)

    files, bindings = [], []
    for start, end in rows:
        old = f"entry_{start:08x}"
        path = next((work / "out").glob(f"{old}_0x*.cpp"))
        text = path.read_text()
        assert f"// Address: 0x{start:x} - 0x{end:x}" in text, path
        assert "Unhandled" not in text and "UNIMPLEMENTED" not in text.upper(), path
        text = text.replace(old, "bl3_flow_" + prefix + f"{start:08x}")
        symbol = "bl3_flow_" + prefix + path.stem[len("entry_"):]
        assert f"void {symbol}(uint8_t* rdram" in text, symbol
        destination = FLOW / (symbol.removeprefix("bl3_flow_") + ".cpp")
        assert not destination.exists(), destination
        files.append((destination, "#include <stdexcept>\n" + text))
        resumes = {int(a, 16) for a in re.findall("case 0x" + banks.HEX + "u: goto", text)}
        bindings += [(a, symbol) for a in sorted({start} | {a for a in resumes if start < a < end} - entries)]
    assert len({a for a, _ in bindings}) == len(bindings)
    print(len(bindings), "bindings")
    if not args.write:
        return
    for path, text in files:
        path.write_text(text)
    if args.module == "MAIN":
        with (NATIVE / "main.flow.csv").open("a", newline="\n") as out:
            out.writelines(f"entry_{a:08x},0x{a:08X},0x{b:08X},{b - a}\n" for a, b in rows)
        with (NATIVE / "flow_bindings.inc").open("a", newline="\n") as out:
            out.writelines(f"BL3_FLOW(0x{a:08x}u, {s})\n" for a, s in bindings)
    else:
        with (NATIVE / "bank_bindings.inc").open("a", newline="\n") as out:
            out.writelines(f"BL3_BANK({args.module}, 0x{a:08x}u, {s})\n" for a, s in bindings)


if __name__ == "__main__":
    sys.exit(main())
