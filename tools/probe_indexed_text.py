"""Read-only hypothesis probe: main-engine glyph indices, not confirmed dialogue extraction."""
from pathlib import Path
import json
import re
import struct
from dig_inspect import resources

mapping = json.loads(Path('reports/main_font_map.json').read_text(encoding='utf8'))
characters = {r['index']: r['text'] for r in mapping}
pattern = re.compile(rb'(?:[\x00-\xff]\x00|[\x00-\x79]\x01){8,}')
count = 0
with Path('reports/indexed_text_hypotheses.jsonl').open('w', encoding='utf8') as output:
    for manifest in sorted(Path('work/dig').glob('*/manifest.json')):
        for block in json.loads(manifest.read_text())['entries']:
            path = manifest.parent / block['file']
            data = path.read_bytes()
            for resource in resources(data, block['count']):
                if resource['size'] > 65536:
                    continue
                start = resource['offset']
                blob = data[start:start + resource['size']]
                for match in pattern.finditer(blob):
                    raw = match.group()
                    if len(raw) > 512:
                        continue
                    ids = struct.unpack('<' + str(len(raw) // 2) + 'H', raw)
                    text = ''.join(characters.get(i, '?') for i in ids).strip()
                    if len(set(text)) < 6 or sum('ぁ' <= c <= 'ゖ' for c in text) < 4:
                        continue
                    output.write(json.dumps(dict(block=str(path), resource_id=resource['id'],
                        offset=start + match.start(), text=text, status='unverified glyph-index hypothesis'),
                        ensure_ascii=False) + '\n')
                    count += 1
print(f'{count} unverified glyph-index candidates')
