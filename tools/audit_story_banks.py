"""Audit story overlay entry points using the local PS2 images and native tables."""
from pathlib import Path
import hashlib
import json
import re
import struct
import sys

ROOT = Path(__file__).resolve().parents[1]
NATIVE = ROOT / "native"
BANKS = NATIVE / "generated/banks"
HEX = r"([0-9a-fA-F]+)"


def signed16(word):
    return ((word + 0x8000) & 0xffff) - 0x8000


def callback_entries(source):
    house = source.split("houseCallbacks[] = {", 1)[1].split("};", 1)[0]
    timer = source.split("static void installMinigameTimers()", 1)[1].split("}", 1)[0]
    ranges = re.findall(r"Cases\{0x" + HEX + "u, 0x" + HEX + r"u\}", source)
    kart = {int(x, 16) for x in re.findall(r"kartSlot\(0x" + HEX + r"u\) =", source)}
    for first, last in ranges:
        kart.update(range(int(first, 16), int(last, 16), 12))
        kart.add(int(last, 16))
    return {
        "KART": kart,
        "BOMHOUSE": {int(x, 16) for x in re.findall(r"\{0x" + HEX + "u,", house)},
        "MINIGAME": {int(x, 16) for x in re.findall("0x" + HEX + "u", timer)},
    }


def constants(words, base):
    """Yield (pc, value) for LUI/ADDIU pairs, following each register until it is overwritten."""
    high = {}
    for i, op in enumerate(words):
        code, rs, rt = op >> 26, (op >> 21) & 31, (op >> 16) & 31
        if code == 0x0f:
            high[rt] = ((op & 0xffff) << 16, i)
            continue
        if code == 9 and rs in high:
            value, at = high[rs]
            if i - at <= 64:
                yield base + 4*i, (value + signed16(op)) & 0xffffffff
        if op == 0x03e00008:
            high.clear()
        elif code == 0:
            high.pop((op >> 11) & 31, None)
        elif 8 <= code <= 0x0f or 0x18 <= code <= 0x27 or code in (0x1e, 0x37):
            high.pop(rt, None)


def is_function(words, i):
    """A 16-byte aligned address after a completed return or tail call (and its padding)."""
    if i % 4 or not words[i]:
        return False
    k = i - 1
    while k > i - 4 and not words[k]:
        k -= 1
    ends = lambda op: op == 0x03e00008 or op >> 26 == 2
    return ends(words[k-1]) or k < i - 1 and ends(words[k])


def bank_bindings(name):
    """Overlay entries added by tools/add_missing_entries.py."""
    path = NATIVE / "bank_bindings.inc"
    text = path.read_text() if path.is_file() else ""
    return {int(a, 16) for a in re.findall(rf"BL3_BANK\({name}, 0x{HEX}u", text)}


def switch_at(words, i):
    """Recover bounded LUI/ADDIU, SLL, ADDU, LW, JR dispatch sequences."""
    if i < 14 or words[i] & 0xfc1fffff != 8 or words[i] == 0x03e00008:
        return None
    reg = (words[i] >> 21) & 31
    if words[i - 1] != 0x8c000000 | (reg << 21) | (reg << 16):
        return None
    add = words[i-2]
    if add & 63 != 0x21 or (add >> 11) & 31 != reg:
        return None
    base_reg = (add >> 16) & 31
    window = words[i-15:i-2]
    def last(mask, value):
        return next((op for op in reversed(window) if op & mask == value), None)
    hi = last(0xffff0000, (0x3c00 | base_reg) << 16)
    lo = last(0xffff0000, (0x2400 | (base_reg << 5) | base_reg) << 16)
    shift = last(0xffe0ffff, (((add >> 21) & 31) << 11) | 0x80)
    if None in (hi, lo, shift):
        return None
    index = (shift >> 16) & 31
    limit = last(0xffff0000, (0x2c01 | (index << 5)) << 16)
    if limit and 0 < (limit & 0xffff) <= 512:
        return ((hi & 0xffff) << 16) + signed16(lo), limit & 0xffff
    return None


