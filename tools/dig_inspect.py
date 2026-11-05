"""Inspect decompressed DIG resource directories without interpreting binary bytes as proven text."""
from pathlib import Path
import collections
import json
import re
import struct

RUN = re.compile(rb'(?:[\x20-\x7e\xa1-\xdf]|[\x81-\x9f\xe0-\xfc][\x40-\x7e\x80-\xfc]){8,}')


def resources(data, count):
    if count < 0 or count * 16 > len(data):
        raise ValueError('resource directory outside block')
    rows = []
    for i in range(count):
        identifier, size, offset, flags = struct.unpack_from('<4I', data, i * 16)
        if offset < count * 16 or offset + size > len(data):
            raise ValueError(f'resource {i} outside block')
        rows.append(dict(index=i, id=identifier, size=size, offset=offset, flags=flags))
    return rows


def inspect(root, output, archive=None):
    counters, failures, blocks, texts = collections.Counter(), [], 0, 0
    with output.open('w', encoding='utf-8') as stream:
        for manifest in sorted(root.glob(f'{archive or "*"}/manifest.json')):
            catalog = json.loads(manifest.read_text(encoding='utf-8'))
            for block in catalog['entries']:
                path = manifest.parent / block['file']
                data = path.read_bytes()
                try:
                    rows = resources(data, block['count'])
                except ValueError as error:
                    failures.append(dict(path=str(path), error=str(error)))
                    continue
                blocks += 1
                for row in rows:
                    start, size = row['offset'], row['size']
                    blob = data[start:start + size]
                    counters[blob[:8].hex()] += 1
                    for match in RUN.finditer(blob):
                        try:
                            text = match.group().decode('cp932')
                        except UnicodeDecodeError:
                            continue
                        kana = sum('\u3041' <= c <= '\u3096' or '\u30a1' <= c <= '\u30fa' for c in text)
                        if kana < 3:
                            continue
                        offset = match.start()
                        record = dict(block=str(path), resource=row, offset=offset, text=text,
                                      nul_terminated=offset + len(match.group()) < size and blob[offset + len(match.group())] == 0,
                                      status='candidate, requires structure and context validation')
                        stream.write(json.dumps(record, ensure_ascii=False) + '\n')
                        texts += 1
    summary = dict(blocks=blocks, candidate_strings=texts, invalid_blocks=failures,
                   common_heads=counters.most_common(40))
    output.with_suffix('.summary.json').write_text(json.dumps(summary, indent=2), encoding='utf-8')
    print(json.dumps(dict(blocks=blocks, candidate_strings=texts, invalid_blocks=len(failures))))


if __name__ == '__main__':
    import argparse
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('root', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--archive', choices=['CDDATA', 'CDDATA0', 'CDDATA1', 'CDDATA2', 'CDDATA4', 'CDDATA5'])
    args = parser.parse_args()
    inspect(args.root, args.output, args.archive)
