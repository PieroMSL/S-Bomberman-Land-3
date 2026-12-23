"""Find guest call targets in the main program that have no native registration.

A callback passed as a LUI/ADDIU constant or stored in a data table is reached with JALR.
If its address is not in the function tables the runtime stops with
[guest-branch:missing-target]. This audit checks, for SLPM_626.43 and every overlay:
  - JAL and J targets inside the main text;
  - LUI/ADDIU constants and data words that point to the start of a main function;
  - jump tables (JR) of the main program: each case must be registered or local to its owner.
It is static: targets computed any other way are not visible to it.
"""
from pathlib import Path
import bisect
import json
import re
import struct
import sys

import audit_story_banks as banks

ROOT = banks.ROOT
NATIVE = banks.NATIVE
BASE, FILE_OFFSET, FILE_SIZE = 0x100000, 0x300, 0x239800
TEXT_END = 0x2acb00  # DMA/VU data starts here; later code is only exception handlers copied by the kernel
JR_RA = 0x03e00008
HEX = banks.HEX

# Sony SDK callbacks left unregistered on purpose. The runtime implements these services itself and
# asks hasFunction() before calling an interrupt, SIF or RPC handler, so registering them would run
# guest handlers that are skipped today. Reviewed 2026-12-21; none has appeared as a missing target.
SDK_UNREGISTERED = {
    0x1001d0: "thread exit routine passed to the kernel at boot",
    **dict.fromkeys((0x102b48, 0x102bc0, 0x102c58, 0x102d10, 0x102de0, 0x102e90, 0x102f48, 0x103040,
                     0x103140, 0x1031e0, 0x103290, 0x103370, 0x103458, 0x103530, 0x103600, 0x103720),
                    "libmpeg motion compensation table (0x2b0a78); video is decoded by the runtime"),
    **dict.fromkeys((0x106998, 0x106c98), "DMAC handlers passed to AddDmacHandler2"),
    **dict.fromkeys((0x108650, 0x108660, 0x108740), "libmpeg callbacks stored by 0x107098"),
    **dict.fromkeys((0x10b1a0, 0x10b1c0, 0x10c098), "SIF command and RPC handlers"),
    **dict.fromkeys((0x111560, 0x111980, 0x111d98, 0x111dd0, 0x111fc8, 0x112138),
                    "kernel patch routines and syscall tables"),
    **dict.fromkeys((0x113bc8, 0x115b78, 0x115fe8), "RPC completion callbacks (0x10c128)"),
}


def registered():
    """Address -> symbol for every main-program entry installed by the executable."""
    table = (NATIVE / "generated/main_native/register_functions.cpp").read_text()
    result = {int(a, 16): n for n, a in re.findall(r"= (\w+); // 0x" + HEX, table)}
    flow = (NATIVE / "flow_bindings.inc").read_text()
    # installFlowBindings() replaces the generated table entries.
    result.update({int(a, 16): n for a, n in re.findall(r"BL3_FLOW\(0x" + HEX + r"u, (\w+)\)", flow)})
    main = (NATIVE / "game_main.cpp").read_text()
    result.update({int(a, 16): n for a, n in re.findall(r"replaceFunction\(0x" + HEX + r"u, (\w+)\)", main)})
    return result


def main_words():
    data = (ROOT / "work/original/SLPM_626.43").read_bytes()
    return struct.unpack(f"<{FILE_SIZE//4}I", data[FILE_OFFSET:FILE_OFFSET + FILE_SIZE])


def is_start(words, target):
    """True when target follows a completed return or jump, so it begins a function."""
    i = (target - BASE) // 4
    if i < 2 or not words[i] or words[i-1] == JR_RA:
        return False
    k = i - 1
    while k > 1 and not words[k]:
        k -= 1
    ends = lambda w: w == JR_RA or w >> 26 == 2
    return (ends(words[k]) and k < i - 1) or ends(words[k-1])


constants = banks.constants


