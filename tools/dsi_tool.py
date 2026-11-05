"""Extract bounded streams from this game's fixed-size DSI movie blocks."""
import argparse
import hashlib
import json
from pathlib import Path
import struct


def streams(data, block_size=0x40000):
    if not data or len(data) % block_size:
        raise ValueError('DSI size is not a whole number of blocks')
    output = {}
    for base in range(0, len(data), block_size):
        count, = struct.unpack_from('<I', data, base)
        if not 0 < count <= 4:
            raise ValueError(f'Invalid DSI stream count at {base:#x}')
        previous_end = 4 + count * 12
        for index in range(count):
            offset, identifier, size = struct.unpack_from('<III', data, base + 4 + index * 12)
            if offset < previous_end or offset + size > block_size:
                raise ValueError(f'Invalid or overlapping DSI extent at {base:#x}')
            output.setdefault(identifier, bytearray()).extend(data[base + offset:base + offset + size])
            previous_end = offset + size
    return {identifier: bytes(payload) for identifier, payload in output.items()}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('destination', type=Path)
    args = parser.parse_args()
    original = args.source.read_bytes()
    extracted = streams(original)
    args.destination.mkdir(parents=True, exist_ok=True)
    rows = []
    for identifier, payload in extracted.items():
        # Observed IDs: ffffc000 is MPEG video; ffffe000 is the audio stream.
        extension = 'm2v' if identifier == 0xffffc000 else 'bin'
        filename = f'{identifier:08x}.{extension}'
        target = args.destination / filename
        if target.exists() and target.read_bytes() != payload:
            raise FileExistsError(target)
        target.write_bytes(payload)
        rows.append(dict(id=f'{identifier:08x}', file=filename, bytes=len(payload),
                         sha256=hashlib.sha256(payload).hexdigest()))
    report = dict(source=str(args.source), source_sha256=hashlib.sha256(original).hexdigest(), streams=rows)
    (args.destination / 'manifest.json').write_text(json.dumps(report, indent=2), encoding='utf8')
    print(json.dumps(rows))


if __name__ == '__main__':
    main()
