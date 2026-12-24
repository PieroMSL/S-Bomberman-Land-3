"""Translation book: one line per distinct Japanese message, exported back to the reviewed catalogs main_patch_many reads.

  build   catalog + reviewed translations -> es/libro.jsonl (existing targets are kept)
  check   control codes, glyphs and line lengths of every translated row
  export  translated rows -> one reviewed catalog per message table

Nothing here touches the ISO, the extracted files or the installed game.
"""
import argparse
import collections
import glob
import json
import math
from pathlib import Path
import re

from main_font import LATIN
from dig_inspect import resources
from main_messages import decode, font_map

ROOT = Path(__file__).resolve().parent.parent
LOCALIZATION = ROOT / 'native' / 'localization'
CATALOG = LOCALIZATION / 'main_messages.catalog.json'
BOOK = LOCALIZATION / 'es' / 'libro.jsonl'
# Spanish by row for tables whose font is not known for certain but whose text was understood by hand.
TABLES = LOCALIZATION / 'es' / 'tablas.json'
CODE = re.compile(r'<[^>]*>')
LINE = re.compile('<8001>|<8036>')  # a new page starts a new line too
CONTROL = re.compile(r'<(?:END|[0-9A-F]{4}(?::[0-9A-F]{4})*)>')


def place(table):
    return f"{Path(table['block'].replace(chr(92), '/')).parent.name}/{table['block_index']}/{table['resource']['id']}"


def plain(text):
    return CODE.sub('', text).strip('\u3000 ')


def reading(words, glyphs):
    """(text, unknown glyphs) of a message with one font."""
    text, unknown = decode(words, {int(index): glyph for index, glyph in glyphs.items()})
    return ('', len(words)) if text is None else (text, unknown)


class Model:
    """Character pairs seen in reliably read tables; tells Japanese from a table read with the wrong font."""

    def __init__(self, texts):
        self.pairs = collections.Counter()
        self.first = collections.Counter()
        for text in texts:
            for part in CODE.split(text):
                for a, b in zip(part, part[1:]):
                    self.pairs[a, b] += 1
                    self.first[a] += 1

    def score(self, texts):
        total = count = 0
        for text in texts:
            for part in CODE.split(text):
                for a, b in zip(part, part[1:]):
                    total += math.log((self.pairs[a, b] + 0.02) / (self.first[a] + 20))
                    count += 1
        return total / count if count else -99.0


GOOD, SURE = 4.6, 5.5  # negative log score per pair: real Japanese stays near 2-4, a wrong font near 7-9


LOADED_FONTS = {'CDDATA': ('CDDATA/3/2', 'CDDATA/3/3', 'CDDATA/405/1', 'CDDATA/405/3', 'CDDATA/3/9', 'CDDATA0/0/4216'),
                'CDDATA0': ('CDDATA0/0/4216',)}  # minigames


def menu_fonts():
    """The fonts of block 405, which holds no messages and so is not in the catalog. Menus use them."""
    path = ROOT / 'work/dig/CDDATA/00405.bin'
    if not path.exists():
        return []
    data, fonts = path.read_bytes(), {}
    for row in resources(data, 4):
        payload = data[row['offset']:row['offset'] + row['size']]
        if payload[:4] == b'\0\0\1\0':
            glyphs, info = font_map(payload)
            fonts[f"local:{row['id']}:{info['width']}px"] = dict(glyphs={str(index): glyph for index, glyph in glyphs.items()})
    return [dict(block='work\\dig\\CDDATA\\00405.bin', block_index=405, local_fonts=fonts)]


