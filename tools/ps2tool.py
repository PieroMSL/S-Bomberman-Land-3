"""PS2 ISO9660 inspection, extraction, text candidates and layout-preserving patches.

Python 3.11+, standard library only. Never modifies the source ISO.
"""
import argparse
import collections
import hashlib
import json
import mmap
from pathlib import Path, PurePosixPath
import re
import shutil
import struct

SECTOR = 2048


def digest(path):
    with Path(path).open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def save(path, value):
    Path(path).parent.mkdir(parents=True, exist_ok=True)
    Path(path).write_text(json.dumps(value, ensure_ascii=False, indent=2), encoding='utf-8')


def safe_path(root, name):
    parts = PurePosixPath(name).parts
    if not parts or any(p in ('..', '.') or ':' in p or '\\' in p for p in parts):
        raise ValueError('Unsafe path: ' + name)
    result = root.joinpath(*parts).resolve()
    if not result.is_relative_to(root.resolve()) or result == root.resolve():
        raise ValueError('Path escapes destination: ' + name)
    return result


def iso_files(path, *, include_records=False):
    """Primary ISO9660 tree; refuses unsupported layouts rather than guessing."""
    total = path.stat().st_size
    if total % SECTOR:
        raise ValueError('Expected cooked 2048-byte-sector ISO, not raw BIN')
    with path.open('rb') as stream:
        pvd = None
        for sector in range(16, min(total // SECTOR, 256)):
            stream.seek(sector * SECTOR)
            block = stream.read(SECTOR)
            if block[1:6] != b'CD001' or block[6] != 1:
                raise ValueError('Invalid ISO9660 volume descriptor')
            if block[0] == 1:
                pvd = block
            if block[0] == 255:
                break
        if pvd is None or struct.unpack_from('<H', pvd, 128)[0] != SECTOR:
            raise ValueError('Missing PVD or unsupported logical block size')

        def record(raw):
            if len(raw) < 34 or raw[0] != len(raw):
                raise ValueError('Malformed directory record')
            lba, size = struct.unpack_from('<I', raw, 2)[0], struct.unpack_from('<I', raw, 10)[0]
            if lba != struct.unpack_from('>I', raw, 6)[0] or size != struct.unpack_from('>I', raw, 14)[0]:
                raise ValueError('ISO endian fields disagree')
            if raw[1] or raw[26] or raw[27] or raw[25] & 0x80:
                raise ValueError('Extended attributes/interleaved/multi-extent file unsupported')
            if lba * SECTOR + size > total or 33 + raw[32] > len(raw):
                raise ValueError('ISO extent outside image')
            return lba, size, raw[25], raw[33:33 + raw[32]]

        root = record(pvd[156:156 + pvd[156]])
        visited, names, files = set(), set(), []

        def walk(lba, size, prefix):
            if (lba, size) in visited:
                raise ValueError('Repeated directory extent')
            visited.add((lba, size))
            stream.seek(lba * SECTOR)
            data = stream.read(size)
            pos = 0
            while pos < len(data):
                length = data[pos]
                if not length:
                    pos = (pos // SECTOR + 1) * SECTOR
                    continue
                if pos + length > len(data) or pos % SECTOR + length > SECTOR:
                    raise ValueError('Directory record crosses block boundary')
                entry = record(data[pos:pos + length])
                pos += length
                child_lba, child_size, flags, raw_name = entry
                if raw_name in (b'\0', b'\1'):
                    continue
                name = raw_name.decode('ascii').split(';')[0]
                name = str(PurePosixPath(prefix) / name)
                safe_path(Path.cwd(), name)
                if name.casefold() in names:
                    raise ValueError('Duplicate normalized ISO name: ' + name)
                names.add(name.casefold())
                if flags & 2:
                    walk(child_lba, child_size, name)
                else:
                    item = {'path': name, 'lba': child_lba, 'size': child_size}
                    if include_records:
                        item['record_offset'] = lba * SECTOR + pos - length
                    files.append(item)
        walk(root[0], root[1], '')
    return {'volume': pvd[40:72].decode('ascii').strip(), 'sector_size': SECTOR,
            'iso_size': total, 'files': files}


def extract(args):
    iso, out = Path(args.iso).resolve(), Path(args.out).resolve()
    if out.exists():
        raise ValueError('Extraction destination must not exist')
    manifest = iso_files(iso)
    manifest.update(iso_path=str(iso), iso_sha256=digest(iso))
    out.mkdir(parents=True)
    with iso.open('rb') as source:
        for entry in manifest['files']:
            target = safe_path(out, entry['path'])
            target.parent.mkdir(parents=True, exist_ok=True)
            source.seek(entry['lba'] * SECTOR)
            remaining, sha = entry['size'], hashlib.sha256()
            with target.open('xb') as dest:
                while remaining:
                    chunk = source.read(min(remaining, 1024 * 1024))
                    if not chunk:
                        raise ValueError('Unexpected EOF')
                    dest.write(chunk)
                    sha.update(chunk)
                    remaining -= len(chunk)
            entry['sha256'] = sha.hexdigest()
    save(args.manifest, manifest)
    print(json.dumps({'files': len(manifest['files']), 'volume': manifest['volume'],
                      'iso_sha256': manifest['iso_sha256'], 'out': str(out)}))


def elf_info(data):
    if data[:4] != b'\x7fELF' or len(data) < 52:
        return None
    if data[4:6] != b'\x01\x01':
        return {'unsupported': 'not ELF32 little endian'}
    fields = struct.unpack_from('<HHIIIIIHHHHHH', data, 16)
    kind, machine, version, entry, phoff, shoff, flags, ehsize, phsize, phnum, shsize, shnum, shstr = fields
    segments = []
    for i in range(phnum):
        off = phoff + i * phsize
        if phsize < 32 or off + 32 > len(data):
            raise ValueError('ELF program table outside file')
        typ, offset, va, pa, filesz, memsz, perm, align = struct.unpack_from('<8I', data, off)
        if offset + filesz > len(data):
            raise ValueError('ELF segment outside file')
        segments.append(dict(type=typ, offset=offset, vaddr=va, filesz=filesz, memsz=memsz, flags=perm))
    return dict(machine=machine, entry=hex(entry), flags=hex(flags), segments=segments,
                section_count=shnum)


def inventory(args):
    rows = []
    for path in sorted(Path(args.root).rglob('*')):
        if not path.is_file():
            continue
        size = path.stat().st_size
        row = dict(path=path.relative_to(args.root).as_posix(), size=size)
        with path.open('rb') as stream:
            row['head_hex'] = stream.read(32).hex()
            if size:
                with mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as data:
                    row['elf'] = elf_info(data)
                    for name, magic in [('TIM2', b'TIM2'), ('ELF_embedded', b'\x7fELF')]:
                        offsets, cursor = [], 0
                        while len(offsets) < 256:
                            cursor = data.find(magic, cursor)
                            if cursor < 0:
                                break
                            offsets.append(cursor)
                            cursor += len(magic)
                        row[name] = offsets
                        row[name + '_capped'] = len(offsets) == 256
        rows.append(row)
    save(args.out, rows)
    print(json.dumps({'files': len(rows), 'extensions': dict(collections.Counter(
        Path(r['path']).suffix for r in rows)), 'elfs': [r['path'] for r in rows if r.get('elf')]}))


# Candidate runs only: validation does not establish text boundaries or encoding.
SJIS_RUN = re.compile(rb'(?:[\x20-\x7e\xa1-\xdf]|[\x81-\x9f\xe0-\xfc][\x40-\x7e\x80-\xfc]){4,}')


def japanese(text):
    return sum('\u3040' <= c <= '\u30ff' or '\u3400' <= c <= '\u9fff' for c in text)


def candidates(data, minimum=4):
    for match in SJIS_RUN.finditer(data):
        raw = match.group()
        if len(raw) > 8192:
            continue
        try:
            value = raw.decode('cp932')
        except UnicodeDecodeError:
            continue
        if japanese(value) >= minimum:
            yield dict(offset=match.start(), length=len(raw), text=value, hex=raw.hex(),
                       nul_terminated=match.end() < len(data) and data[match.end()] == 0)


def pointer_hits(data, rows, mode, base=0, origin=0, endian='little', alignment=4):
    targets = {}
    info = elf_info(data) if mode == 'elf' else None
    for row in rows:
        off = row['offset']
        if mode == 'elf':
            values = [s['vaddr'] + off - s['offset'] for s in info['segments']
                      if s['type'] == 1 and s['offset'] <= off < s['offset'] + s['filesz']] if info else []
        else:
            values = [off + base if mode == 'base' else off - origin]
        for value in values:
            if 0 <= value <= 0xffffffff:
                targets.setdefault(value, []).append(off)
    if not targets:
        return
    for pos in range(0, len(data) - 3, alignment):
        value = int.from_bytes(data[pos:pos + 4], endian)
        if value in targets:
            yield dict(pointer_offset=pos, value=hex(value), text_offsets=targets[value],
                       mode=mode, candidate=True)


def scan(args):
    root = Path(args.root)
    files = [root] if root.is_file() else sorted(p for p in root.rglob('*') if p.is_file())
    Path(args.out).parent.mkdir(parents=True, exist_ok=True)
    count = 0
    with Path(args.out).open('w', encoding='utf-8') as output:
        for path in files:
            if not path.stat().st_size:
                continue
            with path.open('rb') as stream, mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as data:
                rows = list(candidates(data, args.min_japanese))
                refs = collections.defaultdict(list)
                for hit in pointer_hits(data, rows, args.mode, args.base, args.origin, args.endian, args.alignment):
                    for off in hit['text_offsets']:
                        refs[off].append(hit['pointer_offset'])
                for row in rows:
                    row.update(file=str(path.relative_to(root) if root.is_dir() else path.name),
                               encoding='cp932_candidate', pointer_mode=args.mode,
                               pointer_offsets=refs[row['offset']])
                    output.write(json.dumps(row, ensure_ascii=False) + '\n')
                    count += 1
    print(json.dumps({'text_candidates': count, 'out': args.out}))


def relative(args):
    data, phrase = Path(args.file).read_bytes(), args.phrase
    if len(phrase) < 3:
        raise ValueError('Use at least three characters')
    mod = 1 << (8 * args.width)
    delta = [(ord(phrase[i+1]) - ord(phrase[i])) % mod for i in range(len(phrase)-1)]
    hits = []
    for off in range(0, len(data) - len(phrase) * args.width + 1):
        values = [int.from_bytes(data[off+i*args.width:off+(i+1)*args.width], args.endian)
                  for i in range(len(phrase))]
        if all((values[i+1]-values[i]) % mod == d for i, d in enumerate(delta)):
            hits.append(off)
    save(args.out, {'offsets': hits, 'hypothesis': 'sequential alphabet codes only'})


def patch(args):
    iso, mods, out = Path(args.iso).resolve(), Path(args.mods).resolve(), Path(args.out).resolve()
    manifest = json.loads(Path(args.manifest).read_text(encoding='utf-8'))
    if not mods.is_dir() or out.exists() or iso == out or out.is_relative_to(mods):
        raise ValueError('Require mods directory and a new output ISO outside mods')
    if iso.stat().st_size != manifest['iso_size'] or digest(iso) != manifest['iso_sha256']:
        raise ValueError('Source ISO does not match manifest')
    fresh = iso_files(iso)
    if [{k: e[k] for k in ('path', 'lba', 'size')} for e in manifest['files']] != fresh['files']:
        raise ValueError('Manifest layout does not match ISO')
    index = {e['path']: e for e in manifest['files']}
    changes = []
    for source in sorted(mods.rglob('*')):
        if not source.is_file():
            continue
        name = source.relative_to(mods).as_posix()
        entry = index.get(name)
        if entry is None or source.stat().st_size != entry['size']:
            raise ValueError('Unknown file or changed size; repacker needed: ' + name)
        changes.append((source, entry, digest(source)))
    if not changes:
        raise ValueError('No replacement files')
    # Refuse shared extents: replacing one alias would silently change another file.
    for _, entry, _ in changes:
        start, end = entry['lba'] * SECTOR, entry['lba'] * SECTOR + entry['size']
        if any(other is not entry and start < other['lba'] * SECTOR + other['size']
               and other['lba'] * SECTOR < end for other in manifest['files']):
            raise ValueError('Overlapping file extents')
    out.parent.mkdir(parents=True, exist_ok=True)
    with out.open('xb') as dest, iso.open('rb') as source:
        shutil.copyfileobj(source, dest, 1024 * 1024)
        for source_path, entry, sha in changes:
            dest.seek(entry['lba'] * SECTOR)
            with source_path.open('rb') as source:
                shutil.copyfileobj(source, dest, 1024 * 1024)
    with out.open('rb') as stream:
        for _, entry, sha in changes:
            stream.seek(entry['lba'] * SECTOR)
            actual = hashlib.sha256(stream.read(entry['size'])).hexdigest()
            if actual != sha:
                raise ValueError('Replacement verification failed')
    save(str(out) + '.patch.json', {'source_sha256': manifest['iso_sha256'], 'output_sha256': digest(out),
         'changes': [{'path': e['path'], 'lba': e['lba'], 'sha256': sha} for _, e, sha in changes]})
    print(json.dumps({'patched_files': len(changes), 'out': str(out)}))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='command', required=True)
    p = sub.add_parser('extract'); p.add_argument('iso'); p.add_argument('out'); p.add_argument('manifest'); p.set_defaults(run=extract)
    p = sub.add_parser('inventory'); p.add_argument('root', type=Path); p.add_argument('out'); p.set_defaults(run=inventory)
    p = sub.add_parser('scan'); p.add_argument('root'); p.add_argument('out'); p.add_argument('--min-japanese', type=int, default=4)
    p.add_argument('--mode', choices=['relative', 'base', 'elf'], default='relative')
    p.add_argument('--base', type=lambda v: int(v, 0), default=0); p.add_argument('--origin', type=lambda v: int(v, 0), default=0)
    p.add_argument('--endian', choices=['little', 'big'], default='little'); p.add_argument('--alignment', type=int, choices=[1, 2, 4], default=4); p.set_defaults(run=scan)
    p = sub.add_parser('relative'); p.add_argument('file'); p.add_argument('phrase'); p.add_argument('out')
    p.add_argument('--width', type=int, choices=[1, 2], default=1); p.add_argument('--endian', choices=['little', 'big'], default='little'); p.set_defaults(run=relative)
    p = sub.add_parser('patch'); p.add_argument('iso'); p.add_argument('manifest'); p.add_argument('mods'); p.add_argument('out'); p.set_defaults(run=patch)
    args = parser.parse_args()
    try:
        args.run(args)
    except (ValueError, OSError, KeyError, struct.error) as error:
        parser.exit(1, str(error) + '\n')


if __name__ == '__main__':
    main()
