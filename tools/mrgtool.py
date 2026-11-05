"""MGFD0131/MGFD0100 container slots: extract and replace preserving layout.

Record interpretation is derived from this disc. Unknown fields stay opaque.
Extracts entire stored slots, including padding. Replacement size must match.
"""
import argparse
from pathlib import Path
import struct
from ps2tool import digest, save


def entries(data):
    if data[:8] not in (b'MGFD0131', b'MGFD0100') or len(data) < 16:
        raise ValueError('Not MGFD0131/MGFD0100')
    count, alignment = struct.unpack_from('<II', data, 8)
    if count > (len(data) - 16) // 32:
        raise ValueError('Table outside archive')
    rows = []
    for index in range(count):
        record = data[16 + index * 32:48 + index * 32]
        name = record[:16].split(b'\0')[0].decode('ascii')
        if not name or any(c in name for c in '/\\:') or name in ('.', '..'):
            raise ValueError('Unsafe member name')
        offset, stored_size, unknown, size_hint = struct.unpack_from('<4I', record, 16)
        if offset < 16 + count * 32 or offset + stored_size > len(data):
            raise ValueError('Member outside archive')
        rows.append(dict(index=index, name=name, offset=offset, stored_size=stored_size,
                         unknown=unknown, size_hint=size_hint, slot=f'{index:05d}_{name}'))
    for left, right in zip(sorted(rows, key=lambda r: r['offset']), sorted(rows, key=lambda r: r['offset'])[1:]):
        if left['offset'] + left['stored_size'] > right['offset']:
            raise ValueError('Overlapping slots unsupported')
    return rows


def unpack(source, out):
    data = source.read_bytes()
    rows = entries(data)
    out.mkdir(parents=True, exist_ok=False)
    for row in rows:
        (out / row['slot']).write_bytes(data[row['offset']:row['offset'] + row['stored_size']])
    save(out / '_manifest.json', dict(source=str(source.resolve()), sha256=digest(source), entries=rows))
    print(f'{source.name}: {len(rows)} slots')


def repack(source, mods, out):
    if out.exists() or out.resolve() == source.resolve():
        raise ValueError('Output must be a new file')
    data = bytearray(source.read_bytes())
    index = {r['slot']: r for r in entries(data)}
    changed = 0
    for path in mods.iterdir():
        if path.name == '_manifest.json':
            continue
        row = index.get(path.name)
        if row is None or not path.is_file():
            raise ValueError('Unknown replacement: ' + path.name)
        payload = path.read_bytes()
        if len(payload) != row['stored_size']:
            raise ValueError('Slot size must remain unchanged: ' + path.name)
        data[row['offset']:row['offset'] + len(payload)] = payload
        changed += 1
    if not changed:
        raise ValueError('No replacements')
    out.parent.mkdir(parents=True, exist_ok=True)
    with out.open('xb') as stream:
        stream.write(data)
    print(f'{changed} slots written; headers and padding retained')


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    sub = p.add_subparsers(dest='command', required=True)
    q = sub.add_parser('extract'); q.add_argument('source', type=Path); q.add_argument('out', type=Path)
    q = sub.add_parser('extract-tree'); q.add_argument('source', type=Path); q.add_argument('out', type=Path)
    q = sub.add_parser('repack'); q.add_argument('source', type=Path); q.add_argument('mods', type=Path); q.add_argument('out', type=Path)
    a = p.parse_args()
    try:
        if a.command == 'extract-tree':
            import contextlib
            import io
            if a.out.exists():
                raise ValueError('Destination must not exist')
            sources = sorted(a.source.rglob('*.MRG'))
            for source in sources:
                entries(source.read_bytes())
            for source in sources:
                with contextlib.redirect_stdout(io.StringIO()):
                    unpack(source, a.out / source.relative_to(a.source))
            print(f'{len(sources)} containers extracted')
        elif a.command == 'extract':
            unpack(a.source, a.out)
        else:
            repack(a.source, a.mods, a.out)
    except (ValueError, OSError, struct.error) as error:
        p.exit(1, str(error) + '\n')