def choose_fonts(tables):
    """(table, font block, font name, readings by message, confident) for each message table.

    Menus and item names use a few shared fonts stored in another block, so a table whose own fonts read as
    nonsense is tried against the fonts that stay loaded.
    """
    def own(table):
        fonts = {}
        for name, font in table['local_fonts'].items():
            fonts[name] = [reading(message['words'], font['glyphs']) for message in table['messages']]
        return fonts

    def unknown(rows):
        return sum(row[1] for row in rows) / max(1, sum(max(1, len(plain(row[0]))) for row in rows))

    # Candidate training text, then drop every table that the rest of the disc finds unlikely: a large font can read a
    # foreign table without a single unknown glyph and still produce nonsense.
    candidates = {}
    for number, table in enumerate(tables):
        ranked = sorted(own(table).values(), key=unknown)
        if len(ranked) > 1 and unknown(ranked[0]) == 0 < unknown(ranked[1]):
            candidates[number] = [row[0] for row in ranked[0]]
    for _ in range(3):
        if len(candidates) < 5:
            break
        kept = {}
        for number, texts in candidates.items():
            others = Model(text for other, rows in candidates.items() if other != number for text in rows)
            if -others.score(texts) < GOOD:
                kept[number] = texts
        if len(kept) == len(candidates):
            break
        candidates = kept
    model = Model(text for rows in candidates.values() for text in rows)

    def rank(rows):
        return -model.score(row[0] for row in rows) + 20 * unknown(rows)

    # Fonts that the game keeps loaded and uses for the tables of other blocks, in order of preference.
    known = {f"{place(dict(t, resource=dict(id=name.split(':')[1])))}": (t['block'], name, font['glyphs'])
             for t in [*tables, *menu_fonts()] for name, font in t['local_fonts'].items()}
    fonts = {archive: [known[name] for name in names if name in known] for archive, names in LOADED_FONTS.items()}
    # A few events use the font of the zone they are in.
    zones = [font for name, font in known.items() if name.startswith('CDDATA/') and font not in fonts['CDDATA']]
    result = []
    for table in tables:
        options = [(rank(rows), table['block'], name, rows) for name, rows in own(table).items()]
        best = min(options, key=lambda item: item[0], default=None)
        if best is None or best[0] >= GOOD:
            def nearest(candidates):
                tried = []
                for block, name, glyphs in candidates:
                    rows = [reading(message['words'], glyphs) for message in table['messages']]
                    tried.append((rank(rows), block, name, rows))
                return min(tried, key=lambda item: round(item[0], 6))

            archive = place(table).split('/')[0]
            option = nearest(fonts.get(archive, fonts['CDDATA']))
            if archive == 'CDDATA' and option[0] >= GOOD:
                zone = nearest(zones)
                option = zone if zone[0] < option[0] - 0.5 else option
            # Another block's font has to read clearly better than the table's own.
            if best is None or option[0] < best[0] - 0.5:
                best = option
        result.append((table, best[1], best[2], best[3], best[0] < SURE))
    return result


def reviewed():
    found = {}
    for path in sorted(glob.glob(str(LOCALIZATION / 'es' / 'main.reviewed*.json'))):
        for row in json.loads(Path(path).read_text(encoding='utf8'))['rows']:
            if row.get('status') == 'reviewed_translation':
                found.setdefault(row['source'], row['target'])
    return found


def load_book():
    if not BOOK.exists():
        return []
    return [json.loads(line) for line in BOOK.read_text(encoding='utf8').splitlines() if line]


# Symbols a font may lack, with the plain letters every extended font has.
FALLBACK = {'【': '[', '】': ']', '『': '"', '』': '"', '～': '~', '…': '...', '×': 'x', '○': 'O', '△': 'A', '□': '[]', '♪': ''}


def fit(text, glyphs):
    available = set(LATIN) | set(glyphs)
    parts = re.split(r'(<[^>]*>)', text)
    return ''.join(p if p.startswith('<') else ''.join(c if c in available else FALLBACK.get(c, c) for c in p) for p in parts)


def problems(row):
    source, target = row['source'], row['target']
    found = []
    if CONTROL.findall(source) != CONTROL.findall(target):
        found.append('codigos de control distintos')
    missing = sorted(set(CODE.sub('', target)) - set(LATIN) - set(FALLBACK) - set(CODE.sub('', source)))
    if missing:
        found.append('letras sin glifo: ' + ''.join(missing))
    limit = 2 * max((len(CODE.sub('', line)) for line in LINE.split(source)), default=0)
    longest = max(len(CODE.sub('', line)) for line in LINE.split(target))
    if longest > max(limit, 34):
        found.append(f'linea larga ({longest} letras)')
    return found


