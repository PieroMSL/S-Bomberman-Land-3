#!/usr/bin/env python3
"""Translate a VU1 code image into straight C++ with every pipeline delay resolved at translation time.

usage: gen_vu1_fast.py <image.bin> <hash> <out.inc> [--targets pc,pc,...]

The interpreter (ps2_vu1_core.cpp) spends its time tracking stalls, flag queues and pending writes for every
instruction. Here the same rules run once, in the translator: each block is generated for the pipeline state it is
entered with, so the C++ only contains the arithmetic. What the timing decides is which Q, P, CLIP or MAC value an
instruction sees, and that choice is written into the code. Jumps to an address the translator does not know leave
the function with the VU state written back, and the interpreter continues from there.
"""
import struct, sys
from collections import OrderedDict

BC = 'xyzw'
SIZE = 0x4000

UP1 = {0x28: 'ADD', 0x29: 'MADD', 0x2a: 'MUL', 0x2b: 'MAX', 0x2c: 'SUB', 0x2d: 'MSUB', 0x2e: 'OPMSUB', 0x2f: 'MINI',
       0x1c: 'MUL:q', 0x1d: 'MAX:i', 0x1e: 'MUL:i', 0x1f: 'MINI:i', 0x20: 'ADD:q', 0x21: 'MADD:q', 0x22: 'ADD:i',
       0x23: 'MADD:i', 0x24: 'SUB:q', 0x25: 'MSUB:q', 0x26: 'SUB:i', 0x27: 'MSUB:i'}
for _i, _n in enumerate(('ADD', 'SUB', 'MADD', 'MSUB', 'MAX', 'MINI', 'MUL')):
    for _b in range(4):
        UP1[_i * 4 + _b] = f'{_n}:{_b}'
UP2 = {0x1c: 'MULA:q', 0x1d: 'ABS', 0x1e: 'MULA:i', 0x1f: 'CLIP', 0x20: 'ADDA:q', 0x21: 'MADDA:q', 0x22: 'ADDA:i',
       0x23: 'MADDA:i', 0x24: 'SUBA:q', 0x25: 'MSUBA:q', 0x26: 'SUBA:i', 0x27: 'MSUBA:i', 0x28: 'ADDA', 0x29: 'MADDA',
       0x2a: 'MULA', 0x2c: 'SUBA', 0x2d: 'MSUBA', 0x2e: 'OPMULA', 0x2f: 'NOP', 0x30: 'NOP'}
for _i, _n in enumerate(('ADDA', 'SUBA', 'MADDA', 'MSUBA')):
    for _b in range(4):
        UP2[_i * 4 + _b] = f'{_n}:{_b}'
for _i, _n in enumerate(('ITOF0', 'ITOF4', 'ITOF12', 'ITOF15', 'FTOI0', 'FTOI4', 'FTOI12', 'FTOI15')):
    UP2[16 + _i] = _n
for _b in range(4):
    UP2[24 + _b] = f'MULA:{_b}'
LO = {0: 'LQ', 1: 'SQ', 4: 'ILW', 5: 'ISW', 8: 'IADDIU', 9: 'ISUBIU', 0x10: 'FCEQ', 0x11: 'FCSET', 0x12: 'FCAND',
      0x13: 'FCOR', 0x18: 'FMEQ', 0x1a: 'FMAND', 0x1b: 'FMOR', 0x1c: 'FCGET', 0x20: 'B', 0x21: 'BAL', 0x24: 'JR',
      0x25: 'JALR', 0x28: 'IBEQ', 0x29: 'IBNE', 0x2c: 'IBLTZ', 0x2d: 'IBGTZ', 0x2e: 'IBLEZ', 0x2f: 'IBGEZ'}
LD = {0x30: 'IADD', 0x31: 'ISUB', 0x32: 'IADDI', 0x34: 'IAND', 0x35: 'IOR'}
LS = {0x30: 'MOVE', 0x31: 'MR32', 0x34: 'LQI', 0x35: 'SQI', 0x36: 'LQD', 0x37: 'SQD', 0x38: 'DIV', 0x39: 'SQRT',
      0x3a: 'RSQRT', 0x3b: 'WAITQ', 0x3c: 'MTIR', 0x3d: 'MFIR', 0x3e: 'ILWR', 0x3f: 'ISWR', 0x64: 'MFP', 0x68: 'XTOP',
      0x69: 'XITOP', 0x6c: 'XGKICK', 0x72: 'ELENG', 0x73: 'ERLENG', 0x7a: 'ERCPR', 0x7b: 'WAITP'}
COND = {'IBEQ', 'IBNE', 'IBLTZ', 'IBGTZ', 'IBLEZ', 'IBGEZ'}
JUMP = COND | {'B', 'BAL', 'JR', 'JALR'}
DELAYS_BRANCH = {'IADDIU', 'ISUBIU', 'IADD', 'ISUB', 'IADDI', 'IAND', 'IOR', 'LQI', 'LQD', 'SQI', 'SQD', 'MTIR'}


