"""Bomberman Land 3 DIG index and context-dictionary codec.

Recovered from SLPM_626.43 functions 0x144390 and 0x12a010..0x12a1b0.
Original files are read only. Sizes in the outer index are 2048-byte sectors.
"""
from __future__ import annotations
import argparse
from concurrent.futures import ProcessPoolExecutor
import hashlib
import json
import os
import struct
from pathlib import Path

SECTOR = 2048
HEADER_SECTORS = {'CDDATA.DIG': 10, 'CDDATA0.DIG': 1, 'CDDATA1.DIG': 4,
                  'CDDATA2.DIG': 6, 'CDDATA4.DIG': 2, 'CDDATA5.DIG': 1}


def decompress(data: bytes, output_size: int) -> bytes:
    if not 0 < output_size <= 512 * 1024 * 1024:
        raise ValueError('invalid decompressed size')
    # The game clears the 256 cursors but not the dictionary (0x12a010), so an entry that this block has
    # not written holds a position left by the previous block. None marks those entries.
    history = [[None] * 32 for _ in range(256)]
    cursors = [0] * 256
    output = bytearray()
    context = 0
    bit = 0
    while len(output) < output_size:
        position, shift = divmod(bit, 8)
        if position + 1 >= len(data):
            raise ValueError('truncated 9-bit token')
        token = (data[position] | data[position + 1] << 8) >> shift & 511
        bit += 9
        start = len(output)
        if token & 256:
            output.append(token & 255)
        else:
            source = history[context][token >> 3]
            length = (token & 7) + 1
            if source is None:
                raise ValueError(f'reference to an unwritten dictionary entry at output {start:#x}')
            if start + length > output_size or source >= start:
                raise ValueError(f'invalid dictionary reference at output {start:#x}')
            for i in range(length):
                output.append(output[source + i])
        history[context][cursors[context]] = start
        cursors[context] = (cursors[context] + 1) & 31
        context = output[-1]
    return bytes(output)


def compress(data: bytes) -> bytes:
    """Encode the exact 9-bit context dictionary stream, including overlapping copies."""
    history = [[None] * 32 for _ in range(256)]  # only entries written by this block may be used
    cursors = [0] * 256
    context = 0
    output = bytearray()
    accumulator = bits = position = 0
    while position < len(data):
        length, selected = 0, 0
        for index, source in enumerate(history[context]):
            if source is None:
                break  # entries are written in order, so the rest are unwritten too
            matched = 0
            while matched < 8 and position + matched < len(data) and data[source + matched] == data[position + matched]:
                matched += 1
            if matched > length:
                length, selected = matched, index
                if length == 8:
                    break
        token = selected * 8 + length - 1 if length else 256 + data[position]
        accumulator |= token << bits
        bits += 9
        while bits >= 8:
            output.append(accumulator & 255)
            accumulator >>= 8
            bits -= 8
        history[context][cursors[context]] = position
        cursors[context] = (cursors[context] + 1) & 31
        position += length or 1
        context = data[position - 1]
    if bits:
        output.append(accumulator)
    output.append(0)  # The decoder reads a 16-bit lookahead for the final token.
    return bytes(output)


def encode_block(data: bytes) -> bytes:
    data += bytes(-len(data) % SECTOR)
    encoded = compress(data)
    if decompress(encoded, len(data)) != data:
        raise ValueError('compressed replacement verification failed')
    return encoded


def encode_blocks(replacements: dict[int, bytes]) -> dict[int, bytes]:
    if any(not data for data in replacements.values()):
        raise ValueError('empty block replacement')
    if len(replacements) < 4:
        return {index: encode_block(data) for index, data in replacements.items()}
    # Leave some cores free: compressing every translated block takes minutes on one.
    with ProcessPoolExecutor(max(1, (os.cpu_count() or 2) * 3 // 4)) as pool:
        return dict(zip(replacements, pool.map(encode_block, replacements.values())))


def repack(data: bytes, header_sectors: int, replacements: dict[int, bytes]) -> bytes:
    rows = entries(data, header_sectors)
    by_index = {row['index']: row for row in rows}
    if set(replacements) - by_index.keys():
        raise ValueError('replacement names an absent block')
    if not replacements:
        return data
    encoded_blocks = encode_blocks(replacements)
    output = bytearray(data[:header_sectors * SECTOR])
    for row in sorted(rows, key=lambda value: value['sector']):
        start = len(output) // SECTOR
        if row['index'] in replacements:
            replacement = replacements[row['index']]
            replacement += bytes(-len(replacement) % SECTOR)
            if not replacement:
                raise ValueError('empty block replacement')
            encoded = encoded_blocks[row['index']]
            encoded += bytes(-len(encoded) % SECTOR)
            if len(encoded) < len(replacement):
                blob, compressed_size = encoded, len(encoded) // SECTOR
            else:
                blob, compressed_size = replacement, 0
            size = len(replacement) // SECTOR
        else:
            original = row['sector'] * SECTOR
            blob = data[original:original + row['stored_size']]
            size, compressed_size = row['size'] // SECTOR, row['compressed'] // SECTOR
        struct.pack_into('<4I', output, row['index'] * 16, start, size, row['count'], compressed_size)
        output.extend(blob)
    entries(output, header_sectors)
    return bytes(output)


def entries(data: bytes, header_sectors: int):
    header_size = header_sectors * SECTOR
    if len(data) < header_size:
        raise ValueError('truncated index')
    found = []
    for i in range(header_size // 16):
        sector, size, count, compressed = struct.unpack_from('<4I', data, i * 16)
        if not any((sector, size, count, compressed)):
            continue
        stored = compressed or size
        if sector < header_sectors or size == 0 or sector * SECTOR + stored * SECTOR > len(data):
            raise ValueError(f'invalid index row {i}: {(sector,size,count,compressed)}')
        found.append(dict(index=i, sector=sector, size=size * SECTOR,
                          count=count, compressed=compressed * SECTOR,
                          stored_size=stored * SECTOR))
    return found


def extract(path: Path, destination: Path):
    data = path.read_bytes()
    rows = entries(data, HEADER_SECTORS[path.name.upper()])
    destination.mkdir(parents=True, exist_ok=True)
    for row in rows:
        start = row['sector'] * SECTOR
        blob = data[start:start + row['stored_size']]
        output = decompress(blob, row['size']) if row['compressed'] else blob
        name = f"{row['index']:05d}.bin"
        (destination / name).write_bytes(output)
        row['file'] = name
        row['sha256'] = hashlib.sha256(output).hexdigest()
    manifest = dict(source=str(path.resolve()), sha256=hashlib.sha256(data).hexdigest(), entries=rows)
    (destination / 'manifest.json').write_text(json.dumps(manifest, indent=2), encoding='utf-8')
    return manifest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('destination', type=Path)
    args = parser.parse_args()
    report = extract(args.source, args.destination)
    print(f"Extracted {len(report['entries'])} entries to {args.destination}")


if __name__ == '__main__':
    main()
