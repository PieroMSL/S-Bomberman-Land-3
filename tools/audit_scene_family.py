"""Verify callback/continuation coverage and report unresolved direct edges."""
import json
import re
import zipfile
from pathlib import Path

root = Path(__file__).resolve().parents[1]
native = root / 'native'
bindings = (native / 'flow_bindings.inc').read_text()
flow = {int(pc, 16) for pc in re.findall(r'BL3_FLOW\(0x([0-9a-f]+)u', bindings)}
backup = sorted((root / 'backups').glob('scene_family_*.zip'))[-1]
with zipfile.ZipFile(backup) as archive:
    name = next(name for name in archive.namelist() if name.endswith('flow_bindings.inc'))
    old = {int(pc, 16) for pc in re.findall(r'BL3_FLOW\(0x([0-9a-f]+)u', archive.read(name).decode())}
assert old <= flow, f'Lost {len(old-flow)} existing aliases'
recovery = json.loads((root / 'reports/scene_family_recovered.json').read_text())
callbacks = {item['entry'] for item in recovery['accepted']}
dispatch_table = sorted(item['entry'] for item in recovery['accepted']
                        if any(edge.get('table_address') == 0x2c69b0 for edge in item['candidate_setter_arguments']))
assert callbacks <= flow, f'Unregistered callbacks: {callbacks-flow}'
assert len(dispatch_table) > 10 and {0x26cad0, 0x26d0d0} <= set(dispatch_table)
registered = set(flow)
table = (native / 'generated/main_native/register_functions.cpp').read_text()
registered.update(int(pc, 16) for pc in re.findall(r'// 0x([0-9a-fA-F]+)', table))
base = old | {int(pc, 16) for pc in re.findall(r'// 0x([0-9a-fA-F]+)', table)}
game = (native / 'game_main.cpp').read_text()
scene = game.split('static void installSceneStateBindings', 1)[1].split('\n}', 1)[0]
scene_entries = {int(pc, 16) for pc in re.findall(r'0x([0-9a-fA-F]+)u', scene)}
registered.update(scene_entries)
base.update(scene_entries)
missing = {}
edges = 0
for path in (native / 'generated/main_flow').glob('*.cpp'):
    if path.name == 'register_functions.cpp':
        continue
    text = path.read_text()
    for target, source in re.findall(r'dispatchGuestBranch\(rdram, ctx, 0x([0-9a-fA-F]+)u, 0x([0-9a-fA-F]+)u', text):
        edges += 1
        target = int(target, 16)
        if target not in registered:
            missing.setdefault(hex(target), []).append(hex(int(source, 16)))
result = dict(callbacks=len(callbacks), previous_bindings=len(old), bindings=len(flow),
              newly_registered_callbacks=[hex(pc) for pc in sorted(callbacks-base)],
              registration_families=[hex(pc) for pc in sorted({edge['setter'] for item in recovery['accepted']
                                      for edge in item['candidate_setter_arguments'] if 'setter' in edge})],
              dispatch_table_2c69b0=[hex(pc) for pc in dispatch_table],
              direct_edges=edges, missing_direct_targets=missing,
              observed_target_registered=0x199060 in flow,
              scene_resume_registered=0x265984 in registered,
              dynamic_indirect_targets_exhaustively_verified=False)
(root / 'reports/scene_family_coverage.json').write_text(json.dumps(result, indent=2))
print(json.dumps(result))
if missing:
    raise SystemExit('Targeted generation still has unresolved direct branches.')
