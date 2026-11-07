"""Merge Ghidra-confirmed callback families into the existing targeted generation."""
import csv
import json
import re
import tomllib
from pathlib import Path

root = Path(__file__).resolve().parents[1]
native = root / 'native'
recovery = json.loads((root / 'reports/scene_family_recovered.json').read_text())
assert not recovery['rejected'], recovery['rejected']
confirmed = {item['entry'] for item in recovery['accepted']}
assert {0x199060, 0x1c7760, 0x26cad0, 0x26d0d0} <= confirmed
path = native / 'main.flow.csv'
with path.open() as stream:
    existing = list(csv.DictReader(stream))
with (native / 'main.scene_callbacks.csv').open() as stream:
    added = list(csv.DictReader(stream))
ranges = {(int(row['Start'], 0), int(row['End'], 0)): row for row in existing}
for row in added:
    lo, hi = int(row['Start'], 0), int(row['End'], 0)
    assert lo % 4 == hi % 4 == 0 and 0 < hi - lo <= 32768
    if not any(a <= lo and hi <= b for a, b in ranges):
        ranges[lo, hi] = row
config = native / 'main.flow.native.toml'
text = config.read_text()
entries = {int(value, 0) for value in tomllib.loads(text)['general']['entry_points']}
entries.update(confirmed)
entries.update(lo for lo, hi in ranges if lo != 0x100008)
text = re.sub(r'^entry_points = .*$', 'entry_points = ' + json.dumps([hex(pc) for pc in sorted(entries)]), text, flags=re.M)
assert set(tomllib.loads(text)['general']['stubs']) == set(tomllib.loads(config.read_text())['general']['stubs'])
with path.open('w', newline='') as stream:
    writer = csv.DictWriter(stream, fieldnames=['Name', 'Start', 'End', 'Size'])
    writer.writeheader()
    writer.writerows(ranges[key] for key in sorted(ranges))
config.write_text(text)
print(json.dumps(dict(confirmed_callbacks=len(confirmed), old_ranges=len(existing), merged_ranges=len(ranges), entry_points=len(entries))))