def sx(v, bits):
    return v - (1 << bits) if v >> (bits - 1) & 1 else v


def lanes(dest):
    """dest field (x = 8 ... w = 1) to component list"""
    return [c for c in range(4) if dest & (8 >> c)]


class Pair:
    pass


def decode(img, pc):
    lo, up = struct.unpack_from('<II', img, pc)
    p = Pair()
    p.pc, p.lo, p.up = pc, lo, up
    p.i, p.e = bool(up >> 31 & 1), bool(up >> 30 & 1)
    f = up & 0x3f
    p.ud, p.uft, p.ufs, p.ufd = up >> 21 & 15, up >> 16 & 31, up >> 11 & 31, up >> 6 & 31
    name = UP2.get((up & 3) | (up >> 4 & 0x7c)) if f >= 0x3c else UP1.get(f)
    p.ok = name is not None
    p.un, _, p.usrc = (name or 'NOP').partition(':')
    # upper reads / write as sets of (reg, component)
    r, w = set(), set()
    d = lanes(p.ud)
    n = p.un
    if n in ('NOP',):
        pass
    elif n == 'CLIP':
        r |= {(p.ufs, c) for c in (0, 1, 2)} | {(p.uft, 3)}
    elif n.startswith(('ITOF', 'FTOI')) or n == 'ABS':
        r |= {(p.ufs, c) for c in d}
        w |= {(p.uft, c) for c in d}
    else:
        r |= {(p.ufs, c) for c in d}
        if p.usrc in ('0', '1', '2', '3'):
            r.add((p.uft, int(p.usrc)))
        elif p.usrc == '':
            r |= {(p.uft, c) for c in ((0, 1, 2) if n.startswith('OPM') else d)}
        if n not in ('ADDA', 'SUBA', 'MULA', 'MADDA', 'MSUBA', 'OPMULA'):
            w |= {(p.ufd, c) for c in d}
    p.uacc = n in ('ADDA', 'SUBA', 'MULA', 'MADDA', 'MSUBA', 'OPMULA')
    p.fmac = p.ud != 0 and n in ('ADD', 'SUB', 'MUL', 'MADD', 'MSUB', 'ADDA', 'SUBA', 'MULA', 'MADDA', 'MSUBA', 'OPMULA', 'OPMSUB')
    p.ur, p.uw = {x for x in r if x[0]}, {x for x in w if x[0]}
    # lower
    p.ln = 'NOP'
    p.lr, p.lw, p.vr, p.vw = set(), set(), set(), 0
    p.vflat, p.vilat = 4, 1
    p.d, p.ft, p.fs, p.fd = lo >> 21 & 15, lo >> 16 & 31, lo >> 11 & 31, lo >> 6 & 31
    p.it, p.is_, p.id = p.ft & 15, p.fs & 15, p.fd & 15
    p.i11, p.i5, p.i24 = sx(lo & 0x7ff, 11), sx(lo >> 6 & 31, 5), lo & 0xffffff
    p.i15 = (lo >> 10 & 0x7800) | (lo & 0x7ff)
    p.fsf, p.ftf = lo >> 21 & 3, lo >> 23 & 3
    if p.i or lo in (0, 0x8000033c):
        return p
    o = lo >> 25
    if o == 0x40:
        g = lo & 0x3f
        n = LS.get((lo & 3) | (lo >> 4 & 0x7c)) if g >= 0x3c else LD.get(g)
    else:
        n = LO.get(o)
    if n is None:
        p.ok = False
        return p
    p.ln = n
    d = lanes(p.d)
    if n == 'LQ':
        p.vr, p.lw = {p.is_}, {(p.ft, c) for c in d}
    elif n == 'SQ':
        p.vr, p.lr = {p.it}, {(p.fs, c) for c in d}
    elif n in ('ILW', 'ILWR'):
        p.vr, p.vw, p.vilat = {p.is_}, p.it, 4
    elif n in ('ISW', 'ISWR'):
        p.vr = {p.is_, p.it}
    elif n in ('IADDIU', 'ISUBIU', 'IADDI', 'FMEQ', 'FMAND', 'FMOR'):
        p.vr, p.vw = {p.is_}, p.it
    elif n in ('FCEQ', 'FCAND', 'FCOR'):
        p.vw = 1
    elif n in ('FCGET', 'XTOP', 'XITOP', 'BAL'):
        p.vw = p.it
    elif n == 'JR' or n == 'XGKICK':
        p.vr = {p.is_}
    elif n == 'JALR':
        p.vr, p.vw = {p.is_}, p.it
    elif n in ('IBEQ', 'IBNE'):
        p.vr = {p.is_, p.it}
    elif n in COND:
        p.vr = {p.is_}
    elif n in ('IADD', 'ISUB', 'IAND', 'IOR'):
        p.vr, p.vw = {p.is_, p.it}, p.id
    elif n == 'MOVE':
        p.lr, p.lw = {(p.fs, c) for c in d}, {(p.ft, c) for c in d}
    elif n == 'MR32':
        p.lr, p.lw = {(p.fs, c) for c in range(4)}, {(p.ft, c) for c in d}
    elif n in ('LQI', 'LQD'):
        p.vr, p.vw, p.lw = {p.is_}, p.is_, {(p.ft, c) for c in d}
    elif n in ('SQI', 'SQD'):
        p.vr, p.vw, p.lr = {p.it}, p.it, {(p.fs, c) for c in d}
    elif n in ('DIV', 'RSQRT'):
        p.lr = {(p.fs, p.fsf), (p.ft, p.ftf)}
    elif n == 'SQRT':
        p.lr = {(p.ft, p.ftf)}
    elif n == 'MTIR':
        p.lr, p.vw = {(p.fs, p.fsf)}, p.it
    elif n == 'MFIR':
        p.vr, p.lw = {p.is_}, {(p.ft, c) for c in d}
    elif n == 'MFP':
        p.lw = {(p.ft, c) for c in d}
    elif n == 'ERCPR':
        p.lr = {(p.fs, p.fsf)}
    elif n in ('ELENG', 'ERLENG'):
        p.lr = {(p.fs, c) for c in range(3)}
    p.lr = {x for x in p.lr if x[0]}
    p.lw = {x for x in p.lw if x[0]}
    p.vr.discard(0)
    if p.uw and p.lw and next(iter(p.uw))[0] == next(iter(p.lw))[0]:
        p.lw = set()  # the upper result wins, the lower write is dropped
        p.ldrop = True
    return p


