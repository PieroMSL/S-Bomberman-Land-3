"""Read-only focused probes for the supplied Bomberman Land 3 disc."""
from pathlib import Path
import json
import re
import struct
from ps2tool import save

ROOT = Path(__file__).resolve().parents[1]
original = ROOT / 'work/original'
report = {}
for name in ['MSG.MGC', 'FONT.MRG', 'DFPOP1W9.18G', 'DFPOP1W9.24G', 'CDDATA5.DIG']:
    data = (original / name).read_bytes()
    report[name] = {'head_hex': data[:192].hex(' ')}
    if name.endswith('.MGC'):
        text = data.decode('cp932')
        (ROOT / 'reports/MSG.original.txt').write_text(text, encoding='utf-8')
        report[name].update(lines=len(text.splitlines()), sample=text[:600])
for name in ['SLPM_626.43', 'BATTLES.ELF']:
    data = (original / name).read_bytes()
    shoff = struct.unpack_from('<I', data, 32)[0]
    shsize, shnum, shstr = struct.unpack_from('<HHH', data, 46)
    sections = [struct.unpack_from('<10I', data, shoff + i * shsize) for i in range(shnum)]
    strings = data[sections[shstr][4]:sections[shstr][4] + sections[shstr][5]]
    names = [strings[s[0]:].split(b'\0')[0].decode('ascii') for s in sections]
    symbols = []
    for section in sections:
        if section[1] not in (2, 11):
            continue
        link = sections[section[6]]
        table = data[link[4]:link[4] + link[5]]
        for off in range(section[4], section[4] + section[5], section[9] or 16):
            idx, value, size, info, other, shindex = struct.unpack_from('<IIIBBH', data, off)
            name_raw = table[idx:].split(b'\0')[0].decode('ascii', errors='replace')
            symbols.append({'name': name_raw, 'address': hex(value), 'size': size, 'type': info & 15})
    save(ROOT / ('reports/' + name + '.symbols.json'), symbols)
    ascii_strings = [m.group().decode('ascii') for m in re.finditer(rb'[\x20-\x7e]{5,}', data)]
    keywords = re.compile(r'padRead|scePad|SyncV|sceGs|sceDma|main|RenderWare|rw[A-Z]|\.dig|\.mgc|font|\.bin', re.I)
    report[name] = {'sections': names, 'symbol_count': len(symbols),
                    'interesting_symbols': [s for s in symbols if keywords.search(s['name'])][:60],
                    'interesting_strings': [s for s in ascii_strings if keywords.search(s)][:60]}
save(ROOT / 'reports/probe.json', report)
print(json.dumps(report, ensure_ascii=False, indent=2))
