"""Bind identified public SDK device APIs to implemented native host services."""
import json
from pathlib import Path
import re
import tomllib

ROOT = Path(__file__).resolve().parent
sources = ROOT / 'vendor/PS2Recomp/ps2xRuntime/src/lib/Kernel/Stubs'
implemented = set()
for filename in ['CD.cpp', 'Pad.cpp', 'PAD.cpp', 'MemoryCard.cpp', 'FileIO.cpp', 'MPEG.cpp', 'IPU.cpp']:
    path = sources / filename
    if not path.is_file():
        continue
    text = path.read_text(encoding='utf-8')
    for match in re.finditer(r'\bvoid (\w+)\([^)]*\)\s*\{', text):
        start = match.end()
        depth, end = 1, start
        while depth and end < len(text):
            depth += (text[end] == '{') - (text[end] == '}')
            end += 1
        if depth == 0 and 'TODO_NAMED' not in text[start:end]:
            implemented.add(match[1])
analyzed = tomllib.loads((ROOT / 'main.analyzer.toml').read_text())
rows = []
for selector in analyzed['general']['stubs']:
    name, address = selector.split('@')
    # The upstream IPU initializer embeds addresses from a different game's ELF.
    if name == 'sceIpuInit':
        continue
    if name in implemented and (name.startswith(('sceCd', 'scePad', 'sceMc', 'sceFs', 'sceMpeg', 'sceIpu')) or name in ['sceOpen', 'sceClose', 'sceRead', 'sceWrite', 'sceLseek', 'sceIoctl']):
        rows.append(dict(name=name, address=address))
assert any(r['name'] == 'sceCdRead' for r in rows)
assert any(r['name'] == 'sceMcRead' for r in rows)
lines = ['// SDK pattern matches for this ELF build; only implemented device service bodies are selected.']
lines += [f'BL3_SDK({r["address"]}u, {r["name"]})' for r in rows]
(ROOT / 'reviewed_sdk_bindings.inc').write_text('\n'.join(lines) + '\n')
(ROOT.parent / 'reports/native_sdk_bindings.json').write_text(json.dumps(rows, indent=2))
print(f'{len(rows)} identified device functions bound to host services; TODO bodies excluded')