def build(_):
    tables = json.loads(CATALOG.read_text(encoding='utf8'))['tables']
    known = reviewed()
    known.update({row['source']: row['target'] for row in load_book() if row.get('target')})
    rows, pending = {}, collections.Counter()
    for table, block, font, readings, confident in choose_fonts(tables):
        where = place(table)
        pending['tablas dudosas'] += not confident
        pending['tablas con fuente de otro bloque'] += block != table['block']
        for message, (text, unknown) in zip(table['messages'], readings):
            if not plain(text):
                continue
            row = rows.setdefault(text, dict(source=text, target=known.get(text), legible=False, uses=[]))
            # One table read for certain is enough: the same words may also turn up in a doubtful one.
            row['legible'] = row['legible'] or (confident and unknown == 0)
            row['uses'].append(f"{where}/{message['index']}")
    ordered = sorted(rows.values(), key=lambda row: [int(x) if x.isdigit() else x for x in row['uses'][0].split('/')])
    with BOOK.open('w', encoding='utf8', newline='\n') as out:
        for number, row in enumerate(ordered):
            out.write(json.dumps(dict(id=number, **row), ensure_ascii=False) + '\n')
    good = [row for row in ordered if row['legible']]
    print(f"distintos={len(ordered)} legibles={len(good)} letras={sum(len(plain(r['source'])) for r in good)} "
          f"traducidos={sum(bool(r['target']) for r in ordered)} {dict(pending)}")


def check(_):
    book = [row for row in load_book() if row.get('target')]
    bad = [(row['id'], problem) for row in book for problem in problems(row)]
    for identifier, problem in bad[:40]:
        print(identifier, problem)
    print(f'revisados={len(book)} con_problemas={len({b[0] for b in bad})}')
    return 1 if bad else 0


def export(args):
    book = {row['source']: row for row in load_book() if row.get('target') and row['legible'] and not problems(row)}
    args.output.mkdir(parents=True, exist_ok=True)
    written = messages = 0
    tables = json.loads(CATALOG.read_text(encoding='utf8'))['tables']
    glyphs = {(t['block'], name): f['glyphs'].values() for t in [*tables, *menu_fonts()] for name, f in t['local_fonts'].items()}
    chosen = choose_fonts(tables)
    by_name = {place(table): readings for table, _, _, readings, _ in chosen}
    overrides = json.loads(TABLES.read_text(encoding='utf8')) if TABLES.exists() else {}
    for table, block, font, readings, confident in chosen:
        fixed = overrides.pop(place(table), None) or {}
        if 'font' in fixed:  # the table is too short to recognise its font: "CDDATA/block/resource"
            home, resource = fixed['font'].rsplit('/', 1)
            block, font, font_glyphs = next(
                (t['block'], name, f['glyphs']) for t in [*tables, *menu_fonts()] for name, f in t['local_fonts'].items()
                if place(dict(t, resource=dict(id=0))).rsplit('/', 1)[0] == home and name.split(':')[1] == resource)
            readings = [reading(message['words'], font_glyphs) for message in table['messages']]
        if 'copy' in fixed:
            fixed = {index: book[text]['target'] for index, (text, _) in enumerate(by_name[fixed['copy']]) if text in book}
        else:
            fixed = {int(index): target for index, target in fixed.items() if index != 'font'}
        rows = []
        for message, (text, unknown) in zip(table['messages'], readings):
            if message['index'] in fixed:
                target = fixed[message['index']]
                if CONTROL.findall(text) != CONTROL.findall(target):
                    raise SystemExit(f"{place(table)}/{message['index']}: controls differ: {text} -> {target}")
            elif confident and text in book:
                target = book[text]['target']
            else:
                continue
            rows.append(dict(index=message['index'], source=text, target=fit(target, glyphs[block, font]), status='reviewed_translation'))
        if not rows:
            continue
        name = f"{Path(table['block'].replace(chr(92), '/')).parent.name}_{table['block_index']}_{table['resource']['id']}.json"
        (args.output / name).write_text(json.dumps(dict(
            block=table['block'], resource_id=table['resource']['id'], source_sha256=table['source_sha256'],
            font=font, font_block=block, runtime_visual_review='pending', rows=rows), ensure_ascii=False, indent=1), encoding='utf8')
        written += 1
        messages += len(rows)
    print(f'tablas={written} mensajes={messages} carpeta={args.output}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest='command', required=True)
    commands.add_parser('build').set_defaults(run=build)
    commands.add_parser('check').set_defaults(run=check)
    exporter = commands.add_parser('export')
    exporter.add_argument('output', type=Path)
    exporter.set_defaults(run=export)
    arguments = parser.parse_args()
    raise SystemExit(arguments.run(arguments))
