"""Build a reviewable Spanish DIG resource patch without changing original assets.

Only explicit reviewed rows are replaced. Source hashes, original readings,
control sequences, font maps, and every unchanged resource are validated.
"""
from __future__ import annotations
import argparse
import hashlib
import json
import re
import struct
from pathlib import Path
from dig_inspect import resources
from digtool import HEADER_SECTORS, repack, entries, decompress
from main_font import extend_font, page_count, shared_group, export, texture_pages, upload_to_indices
from main_messages import font_map, message_table, build_table, decode

CONTROL = re.compile(r'<(?:END|[0-9A-F]{4}(?::[0-9A-F]{4})*)>')


def preview_messages(font, texture, messages, destination):
    """Render actual palette-index glyphs offline; this does not certify the game's UI layout."""
    from PIL import Image, ImageDraw
    _, info = font_map(font)
    pages, _ = texture_pages(texture)
    images = []
    for page in pages:
        raw = texture[page['offset']:page['offset'] + page['size']]
        pixels = upload_to_indices(raw, page['width'], page['height'])
        images.append(Image.frombytes('L', (256, 256), bytes(value * 17 for value in pixels)))
    canvas = Image.new('L', (480, 128 * len(messages)))
    draw = ImageDraw.Draw(canvas)
    columns = info['atlas_width'] // info['width']
    capacity = columns * (info['atlas_height'] // info['height'])
    for row, words in enumerate(messages):
        x, y, index = 8, row * 128 + 8, 0
        draw.line((0, row * 128, 479, row * 128), fill=64)
        while index < len(words):
            word = words[index]
            index += 1
            if word == 0x8000:
                break
            if word == 0x8001:
                x, y = 8, y + info['height'] + 2
                continue
            if word >= 0x8000:
                index += word >> 8 & 0x7f
                continue
            page, cell = divmod(word, capacity)
            u, v = (cell % columns) * info['width'], (cell // columns) * info['height']
            glyph = images[page].crop((u, v, u + info['width'], v + info['height']))
            canvas.paste(glyph, (x, y), glyph)
            x += struct.unpack_from('<I', font, 20 + word * 8)[0]
    canvas.save(destination)


def encode(text, glyphs):
    words, position = [], 0
    while position < len(text):
        match = CONTROL.match(text, position)
        if match:
            value = match.group()[1:-1]
            words.extend([0x8000] if value == 'END' else [int(word, 16) for word in value.split(':')])
            position = match.end()
        else:
            character = text[position]
            if character not in glyphs:
                raise ValueError(f'character missing from selected font: {character!r}')
            words.append(glyphs[character])
            position += 1
    return words


def replace_resources(data, count, replacements):
    original = resources(data, count)
    if set(replacements) - {row['id'] for row in original}:
        raise ValueError('replacement resource absent')
    if not replacements:
        return data
    output = bytearray(count * 16)
    for row in original:
        output.extend(bytes(-len(output) % 16))
        start = len(output)
        payload = replacements.get(row['id'], data[row['offset']:row['offset'] + row['size']])
        struct.pack_into('<4I', output, row['index'] * 16, row['id'], len(payload), start, row['flags'])
        output.extend(payload)
    output.extend(bytes(-len(output) % 2048))
    rebuilt = resources(output, count)
    for before, after in zip(original, rebuilt):
        expected = replacements.get(before['id'], data[before['offset']:before['offset'] + before['size']])
        if output[after['offset']:after['offset'] + after['size']] != expected:
            raise ValueError('resource rebuild verification failed')
    return bytes(output)


def pack_verified(source_archive, header_sectors, replacements):
    packed = repack(source_archive, header_sectors, replacements)
    packed_rows = {row['index']: row for row in entries(packed, header_sectors)}
    preserved_blocks = 0
    for before in entries(source_archive, header_sectors):
        after = packed_rows[before['index']]
        stored = packed[after['sector'] * 2048:after['sector'] * 2048 + after['stored_size']]
        if before['index'] in replacements:
            actual = decompress(stored, after['size']) if after['compressed'] else stored
            expected = replacements[before['index']]
            expected += bytes(-len(expected) % 2048)
            if actual != expected:
                raise ValueError(f'replacement verification failed: {before["index"]}')
        else:
            original = source_archive[before['sector'] * 2048:before['sector'] * 2048 + before['stored_size']]
            if original != stored:
                raise ValueError(f'unchanged archive block differs: {before["index"]}')
            preserved_blocks += 1
    if len(packed) <= len(source_archive):
        packed += bytes(len(source_archive) - len(packed))
    return packed, preserved_blocks


def find_texture(payload, directory, font_id):
    """Texture of a font: stored one or two entries before it, or right after, with exactly its page count."""
    _, info = font_map(payload(font_id))
    capacity = (info['atlas_width'] // info['width']) * (info['atlas_height'] // info['height'])
    needed = -(-info['count'] // capacity)
    for identifier in (font_id - 1, font_id - 2, font_id + 1):
        if identifier not in directory:
            continue
        try:
            pages = page_count(payload(identifier))
        except (ValueError, IndexError, struct.error):
            continue
        if pages == needed:
            return identifier
    raise ValueError(f'no supported texture for font {font_id}')


def build(catalog_path, output, typeface, texture_id=None, pack_archive=True):
    catalog = json.loads(catalog_path.read_text(encoding='utf8'))
    if not catalog['rows'] or any(row.get('status') != 'reviewed_translation' for row in catalog['rows']):
        raise ValueError('only explicitly reviewed translations can be inserted')
    path = Path(catalog['block'])
    original = path.read_bytes()
    manifest = json.loads((path.parent / 'manifest.json').read_text(encoding='utf8'))
    block = next(row for row in manifest['entries'] if row['file'] == path.name)
    if hashlib.sha256(original).hexdigest() != block['sha256']:
        raise ValueError('source block differs from extraction manifest')
    directory = {row['id']: row for row in resources(original, block['count'])}
    resource_id = catalog['resource_id']
    font_id = int(catalog['font'].split(':')[1])
    payload = lambda identifier: original[directory[identifier]['offset']:directory[identifier]['offset'] + directory[identifier]['size']]
    source = payload(resource_id)
    # Shared fonts live in another block of the same archive.
    font_path = Path(catalog.get('font_block') or path)
    shared = font_path.name != path.name or font_path.parent.name != path.parent.name
    if shared:
        font_original = font_path.read_bytes()
        font_manifest = json.loads((font_path.parent / 'manifest.json').read_text(encoding='utf8'))
        font_block = next(row for row in font_manifest['entries'] if row['file'] == font_path.name)
        if hashlib.sha256(font_original).hexdigest() != font_block['sha256']:
            raise ValueError('font block differs from extraction manifest')
        font_directory = {row['id']: row for row in resources(font_original, font_block['count'])}
        font_payload = lambda identifier: font_original[font_directory[identifier]['offset']:font_directory[identifier]['offset'] + font_directory[identifier]['size']]
    else:
        font_payload = payload
    if hashlib.sha256(source).hexdigest() != catalog['source_sha256']:
        raise ValueError('source message table hash differs')
    if texture_id is None:
        texture_id = find_texture(font_payload, font_directory if shared else directory, font_id)
    original_glyphs, font_info = font_map(font_payload(font_id))
    font, texture, latin = extend_font(font_payload(font_id), font_payload(texture_id), typeface,
                                       shared_group(font_path.parent.name, int(font_path.stem), font_id)[1])
    characters = {character: index for index, character in original_glyphs.items()}
    characters.update(latin)
    rows = message_table(source)
    words = [row['words'] for row in rows]
    changed, seen, line_widths = [], set(), []
    for row in catalog['rows']:
        index = row['index']
        if index in seen or not 0 <= index < len(words):
            raise ValueError('duplicate or invalid message index')
        seen.add(index)
        # Glyphs without a known letter appear in the source as <GLYPH:nnnn>, so equality still proves the font.
        reading, _ = decode(words[index], original_glyphs)
        if reading != row['source']:
            raise ValueError(f'source/font mismatch at message {index}')
        if CONTROL.findall(row['source']) != CONTROL.findall(row['target']):
            raise ValueError(f'control sequence changed at message {index}')
        words[index] = encode(row['target'], characters)
        changed.append(index)
        # This is a review measurement, not an unverified automatic line-wrap patch.
        for line in row['target'].split('<8001>'):
            width = 0
            for character in CONTROL.sub('', line):
                glyph = characters[character]
                width += struct.unpack_from('<I', font, 20 + glyph * 8)[0]
            line_widths.append(dict(message=index, pixels=width, text=line))
    table = build_table(words)
    replacements = {resource_id: table} if shared else {resource_id: table, font_id: font, texture_id: texture}
    if shared and pack_archive:
        raise ValueError('a table with a shared font must be packed with main_patch_many')
    rebuilt = replace_resources(original, block['count'], replacements)
    output.mkdir(parents=True, exist_ok=True)
    for name, data in [('block.bin', rebuilt), ('messages.bin', table), ('font.bin', font), ('font.texture', texture)]:
        (output / name).write_bytes(data)
    try:
        export(output / 'font.texture', output / 'font_atlas.png')
        preview_messages(font, texture, [words[index] for index in changed[:8]], output / 'messages_preview.png')
    except ValueError:
        pass  # colour fonts and fonts with blank pages have no preview
    archive = Path(manifest['source'])
    packed, preserved_blocks = None, None
    if pack_archive:
        source_archive = archive.read_bytes()
        if hashlib.sha256(source_archive).hexdigest() != manifest['sha256']:
            raise ValueError('original archive differs from extraction manifest')
        packed, preserved_blocks = pack_verified(source_archive, HEADER_SECTORS[archive.name.upper()], {block['index']: rebuilt})
        (output / archive.name).write_bytes(packed)
    report = dict(status='reviewable resource patch; runtime and visual integration pending',
                  source_catalog=str(catalog_path.resolve()), source_archive_sha256=manifest['sha256'],
                  output_archive_sha256=hashlib.sha256(packed).hexdigest() if packed is not None else None, block_index=block['index'],
                  resource_id=resource_id, font_id=font_id, texture_id=texture_id,
                  messages_changed=changed, total_table_messages=len(words),
                  latin_glyphs=latin, original_font_glyphs=font_info['count'],
                  line_widths=line_widths, widest_line=max(line['pixels'] for line in line_widths),
                  unchanged_resources_verified=block['count'] - 3,
                  unchanged_archive_blocks_verified=preserved_blocks,
                  original_files_modified=False)
    (output / 'patch.json').write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')
    print(f'{len(changed)} Spanish messages; Latin font with {len(latin)} added glyphs; original files unchanged')
    return report


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('catalog', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--typeface', type=Path, default=Path('C:/Windows/Fonts/arial.ttf'))
    parser.add_argument('--texture-id', type=int)
    args = parser.parse_args()
    build(args.catalog, args.output, args.typeface, args.texture_id)