class State:
    """Pipeline state relative to the cycle the next pair would issue at."""
    __slots__ = ('vf', 'vi', 'q', 'p', 'eres', 'clip', 'mac', 'bk')

    def __init__(self):
        self.vf, self.vi, self.q, self.p, self.eres, self.clip, self.mac, self.bk = {}, {}, 0, 0, 0, (), (), 0

    def copy(self):
        s = State()
        s.vf, s.vi = dict(self.vf), dict(self.vi)
        s.q, s.p, s.eres, s.clip, s.mac, s.bk = self.q, self.p, self.eres, self.clip, self.mac, self.bk
        return s

    def key(self):
        return (tuple(sorted(self.vf.items())), tuple(sorted(self.vi.items())), self.q, self.p, self.eres, self.clip,
                self.mac, self.bk)

    def advance(self, n):
        """returns the commits ('q'/'p') that became visible"""
        out = []
        if n <= 0:
            return out
        self.vf = {k: v - n for k, v in self.vf.items() if v > n}
        self.vi = {k: v - n for k, v in self.vi.items() if v > n}
        for a in ('q', 'p'):
            v = getattr(self, a)
            if v:
                v = v - n
                if v <= 0:
                    out.append(a)
                    v = 0
                setattr(self, a, v)
        self.eres = max(0, self.eres - n)
        self.clip = tuple(a + n for a in self.clip if a + n < 4)
        self.mac = tuple(a + n for a in self.mac if a + n < 4)
        return out


def mask(dest_lanes):
    return sum(1 << c for c in dest_lanes)


