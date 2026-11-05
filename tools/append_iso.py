"""Build a native-development ISO9660 image with larger replacement assets.

Existing extents stay intact; replacements are appended and directory records
updated. The hybrid disc's UDF index is not rebuilt: use the native ISO9660
reader, not this output as a console-disc mastering tool.
"""
import argparse
import hashlib
from pathlib import Path
import shutil
import struct
from ps2tool import SECTOR, digest, iso_files, save


def build(source, mods, destination):
    source, mods, destination = (Path(p).resolve() for p in (source, mods, destination))
    if destination.exists() or destination == source or destination.is_relative_to(mods):
        raise ValueError('Output must be a new image outside the replacement directory')
    layout = iso_files(source, include_records=True)
    index = {row['path']: row for row in layout['files']}
    replacements = []
    for path in sorted(mods.rglob('*')):
        if not path.is_file():
            continue
        name = path.relative_to(mods).as_posix()
        if name not in index or not 0 < path.stat().st_size <= 0xffffffff:
            raise ValueError('Unknown or invalid replacement: ' + name)
        replacements.append((path, index[name]))
    if not replacements:
        raise ValueError('No replacement assets')
    destination.parent.mkdir(parents=True, exist_ok=True)
    changes = []
    with source.open('rb') as original, destination.open('xb+') as output:
        shutil.copyfileobj(original, output, 1024 * 1024)
        for path, entry in replacements:
            output.seek(0, 2)
            padding = (-output.tell()) % SECTOR
            output.write(b'\0' * padding)
            lba, size = output.tell() // SECTOR, path.stat().st_size
            with path.open('rb') as payload:
                shutil.copyfileobj(payload, output, 1024 * 1024)
            output.write(b'\0' * ((-size) % SECTOR))
            offset = entry['record_offset']
            output.seek(offset + 2)
            output.write(struct.pack('<I', lba) + struct.pack('>I', lba))
            output.seek(offset + 10)
            output.write(struct.pack('<I', size) + struct.pack('>I', size))
            changes.append(dict(path=entry['path'], lba=lba, size=size, sha256=digest(path)))
        output.seek(0, 2)
        sectors = output.tell() // SECTOR
        for sector in range(16, 256):
            output.seek(sector * SECTOR)
            header = output.read(7)
            if header[0] == 255:
                break
            if header[0] == 2:
                raise ValueError('Supplementary ISO9660 tree is unsupported')
            if header[0] == 1:
                output.seek(sector * SECTOR + 80)
                output.write(struct.pack('<I', sectors) + struct.pack('>I', sectors))
    reread = {row['path']: row for row in iso_files(destination)['files']}
    with destination.open('rb') as output:
        for change in changes:
            entry = reread[change['path']]
            if (entry['lba'], entry['size']) != (change['lba'], change['size']):
                raise ValueError('Replacement directory verification failed')
            output.seek(entry['lba'] * SECTOR)
            remaining, sha = entry['size'], hashlib.sha256()
            while remaining:
                chunk = output.read(min(remaining, 1024 * 1024))
                if not chunk:
                    raise ValueError('Truncated replacement')
                sha.update(chunk)
                remaining -= len(chunk)
            if sha.hexdigest() != change['sha256']:
                raise ValueError('Replacement data verification failed')
    report = dict(source=str(source), output=str(destination), reader='native ISO9660',
                  udf_rebuilt=False, changes=changes)
    save(str(destination) + '.patch.json', report)
    return report


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('mods', type=Path)
    parser.add_argument('destination', type=Path)
    args = parser.parse_args()
    result = build(args.source, args.mods, args.destination)
    print(f'{len(result["changes"])} replacement assets; source untouched')
