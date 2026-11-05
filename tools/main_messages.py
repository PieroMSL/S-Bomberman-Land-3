"""Recover indexed message tables from decompressed main-engine DIG resources.

Glyph maps vary by font. Both observed 24px and 16px readings are retained;
control words remain explicit until their renderer semantics are verified.
"""
from pathlib import Path
import hashlib
import json
import struct
from dig_inspect import resources


def font_map(data):
    if len(data) < 24 or data[:4] != b'\0\0\x01\0':
        raise ValueError('not a main-engine font table')
    count, atlas_width, atlas_height, width, height, _ = struct.unpack_from('<6H', data, 4)
    if not 0 < count <= 8192 or not 4 <= width <= 64 or not 4 <= height <= 64 or 16 + count * 8 > len(data):
        raise ValueError('invalid font table bounds')
    glyphs = {}
    for i in range(count):
        index = struct.unpack_from('<H', data, 16 + i * 8)[0]
        if index != i:
            raise ValueError('noncontiguous font index')
        raw = data[18 + i * 8:20 + i * 8].lstrip(b'\0')
        try:
            char = raw.decode('cp932')
        except UnicodeDecodeError as error:
            raise ValueError('invalid font character') from error
        if len(char) != 1:
            raise ValueError('invalid font character length')
        glyphs[index] = char
    return glyphs, dict(count=count, width=width, height=height, atlas_width=atlas_width, atlas_height=atlas_height)


def message_table(data):
    if len(data) < 10:
        raise ValueError('not a message table')
    count = struct.unpack_from('<I', data)[0]
    if not 0 < count <= 10000 or 4 + count * 4 > len(data):
        raise ValueError('invalid message count')
    offsets = list(struct.unpack_from('<' + str(count) + 'I', data, 4))
    if offsets[0] != 4 + count * 4 or any(x & 1 for x in offsets):
        raise ValueError('invalid message directory')
    ends = offsets[1:] + [len(data)]
    rows = []
    for start, end in zip(offsets, ends):
        if end <= start or end > len(data) or (end - start) & 1:
            raise ValueError('message range outside resource')
        words = list(struct.unpack_from('<' + str((end - start) // 2) + 'H', data, start))
        if words[-1] != 0x8000:
            raise ValueError('message lacks its end control')
        rows.append(dict(offset=start, words=words))
    return rows


def decode(words, glyphs):
    output, i, unknown = [], 0, 0
    while i < len(words):
        code = words[i]
        i += 1
        if code < 0x8000:
            if code not in glyphs:
                unknown += 1
            output.append(glyphs.get(code, f'<GLYPH:{code:04X}>'))
        elif code == 0x8000:
            output.append('<END>')
        elif code == 0x8001:
            output.append('<8001>')
        else:
            # Arity is a hypothesis; the exact original words remain authoritative.
            arity = code >> 8 & 0x7f
            if arity > 8 or i + arity > len(words):
                return None, len(words)
            arguments = words[i:i + arity]
            i += arity
            output.append(f'<{code:04X}' + ''.join(f':{a:04X}' for a in arguments) + '>')
    return ''.join(output), unknown


def build_table(messages):
    header_size = 4 + 4 * len(messages)
    offsets, payload = [], bytearray()
    for words in messages:
        offsets.append(header_size + len(payload))
        payload.extend(struct.pack('<' + str(len(words)) + 'H', *words))
    data = struct.pack('<I', len(messages)) + struct.pack('<' + str(len(offsets)) + 'I', *offsets) + payload
    message_table(data)
    return bytes(data)


def main():
    root = Path('work/dig')
    font_block = (root / 'CDDATA/00003.bin').read_bytes()
    font_resources = {r['id']: r for r in resources(font_block, 29)}
    fonts = {}
    for name, identifier in [('24px', 2), ('16px', 3)]:
        row = font_resources[identifier]
        data = font_block[row['offset']:row['offset'] + row['size']]
        count = struct.unpack_from('<H', data, 4)[0]
        fonts[name] = {struct.unpack_from('<H', data, 16 + i * 8)[0]:
                      data[18 + i * 8:20 + i * 8].decode('cp932') for i in range(count)}
    catalog = []
    for manifest in sorted(root.glob('*/manifest.json')):
        for block in json.loads(manifest.read_text())['entries']:
            path = manifest.parent / block['file']
            data = path.read_bytes()
            block_resources = resources(data, block['count'])
            local_fonts = {}
            for resource in block_resources:
                start, size = resource['offset'], resource['size']
                try:
                    glyphs, info = font_map(data[start:start + size])
                except ValueError:
                    continue
                local_fonts[f'local:{resource["id"]}:{info["height"]}px'] = (glyphs, info)
            for resource in block_resources:
                offset, size = resource['offset'], resource['size']
                payload = data[offset:offset + size]
                try:
                    rows = message_table(payload)
                except ValueError:
                    continue
                if build_table([r['words'] for r in rows]) != payload:
                    raise ValueError(f'Message table round-trip mismatch: {path}, resource {resource["id"]}')
                records = []
                for index, row in enumerate(rows):
                    readings = {name: decode(row['words'], glyphs) for name, glyphs in fonts.items()}
                    readings.update({name: decode(row['words'], value[0]) for name, value in local_fonts.items()})
                    records.append(dict(index=index, **row, readings=readings, target=None))
                if not any(reading[0] and reading[1] == 0 for r in records for reading in r['readings'].values()):
                    continue
                catalog.append(dict(block=str(path), block_index=block['index'], resource=resource,
                                    local_fonts={name: dict(**value[1], glyphs=value[0]) for name, value in local_fonts.items()},
                                    source_sha256=hashlib.sha256(payload).hexdigest(), messages=records))
    report = dict(status='extracted; font selection and control semantics still need renderer validation',
                  font_counts={k: len(v) for k, v in fonts.items()}, tables=catalog,
                  message_count=sum(len(t['messages']) for t in catalog))
    output = Path('native/localization/main_messages.catalog.json')
    output.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')
    print(f'{len(catalog)} message tables; {report["message_count"]} messages; untranslated')


if __name__ == '__main__':
    main()