class Gen:
    def __init__(self, img, entries, targets):
        self.img = img
        self.pairs = {pc: decode(img, pc) for pc in range(0, SIZE, 8)}
        self.entries, self.targets = entries, targets
        self.continuations = set()  # where MSCNT resumes: the pair after each E-bit delay slot
        self.blocks = OrderedDict()
        self.work = []
        self.warn = []
        self.leaders = set(entries) | set(targets)
        for p in self.pairs.values():
            if p.ln in COND or p.ln in ('B', 'BAL'):
                self.leaders.add((p.pc + 8 + p.i11 * 8) & 0x3fff)
        self.jump_used = False

    def label(self, pc, st):
        k = (pc, st.key())
        if k not in self.blocks:
            self.blocks[k] = None
            self.work.append((k, st.copy()))
        return k

    # ---- expressions
    def vf(self, r):
        return 'kVf0' if r == 0 else f'vf{r}'

    def vi(self, r):
        return '0' if r == 0 else f'vi{r}'

    def operand(self, r, comps, dirty):
        v = self.vf(r)
        return f'cl({v})' if r and any(dirty.get((r, c), True) for c in comps) else v

    def splat(self, r, c, dirty):
        v = f'_mm_shuffle_ps({self.vf(r)}, {self.vf(r)}, 0x{c * 0x55:02x})'
        return f'cl({v})' if r and dirty.get((r, c), True) else v

    def assign(self, var, value, comps):
        if len(comps) == 4:
            return f'{var} = {value};'
        return f'{var} = _mm_blend_ps({var}, {value}, {mask(comps)});'

    def upper(self, p, dirty):
        """returns (statements before the lower, statements after the lower, new dirty info)"""
        n, d = p.un, lanes(p.ud)
        pre, post, nd = [], [], {}
        if n == 'NOP' or (not d and n != 'CLIP'):
            return pre, post, nd
        if n == 'CLIP':
            pre.append(f'const uint32_t clipNew = ((c0 << 6) | clipFlags({self.vf(p.ufs)}, {self.vf(p.uft)})) & 0xFFFFFFu; '
                       'c4 = c3; c3 = c2; c2 = c1; c1 = c0; c0 = clipNew;')
            return pre, post, nd
        if n.startswith('ITOF'):
            k = {'0': None, '4': '1.0f / 16.0f', '12': '1.0f / 4096.0f', '15': '1.0f / 32768.0f'}[n[4:]]
            e = f'_mm_cvtepi32_ps(_mm_castps_si128({self.vf(p.ufs)}))'
            if k:
                e = f'_mm_mul_ps({e}, _mm_set1_ps({k}))'
            dst, dirt = p.uft, False
        elif n.startswith('FTOI'):
            k = {'0': '1.0f', '4': '16.0f', '12': '4096.0f', '15': '32768.0f'}[n[4:]]
            e = f'ftoi({self.operand(p.ufs, d, dirty)}, {k})'
            dst, dirt = p.uft, True
        elif n == 'ABS':
            e = f'_mm_and_ps(flush({self.operand(p.ufs, d, dirty)}), _mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF)))'
            dst, dirt = p.uft, False
        else:
            a = self.operand(p.ufs, d, dirty)
            if p.usrc in ('0', '1', '2', '3'):
                b = self.splat(p.uft, int(p.usrc), dirty)
            elif p.usrc == 'q':
                b = '_mm_set1_ps(q)'
            elif p.usrc == 'i':
                b = '_mm_set1_ps(fi)'
            else:
                b = self.operand(p.uft, (0, 1, 2) if n.startswith('OPM') else d, dirty)
            base = n[:-1] if n in ('ADDA', 'SUBA', 'MULA', 'MADDA', 'MSUBA') else n
            if base == 'ADD':
                e = f'_mm_add_ps({a}, {b})'
            elif base == 'SUB':
                e = f'_mm_sub_ps({a}, {b})'
            elif base == 'MUL':
                e = f'_mm_mul_ps({a}, {b})'
            elif base == 'MADD':
                e = f'madd(acc, {a}, {b})'
            elif base == 'MSUB':
                e = f'msub(acc, {a}, {b})'
            elif base == 'MAX':
                e = f'_mm_max_ps(flush({a}), flush({b}))'
            elif base == 'MINI':
                e = f'_mm_min_ps(flush({a}), flush({b}))'
            else:
                l, r = f'_mm_shuffle_ps({a}, {a}, 0xC9)', f'_mm_shuffle_ps({b}, {b}, 0xD2)'
                x = f'msub(acc, {l}, {r})' if n == 'OPMSUB' else f'_mm_mul_ps({l}, {r})'
                e = f'_mm_blend_ps({x}, _mm_setzero_ps(), 8)' if 3 in d else x
            dst, dirt = p.ufd, False
        pre.append(f'const __m128 u = {e};')
        if p.fmac:
            pre.append(f'm4 = m3; m3 = m2; m2 = m1; m1 = m0; m0 = macFlags(u, {mask(d)});')
        if p.uacc:
            pre.append(self.assign('acc', 'u', d))
        elif dst:
            post.append(self.assign(f'vf{dst}', 'u', d))
            nd = {(dst, c): dirt for c in d}
        return pre, post, nd

    def lower(self, p, st, dirty):
        n, d = p.ln, lanes(p.d)
        s, nd = [], {}
        A = lambda reg, imm: f'vuData + ((static_cast<uint32_t>({self.vi(reg)} + {imm}) << 4) & 0x3FF0u)'
        comp = next((c for c in range(4) if p.d & (8 >> c)), 3)
        if n == 'NOP' or n in JUMP or n in ('WAITQ', 'WAITP'):
            return s, nd
        drop = getattr(p, 'ldrop', False)

        def setvf(value, dirt):
            if p.ft and d and not drop:
                s.append(self.assign(f'vf{p.ft}', value, d))
                for c in d:
                    nd[(p.ft, c)] = dirt(c) if callable(dirt) else dirt

        def setvi(reg, value):
            if reg:
                s.append(f'vi{reg} = {value};')

        def store(addr, reg):
            v = self.vf(reg)
            if len(d) == 4:
                s.append(f'_mm_storeu_ps(reinterpret_cast<float *>({addr}), {v});')
            elif d:
                s.append(f'{{ float *at = reinterpret_cast<float *>({addr}); '
                         f'_mm_storeu_ps(at, _mm_blend_ps(_mm_loadu_ps(at), {v}, {mask(d)})); }}')

        clip = 'c%d' % len(st.clip)
        mac = 'm%d' % len(st.mac)
        if n == 'LQ':
            setvf(f'_mm_loadu_ps(reinterpret_cast<const float *>({A(p.is_, p.i11)}))', True)
        elif n == 'SQ':
            store(A(p.it, p.i11), p.fs)
        elif n in ('LQI', 'LQD'):
            if n == 'LQD':
                setvi(p.is_, f'static_cast<int16_t>(vi{p.is_} - 1)')
            setvf(f'_mm_loadu_ps(reinterpret_cast<const float *>({A(p.is_, 0)}))', True)
            if n == 'LQI':
                setvi(p.is_, f'static_cast<int16_t>(vi{p.is_} + 1)')
        elif n in ('SQI', 'SQD'):
            if n == 'SQD':
                setvi(p.it, f'static_cast<int16_t>(vi{p.it} - 1)')
            store(A(p.it, 0), p.fs)
            if n == 'SQI':
                setvi(p.it, f'static_cast<int16_t>(vi{p.it} + 1)')
        elif n in ('ILW', 'ILWR'):
            setvi(p.it, f'*reinterpret_cast<const int16_t *>({A(p.is_, p.i11 if n == "ILW" else 0)} + {comp * 4})')
        elif n in ('ISW', 'ISWR'):
            s.append(f'{{ uint32_t *at = reinterpret_cast<uint32_t *>({A(p.is_, p.i11 if n == "ISW" else 0)}); ' +
                     ' '.join(f'at[{c}] = static_cast<uint16_t>({self.vi(p.it)});' for c in d) + ' }')
        elif n == 'IADDIU':
            setvi(p.it, f'static_cast<int16_t>({self.vi(p.is_)} + {p.i15})')
        elif n == 'ISUBIU':
            setvi(p.it, f'static_cast<int16_t>({self.vi(p.is_)} - {p.i15})')
        elif n == 'IADDI':
            setvi(p.it, f'static_cast<int16_t>({self.vi(p.is_)} + {p.i5})')
        elif n in ('IADD', 'ISUB'):
            setvi(p.id, f'static_cast<int16_t>({self.vi(p.is_)} {"+" if n == "IADD" else "-"} {self.vi(p.it)})')
        elif n in ('IAND', 'IOR'):
            setvi(p.id, f'{self.vi(p.is_)} {"&" if n == "IAND" else "|"} {self.vi(p.it)}')
        elif n == 'FCEQ':
            setvi(1, f'{clip} == 0x{p.i24:x}u ? 1 : 0')
        elif n == 'FCAND':
            setvi(1, f'({clip} & 0x{p.i24:x}u) != 0u ? 1 : 0')
        elif n == 'FCOR':
            setvi(1, f'({clip} | 0x{p.i24:x}u) == 0xFFFFFFu ? 1 : 0')
        elif n == 'FCGET':
            setvi(p.it, f'static_cast<int32_t>({clip} & 0xFFFu)')
        elif n == 'FCSET':
            if p.un == 'CLIP':
                s.append(f'c0 = 0x{p.i24:x}u;')
            else:
                s.append(f'c4 = c3; c3 = c2; c2 = c1; c1 = c0; c0 = 0x{p.i24:x}u;')
        elif n in ('FMAND', 'FMOR', 'FMEQ'):
            # m0 already holds this pair's own upper result, so skip it as well
            v = f'static_cast<uint32_t>(static_cast<uint16_t>({self.vi(p.is_)}))'
            setvi(p.it, {'FMAND': f'static_cast<int32_t>({mac} & {v})', 'FMOR': f'static_cast<int32_t>({mac} | {v})',
                         'FMEQ': f'{mac} == {v} ? 1 : 0'}[n])
        elif n == 'MOVE':
            setvf(self.vf(p.fs), lambda c: bool(p.fs) and dirty.get((p.fs, c), True))
        elif n == 'MR32':
            v = self.vf(p.fs)
            setvf(f'_mm_shuffle_ps({v}, {v}, 0x39)', lambda c: bool(p.fs) and dirty.get((p.fs, (c + 1) & 3), True))
        elif n == 'MTIR':
            setvi(p.it, f'lane16<{p.fsf}>({self.vf(p.fs)})')
        elif n == 'MFIR':
            setvf(f'_mm_castsi128_ps(_mm_set1_epi32(static_cast<int16_t>({self.vi(p.is_)})))', True)
        elif n == 'MFP':
            setvf('_mm_set1_ps(fp)', False)
        elif n == 'DIV':
            s.append(f'qNext = vuDiv({self.splat(p.fs, p.fsf, dirty)}, {self.splat(p.ft, p.ftf, dirty)});')
        elif n == 'SQRT':
            s.append(f'qNext = vuSqrt({self.splat(p.ft, p.ftf, dirty)});')
        elif n == 'RSQRT':
            s.append(f'qNext = vuRsqrt({self.splat(p.fs, p.fsf, dirty)}, {self.splat(p.ft, p.ftf, dirty)});')
        elif n == 'ERCPR':
            s.append(f'pNext = vuRcp({self.splat(p.fs, p.fsf, dirty)});')
        elif n in ('ELENG', 'ERLENG'):
            s.append(f'pNext = vuLength({self.operand(p.fs, (0, 1, 2), dirty)}, {"true" if n == "ERLENG" else "false"});')
        elif n in ('XTOP', 'XITOP'):
            setvi(p.it, f'static_cast<int32_t>(s.{"top" if n == "XTOP" else "itop"} & 0x3FFu)')
        elif n == 'XGKICK':
            if st.q or st.p or st.clip or st.mac:
                self.warn.append(f'XGKICK at {p.pc:04x} with q={st.q} p={st.p} clip={st.clip} mac={len(st.mac)}')
            s.append(f'kick(ctx, static_cast<uint32_t>(static_cast<uint16_t>({self.vi(p.is_)})));')
        else:
            raise SystemExit(f'unhandled lower {n} at {p.pc:04x}')
        return s, nd

    def block(self, pc, st, dirty):
        """Translate from pc. Returns (lines, successors, pairs, cycles, dirty at the end)."""
        st, dirty = st.copy(), dict(dirty)
        out, succ, npairs, cycles = [], [], 0, 0
        jump, ending, first = None, False, True
        while True:
            p = self.pairs[pc]
            if not p.ok:
                out.append(f'exitPc = 0x{pc:x}u; goto leave;')
                return out, succ, npairs, cycles, dirty
            if not first and jump is None and not ending and pc in self.leaders:
                k = self.label(pc, st)
                succ.append(k)
                out.append(('goto', k, npairs, cycles, False))
                return out, succ, npairs, cycles, dirty
            first = False
            # stall
            wait = 0
            for a in p.ur | p.lr:
                wait = max(wait, st.vf.get(a, 0))
            for a in p.vr:
                wait = max(wait, st.vi.get(a, 0))
            if p.ln in ('DIV', 'SQRT', 'RSQRT', 'WAITQ'):
                wait = max(wait, st.q)
            if p.ln in ('ERCPR', 'ELENG', 'ERLENG'):
                wait = max(wait, st.eres)
            if p.ln == 'WAITP':
                wait = max(wait, st.p, st.eres)
            line = []
            for a in st.advance(wait):
                line.append(f'{"q" if a == "q" else "fp"} = {a}Next;')
            cycles += wait
            visible = st.copy()  # what the lower instruction sees: flag results issued before this pair
            pre, post, nu = self.upper(p, dirty)
            # The upper rolls the flag history before the lower reads it: account for its own entry.
            if p.un == 'CLIP':
                visible.clip = visible.clip + (0,)
            if p.fmac:
                visible.mac = visible.mac + (0,)
            bkreg, newbk = st.bk, 0
            if p.ln in JUMP:
                jump = p
                rd = lambda r: '0' if r == 0 else ('viOld' if r == bkreg else f'vi{r}')
                cmp_ = {'IBEQ': '==', 'IBNE': '!=', 'IBLTZ': '<', 'IBGTZ': '>', 'IBLEZ': '<=', 'IBGEZ': '>='}
                if p.ln in COND:
                    rhs = f'static_cast<int16_t>({rd(p.it)})' if p.ln in ('IBEQ', 'IBNE') else '0'
                    pre.append(f'taken = static_cast<int16_t>({rd(p.is_)}) {cmp_[p.ln]} {rhs};')
                elif p.ln in ('JR', 'JALR'):
                    pre.append(f'jump = (static_cast<uint32_t>(static_cast<uint16_t>({self.vi(p.is_)})) << 3) & 0x3FFFu;')
                if p.ln in ('BAL', 'JALR') and p.it:
                    pre.append(f'vi{p.it} = {(p.pc + 16) // 8};')
            if p.ln in DELAYS_BRANCH and p.vw:
                newbk = p.vw
                if any(self.pairs[q].ln in COND and p.vw in self.pairs[q].vr for q in self.nexts(p, jump)):
                    pre.append(f'viOld = vi{p.vw};')
                else:
                    newbk = 0
            low, nl = self.lower(p, visible, dirty)
            if p.i:
                bits = p.lo
                e = bits >> 23 & 0xff
                bits = bits & 0x80000000 if e == 0 else ((bits & 0x80000000) | 0x7f7fffff if e == 0xff else bits)
                post.append(f'fi = bitsToFloat(0x{bits:08x}u);')
            body = ' '.join(line + (['{'] + pre + low + post + ['}'] if pre else low + post))
            if body:
                out.append(f'{body} // {p.pc:04x}')
            dirty.update(nl)
            dirty.update(nu)
            # results
            for a in p.lw:
                st.vf[a] = 4
            for a in p.uw:
                st.vf[a] = 4
            if p.vw:
                st.vi[p.vw] = p.vilat
            if p.ln in ('DIV', 'SQRT'):
                st.q = 7
            elif p.ln == 'RSQRT':
                st.q = 13
            elif p.ln in ('ERCPR', 'ELENG', 'ERLENG'):
                st.p = {'ERCPR': 12, 'ELENG': 18, 'ERLENG': 24}[p.ln]
                st.eres = st.p - 1
            if p.un == 'CLIP' or p.ln == 'FCSET':
                st.clip = st.clip + (0,)
            if p.fmac:
                st.mac = st.mac + (0,)
            st.bk = newbk
            npairs += 1
            cycles += 1
            tail = [f'{"q" if a == "q" else "fp"} = {a}Next;' for a in st.advance(1)]
            if tail:
                out.append(' '.join(tail))
            was_delay = jump is not None and jump is not p
            if ending:
                if st.q:
                    out.append('q = qNext;')
                if st.p:
                    out.append('fp = pNext;')
                npc = (pc + 8) & 0x3fff
                self.continuations.add(npc)
                out.append(f'cyc += {npairs}; exitPc = 0x{npc:x}u; ended = true; goto leave;')
                return out, succ, npairs, cycles, dirty
            if p.e:
                ending = True
            if was_delay:
                fall = (pc + 8) & 0x3fff
                if jump.ln in ('JR', 'JALR'):
                    self.jump_used = True
                    if st.q or st.p:
                        self.warn.append(f'{jump.ln} at {jump.pc:04x} with q={st.q} p={st.p}')
                        out.append('q = qNext;' if st.q else 'fp = pNext;')
                    if st.clip or st.mac or st.bk:
                        self.warn.append(f'{jump.ln} at {jump.pc:04x} with clip={st.clip} mac={len(st.mac)} bk={st.bk}')
                    out.append(f'cyc += {npairs}; goto dispatch;')
                    return out, succ, npairs, cycles, dirty
                target = (jump.pc + 8 + jump.i11 * 8) & 0x3fff
                if jump.ln in COND:
                    k = self.label(target, st)
                    succ.append(k)
                    out.append(('if', k, npairs, cycles, target <= jump.pc))
                    k = self.label(fall, st)
                    succ.append(k)
                    out.append(('goto', k, npairs, cycles, False))
                else:
                    k = self.label(target, st)
                    succ.append(k)
                    out.append(('goto', k, npairs, cycles, target <= jump.pc))
                return out, succ, npairs, cycles, dirty
            pc = (pc + 8) & 0x3fff

    def nexts(self, p, jump):
        """pairs that can issue right after p (for the branch that would read the old VI value)"""
        if jump is None or jump is p:
            return [(p.pc + 8) & 0x3fff]
        if jump.ln in ('JR', 'JALR'):
            return list(self.targets)
        return [(jump.pc + 8 + jump.i11 * 8) & 0x3fff, (p.pc + 8) & 0x3fff]

    def run(self):
        roots = [self.label(pc, State()) for pc in sorted(set(self.entries) | set(self.targets))]
        states, info = {}, {}
        while self.work:
            k, st = self.work.pop()
            states[k] = st
            info[k] = self.block(k[0], st, {})
            if len(states) > 60000:
                raise SystemExit('too many blocks')
        # Forward data flow: which VF lanes can hold Inf/NaN bit patterns (loaded or integer data).
        entry = {k: {} for k in states}  # missing = clean
        full = {(r, c): True for r in range(1, 32) for c in range(4)}
        work = list(roots)
        for k in roots:
            entry[k] = dict(full)
        seen = set(roots)
        while work:
            k = work.pop()
            d = {x: False for x in full}
            d.update(entry[k])
            res = self.block(k[0], states[k], d)
            for t in res[1]:
                e, changed = entry[t], t not in seen
                for x, v in res[4].items():
                    if v and not e.get(x, False):
                        e[x] = changed = True
                if changed:
                    seen.add(t)
                    work.append(t)
        self.warn = []
        self.final = OrderedDict()
        for k in states:
            d = {x: False for x in full}
            d.update(entry[k])
            self.final[k] = self.block(k[0], states[k], d)
        return roots

    def emit(self, name):
        roots = self.run()
        ids = {k: f'L{k[0]:04x}_{i}' for i, k in enumerate(self.final)}
        o = []
        w = o.append
        w('// Generated by tools/gen_vu1_fast.py. Do not edit; contains a translation of the disc\'s VU1 microcode.')
        w(f'static bool {name}(VU1State &s, uint8_t *vuData, void *ctx, Vu1KickFn kick, uint64_t &pairs)')
        w('{')
        for r in range(1, 32):
            w(f'    __m128 vf{r} = _mm_loadu_ps(s.vf[{r}]);')
        for r in range(1, 16):
            w(f'    int32_t vi{r} = s.vi[{r}];')
        w('    const __m128 kVf0 = _mm_setr_ps(0.0f, 0.0f, 0.0f, 1.0f);')
        w('    __m128 acc = cl(_mm_loadu_ps(s.acc));')
        w('    float q = s.q, qNext = s.q, fp = s.p, pNext = s.p, fi = s.i;')
        w('    uint32_t c0 = s.clip & 0xFFFFFFu, c1 = c0, c2 = c0, c3 = c0, c4 = c0;')
        w('    uint32_t m0 = s.mac, m1 = m0, m2 = m0, m3 = m0, m4 = m0;')
        w('    int32_t viOld = 0; bool taken = false, ended = false;')
        w('    uint32_t jump = s.pc & 0x3FFFu, exitPc = 0u; uint64_t cyc = 0u;')
        w('dispatch:')
        w('    switch (jump)')
        w('    {')
        for k in roots:
            w(f'    case 0x{k[0]:x}u: goto {ids[k]};')
        w('    default: exitPc = jump; goto leave;')
        w('    }')
        for k, (lines, *_rest) in self.final.items():
            w(f'{ids[k]}:')
            for l in lines:
                if isinstance(l, tuple):
                    kind, t, n, _c, back = l
                    if kind == 'if':
                        w(f'    cyc += {n};')
                        if back:
                            w(f'    if (taken) {{ if (cyc < kPairLimit) goto {ids[t]}; exitPc = 0x{t[0]:x}u; goto leave; }}')
                        else:
                            w(f'    if (taken) goto {ids[t]};')
                        counted = True
                    else:
                        if not any(isinstance(x, tuple) and x[0] == 'if' for x in lines):
                            w(f'    cyc += {n};')
                        if back:
                            w(f'    if (cyc >= kPairLimit) {{ exitPc = 0x{t[0]:x}u; goto leave; }}')
                        w(f'    goto {ids[t]};')
                else:
                    w('    ' + l)
        w('leave:')
        for r in range(1, 32):
            w(f'    _mm_storeu_ps(s.vf[{r}], vf{r});')
        for r in range(1, 16):
            w(f'    s.vi[{r}] = vi{r};')
        w('    _mm_storeu_ps(s.acc, acc);')
        w('    s.q = q; s.p = fp; s.i = fi; s.clip = c0; s.mac = m0; s.pc = exitPc; pairs += cyc;')
        w('    (void)c3; (void)c4; (void)m3; (void)m4; (void)viOld; (void)pNext; (void)kick;')
        w('    return ended;')
        w('}')
        return '\n'.join(o) + '\n'