def audit(path, overrides):
    data = path.read_bytes()
    magic, _, base, size, payload = struct.unpack_from("<4s4I", data)
    if magic != b"MWo3" or len(data) != 64 + size + payload:
        raise ValueError(f"Invalid overlay {path.name}")
    bank = BANKS / path.stem
    register = (bank / "register_functions.cpp").read_text()
    entries = {int(a, 16) for a in re.findall("// 0x" + HEX, register)}
    entries.update(overrides.get(path.stem, set()) | bank_bindings(path.stem))
    words = struct.unpack(f"<{len(data)//4}I", data)
    stop = base + size + 64
    missing, switches, unresolved = [], [], []
    calls, callbacks = set(), set()

    def check(pc, target, kind):
        if target not in entries:
            missing.append(dict(source=hex(pc), target=hex(target), kind=kind))

    for i in range(32, (size+64)//4):
        pc = base + 4*i
        op = words[i]
        dest = (op & 0x3ffffff) << 2
        if op >> 26 == 3 and base + 128 <= dest < stop:
            calls.add(dest)
            check(pc, dest, "jal")
        if pc % 16 == 0 and op >> 16 == 0x3c04 and words[i+1] in (0x8052678, 0x805267c):
            if words[i+2] >> 16 == 0x2484:
                target = ((op & 0xffff) << 16) + signed16(words[i+2])
                callbacks.update((pc, target))
                check(pc, pc, "callback")
                check(pc, target, "next")
        # Timer registration uses a0 as a callback. Only accept matching
        # LUI/ADDIU pairs immediately around JAL, including its delay slot.
        if op == 0x0c04dd98:
            for low in range(i+1, i-7, -1):
                if words[low] >> 16 != 0x2484:
                    continue
                for high in range(low-1, i-10, -1):
                    if words[high] >> 16 == 0x3c04:
                        target = ((words[high] & 0xffff) << 16) + signed16(words[low])
                        if base + 128 <= target < stop:
                            callbacks.add(target)
                            check(pc, target, "timer")
                        break
                break
        if op & 0xfc1fffff != 8 or op == 0x03e00008:
            continue
        info = switch_at(words, i)
        if not info:
            unresolved.append(hex(pc))
            continue
        table, count = info
        if not stop <= table <= base + len(data) - 4 * count or table % 4:
            unresolved.append(hex(pc))
            continue
        targets = set(struct.unpack_from(f"<{count}I", data, table-base))
        switches.append((pc, table, targets))
    # Any other function address, loaded by code or stored in a table, can be called through a register.
    tables = set()
    for _, table, targets in switches:
        address = table
        while address < base + len(data) and words[(address - base)//4] in targets:
            tables.add(address)
            address += 4
    pointers = [(pc, value, "constant") for pc, value in constants(words[32:(size + 64)//4], base + 128)]
    pointers += [(base + 4*i, words[i], "data") for i in range((size + 64)//4, len(words))
                 if base + 4*i not in tables]
    for pc, target, kind in pointers:
        if base + 128 <= target < stop and is_function(words, (target - base)//4) and not target & 3:
            check(pc, target, kind)
    return bank, entries, calls, callbacks, missing, switches, unresolved


def verify(path, overrides):
    bank, entries, calls, callbacks, missing, switches, unresolved = audit(path, overrides)
    files = sorted((int(f.stem.split("_0x")[-1], 16), f) for f in bank.glob("*_0x*.cpp"))
    for pc, table, targets in switches:
        source = max((f for start, f in files if start <= pc),
                     key=lambda f: int(f.stem.split("_0x")[-1], 16), default=None)
        local = set()
        if source:
            body = source.read_text()
            pos = body.lower().find(f"// {pc:#x}:")
            if pos >= 0:
                # Never borrow labels from the next JR in a nested switch.
                block = body[pos:].split("dispatchGuestBranch", 1)[0]
                block = block.split("switch (jumpTarget)", 1)
                if len(block) == 2:
                    local.update(int(x, 16) for x in re.findall(
                        r"case 0x" + HEX + r"u: goto", block[1].split("}", 1)[0]))
        for target in sorted(targets - entries - local):
            missing.append(dict(source=hex(pc), target=hex(target), kind="switch", table=hex(table)))
    return dict(bank=path.stem, direct_targets=len(calls), callback_entries=len(callbacks),
                switches=len(switches), cases=sum(len(t) for _, _, t in switches),
                missing=missing, unclassified=unresolved)


def main():
    overrides = callback_entries((NATIVE / "game_main.cpp").read_text())
    layout = json.loads((ROOT / "reports/overlay_layout.json").read_text())
    expected = {m["source"]: m["source_sha256"] for m in layout}
    images = {p.name: p for p in (ROOT / "work/original/OVL").glob("*.BIN")}
    if not expected or images.keys() != expected.keys():
        raise ValueError(f"Overlay inventory mismatch: {sorted(images.keys() ^ expected.keys())}")
    results = []
    for name, path in sorted(images.items()):
        if hashlib.sha256(path.read_bytes()).hexdigest() != expected[name]:
            raise ValueError(f"Overlay checksum mismatch: {name}")
        results.append(verify(path, overrides))
    (ROOT / "reports/story_banks.json").write_text(json.dumps(results, indent=2))
    for row in results:
        if row["missing"] or row["unclassified"]:
            print(row["bank"], len(row["missing"]), row["unclassified"],
                  sorted({x["source"] for x in row["missing"]}))
    print(len(results), "banks", sum(r["switches"] for r in results), "switches")
    return int(any(row["missing"] or row["unclassified"] for row in results))


if __name__ == "__main__":
    sys.exit(main())
