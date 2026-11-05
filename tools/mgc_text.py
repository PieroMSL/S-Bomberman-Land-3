"""Export keyed CP932 TSV messages; reinsert within each original byte budget."""
import argparse
import json
from pathlib import Path
import re
from ps2tool import digest, save


def records(data):
    rows = []
    offset = 0
    for line in data.splitlines(keepends=True):
        body = line.rstrip(b'\r\n')
        if b'\t' in body:
            key, text = body.split(b'\t', 1)
            rows.append(dict(line_offset=offset, offset=offset + len(key) + 1,
                             key=key.decode('ascii'), size=len(text),
                             source=text.decode('cp932'), target=None))
        offset += len(line)
    return rows


def controls(value):
    return re.findall(r'\\[A-Za-z]|%(?:\d+\$)?[-+ #0]*\d*(?:\.\d+)?[diuoxXfFeEgGcs%]', value)


def encode_target(row):
    value = row['source'] if row['target'] is None else row['target']
    if any(c in value for c in '\r\n\t\0') or controls(value) != controls(row['source']):
        raise ValueError('Control codes changed: ' + row['key'])
    payload = value.encode('cp932', errors='strict')
    if len(payload) > row['size']:
        raise ValueError('Byte budget exceeded: ' + row['key'])
    return payload.ljust(row['size'], b' ')


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('command', choices=['export', 'import'])
    p.add_argument('source', type=Path); p.add_argument('catalog', type=Path)
    p.add_argument('--out', type=Path)
    a = p.parse_args()
    try:
        data = a.source.read_bytes()
        rows = records(data)
        if a.command == 'export':
            if a.catalog.exists():
                raise ValueError('Catalog already exists')
            save(a.catalog, dict(source_sha256=digest(a.source), rows=rows))
            print(f'{len(rows)} keyed messages exported')
        else:
            if a.out is None or a.out.exists() or a.out.resolve() == a.source.resolve():
                raise ValueError('Use --out with a new output file')
            catalog = json.loads(a.catalog.read_text(encoding='utf-8'))
            if catalog['source_sha256'] != digest(a.source) or len(catalog['rows']) != len(rows):
                raise ValueError('Source/catalog identity mismatch')
            result = bytearray(data)
            for original, translated in zip(rows, catalog['rows']):
                if any(original[k] != translated[k] for k in original if k != 'target'):
                    raise ValueError('Catalog metadata changed')
                payload = encode_target(translated)
                off = original['offset']
                result[off:off + original['size']] = payload
            a.out.parent.mkdir(parents=True, exist_ok=True)
            with a.out.open('xb') as stream:
                stream.write(result)
            print(f'{len(rows)} messages reinserted; file size unchanged')
    except (ValueError, OSError, UnicodeError, KeyError) as error:
        p.exit(1, str(error) + '\n')