def audit():
    words = main_words()
    entries = registered()
    found = {}

    def check(target, source, kind, start_only=True):
        if not BASE < target < TEXT_END or target & 3 or target in entries:
            return
        if start_only and not is_start(words, target):
            return
        found.setdefault(target, []).append(dict(source=source, kind=kind))

    text = words[:(TEXT_END - BASE) // 4]
    bodies = Bodies(entries)
    for i, op in enumerate(text):
        if op >> 26 in (2, 3):
            target = (op & 0x3ffffff) << 2
            if target not in entries and bodies.has_label(BASE + 4*i, target):
                continue
            check(target, hex(BASE + 4*i), "jal" if op >> 26 == 3 else "j", start_only=False)
    for pc, value in constants(text, BASE):
        check(value, hex(pc), "constant")
    for i in range(len(text), len(words)):
        check(words[i], hex(BASE + 4*i), "data")

    for path in sorted((ROOT / "work/original/OVL").glob("*.BIN")):
        data = path.read_bytes()
        magic, _, base, size, _ = struct.unpack_from("<4s4I", data)
        if magic != b"MWo3":
            continue
        overlay = struct.unpack(f"<{len(data)//4}I", data[:len(data)//4*4])
        limit = (size + 64) // 4
        for i, op in enumerate(overlay[32:limit], 32):
            if op >> 26 == 3:
                check((op & 0x3ffffff) << 2, f"{path.stem}:{base + 4*i:#x}", "jal")
        for pc, value in constants(overlay[32:limit], base + 128):
            check(value, f"{path.stem}:{pc:#x}", "constant")
        for i in range(limit, len(overlay)):
            check(overlay[i], f"{path.stem}:{base + 4*i:#x}", "data")

    switches, unresolved, cases = audit_switches(words, text, entries, bodies)
    return entries, found, switches, unresolved, cases


class Bodies:
    """Generated C++ of the native functions, found by guest address."""

    def __init__(self, entries):
        self.entries = entries
        self.starts = sorted(entries)
        self.cache = {}
        self.sources = {}
        self.main = []
        for folder in ("main_native", "main_flow"):
            for path in (NATIVE / "generated" / folder).glob("*_0x*.cpp"):
                self.sources[("bl3_flow_" if folder == "main_flow" else "") + path.stem] = path
                if folder == "main_native":
                    self.main.append((int(path.stem.rsplit("_0x", 1)[1], 16), path.stem))
        self.main.sort()

    def text(self, name):
        if name not in self.cache:
            path = self.sources.get(name)
            self.cache[name] = path.read_text().lower() if path else ""
        return self.cache[name]

    def owner(self, pc):
        return self.entries[self.starts[bisect.bisect_right(self.starts, pc) - 1]]

    def has_label(self, pc, target):
        return f"goto label_{target:x};" in self.text(self.owner(pc))

    def local_cases(self, pc):
        """Cases handled at pc by its owner, or by the larger function that contains the owner."""
        at = bisect.bisect_right(self.main, (pc, "~")) - 1
        for name in dict.fromkeys([self.owner(pc)] + [n for _, n in self.main[max(0, at-1):at+1]]):
            block = self.text(name).partition(f"// {pc:#x}:")[2].partition("dispatchguestbranch")[0]
            cases = {int(a, 16) for a in re.findall("case 0x" + HEX + "u: goto", block)}
            if cases:
                return cases
        return set()


def table_of(text, i):
    """Table address used by the jump at index i: LUI/ADDIU/LW or LUI/LW, in any register order."""
    reg = text[i] >> 21 & 31
    for k in range(i - 1, max(-1, i - 16), -1):
        if text[k] >> 26 == 0x23 and text[k] >> 16 & 31 == reg:
            offset = (text[k] & 0xffff ^ 0x8000) - 0x8000
            values = [v for pc, v in nearby_constants(text, max(0, k - 40), k) if v >= TEXT_END]
            if values:
                return values[-1] + offset
            for m in range(k - 1, max(-1, k - 16), -1):
                if text[m] >> 26 == 0xf:
                    return ((text[m] & 0xffff) << 16) + offset
            return None
    return None


def nearby_constants(text, first, last):
    return [(pc, v) for pc, v in constants(text[first:last], BASE + 4*first)]


def audit_switches(words, text, entries, bodies):
    """Jump-table cases that are neither registered nor handled inside the native body."""
    tables, unresolved = {}, []
    for i, op in enumerate(text):
        if op & 0xfc1fffff != 8 or op == JR_RA:
            continue
        info = banks.switch_at(text, i)
        if info and TEXT_END <= info[0] <= BASE + FILE_SIZE - 4*info[1] and not info[0] & 3:
            tables[BASE + 4*i] = info
            continue
        table = table_of(text, i)
        if table is None or table & 3 or not TEXT_END <= table < BASE + FILE_SIZE:
            unresolved.append(hex(BASE + 4*i))
        else:
            tables[BASE + 4*i] = (table, None)
    starts = {table for table, _ in tables.values()}
    missing = []
    for pc, (table, size) in tables.items():
        if size is None:  # no bound found: read code addresses up to the next table
            size = 0
            while table + 4*size < BASE + FILE_SIZE and (not size or table + 4*size not in starts):
                value = words[(table - BASE)//4 + size]
                if value & 3 or not BASE < value < TEXT_END:
                    break
                size += 1
            if not size:
                unresolved.append(hex(pc))
                continue
        pending = {words[(table - BASE)//4 + k] for k in range(size)} - entries.keys()
        if pending:
            missing += [dict(source=hex(pc), target=hex(t), kind="switch", owner=bodies.owner(pc))
                        for t in sorted(pending - bodies.local_cases(pc))]
    return missing, unresolved, len(tables) - sum(hex(pc) in unresolved for pc in tables)


def main():
    entries, found, switches, unresolved, count = audit()
    known = {t: s for t, s in found.items() if t in SDK_UNREGISTERED}
    missing = {t: s for t, s in found.items() if t not in SDK_UNREGISTERED}
    rows = lambda items: [dict(target=hex(t), sources=s) for t, s in sorted(items.items())]
    result = dict(registered=len(entries), switches=count, missing=rows(missing), missing_cases=switches,
                  sdk_unregistered=[dict(row, reason=SDK_UNREGISTERED[int(row["target"], 16)])
                                    for row in rows(known)],
                  unclassified=unresolved)
    (ROOT / "reports/main_callbacks.json").write_text(json.dumps(result, indent=2))
    for row in result["missing"]:
        print("missing", row["target"], row["sources"][:3])
    for row in switches:
        print("missing case", row)
    print(len(entries), "entries,", count, "switches,", len(missing), "missing targets,",
          len(switches), "missing cases,", len(known), "SDK callbacks left out,",
          len(unresolved), "unclassified jumps")
    return int(bool(missing or switches))


if __name__ == "__main__":
    sys.exit(main())
