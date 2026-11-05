"""Integrate targeted ps2xRecomp output without replacing the existing main table."""
from pathlib import Path
import csv
import json
import re

root = Path(__file__).resolve().parents[1]
directory = root / 'native/generated/main_flow'
ranges = [(int(r['Start'], 16), int(r['End'], 16)) for r in
          csv.DictReader((root / 'native/main.flow.csv').open()) if r['Name'] != 'entry']
registration = (directory / 'register_functions.cpp').read_text()
rows = [(int(address, 16), name) for name, address in re.findall(
    r'g_ps2RecompiledFunctionTable\[\d+\] = (\w+); // 0x([0-9a-fA-F]+)', registration)
    if any(lo <= int(address, 16) < hi for lo, hi in ranges)]
plan = json.loads((root / 'reports/mips_switch_recovery_plan.json').read_text())
registered = dict(rows)
for table in plan:
    for target in table['targets'] + [table['default']]:
        assert target in registered, f'Missing internal case {target:#x}'

# Distinct symbols allow old code and targeted replacements to coexist.
for path in directory.glob('*'):
    if path.suffix not in ('.cpp', '.h') or path.name == 'register_functions.cpp':
        continue
    text = path.read_text()
    text = re.sub(r'\b((?:recovered_|entry_)\w+)', r'bl3_flow_\1', text)
    text = text.replace('<ps2_recompiled_functions.h>', '"ps2_recompiled_functions.h"')
    text = text.replace('<ps2_recompiled_stubs.h>', '"ps2_recompiled_stubs.h"')
    path.write_text(text)
output = root / 'native/flow_bindings.inc'
output.write_text('// Addresses emitted by ps2xRecomp, including case and return continuations.\n' +
                  ''.join(f'BL3_FLOW(0x{address:08x}u, bl3_flow_{name})\n'
                          for address, name in rows))
result = dict(recovered_switch_owners=len(plan), bounded_cases=sum(t['count'] for t in plan),
              registered_entries=len(rows), registered_15738c=registered[0x15738c],
              all_case_and_default_entries_verified=True)
(root / 'reports/mips_flow_integration.json').write_text(json.dumps(result, indent=2))
print(json.dumps(result))