def main():
    img = open(sys.argv[1], 'rb').read()
    out = sys.argv[3]
    pairs = {pc: decode(img, pc) for pc in range(0, SIZE, 8)}
    # Program entries: the jump table at the start of the image. Return addresses: every BAL/JALR.
    entries = list(range(0, 0x400, 0x10))
    targets = {(p.pc + 16) & 0x3fff for p in pairs.values() if p.ln in ('BAL', 'JALR')}
    # JR through a register loaded with a constant (IADDIU reg, vi0, address / 8).
    regs = {p.is_ for p in pairs.values() if p.ln in ('JR', 'JALR')}
    targets |= {p.i15 * 8 for p in pairs.values()
                if p.ln == 'IADDIU' and p.is_ == 0 and p.it in regs and 0x40 <= p.i15 < 0x800}
    if '--targets' in sys.argv:
        targets |= {int(x, 16) for x in sys.argv[sys.argv.index('--targets') + 1].split(',')}
    explicit = '--entries' in sys.argv
    if explicit:  # images started at a few known addresses and resumed with MSCNT
        entries = [int(x, 16) for x in sys.argv[sys.argv.index('--entries') + 1].split(',')]
    while True:
        g = Gen(img, entries, sorted(targets))
        text = g.emit('vu1Fast_' + sys.argv[2])
        missing = g.continuations - set(entries) - targets
        if not explicit or not missing:
            break
        entries = sorted(set(entries) | missing)
    open(out, 'w', newline='\n').write(text)
    print(f'blocks={len(g.final)} pairs={sum(x[2] for x in g.final.values())} bytes={len(text)} targets={len(targets)}')
    for x in sorted(set(g.warn)):
        print('warning:', x)


if __name__ == '__main__':
    main()
