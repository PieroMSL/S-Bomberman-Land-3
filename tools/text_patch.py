"""Patch reviewed NUL-terminated text candidates inside a new file copy.

Catalog is a JSON array of scanner rows plus target. No pointer relocation.
"""
import argparse
import json
from pathlib import Path
from mgc_text import controls
from ps2tool import digest, save


def build(data, rows):
    result = bytearray(data)
    ranges = []
    for row in rows:
        if row.get('target') is None:
            continue
        off, original = row['offset'], bytes.fromhex(row['hex'])
        end = off + len(original)
        if off < 0 or end >= len(data) or data[off:end] != original or data[end] != 0:
            raise ValueError('Source bytes or NUL boundary mismatch')
        if any(off < b and a < end for a, b in ranges):
            raise ValueError('Overlapping translations')
        ranges.append((off, end))
        source = original.decode('cp932')
        target = row['target']
        if '\0' in target or controls(source) != controls(target):
            raise ValueError('Embedded NUL or control codes changed')
        payload = target.encode('cp932', errors='strict')
        if len(payload) > len(original):
            raise ValueError('Translation exceeds byte budget')
        result[off:end] = payload.ljust(len(original), b'\0')
    if not ranges:
        raise ValueError('No translated entries')
    return result


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('source', type=Path); p.add_argument('catalog', type=Path); p.add_argument('out', type=Path)
    a = p.parse_args()
    try:
        if a.out.exists():
            raise ValueError('Output must not exist')
        data = build(a.source.read_bytes(), json.loads(a.catalog.read_text(encoding='utf-8')))
        a.out.parent.mkdir(parents=True, exist_ok=True)
        with a.out.open('xb') as stream:
            stream.write(data)
        save(str(a.out) + '.json', dict(source_sha256=digest(a.source), output_sha256=digest(a.out)))
        print('Text patched; file size and pointer addresses unchanged')
    except (ValueError, OSError, UnicodeError, KeyError) as error:
        p.exit(1, str(error) + '\n')
