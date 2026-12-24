"""Compact batches for translators. Texts that differ only in their numbers share one row.

  split N        libro.jsonl -> es/lotes/loteK.txt   (id<TAB>text; | = line break, ^ = new page, # = a number)
  check FILE     problems of a translated batch (loteK.es.txt), one per line
  merge          every translated batch -> libro.jsonl
"""
import collections
import json
import math
import re
import sys

from main_font import LATIN
from translation_book import BOOK, CODE, LOCALIZATION, load_book, plain

FOLDER = LOCALIZATION / 'es' / 'lotes'
NUMBER = re.compile('[０-９0-9]+')
JAPANESE = re.compile('[\u3040-\u30ff\u4e00-\u9fff]')
SHORT = {'<8001>': '|', '<8036>': '^', '<END>': ''}
WIDE = str.maketrans('０１２３４５６７８９', '0123456789')


def template(source):
    parts = re.split(r'(<[^>]*>)', source)
    return ''.join(SHORT.get(p, '{' + p[1:-1] + '}') if p.startswith('<') else NUMBER.sub('#', p) for p in parts)


def expand(row, text):
    numbers = iter(n.translate(WIDE) for p in CODE.split(row['source']) for n in NUMBER.findall(p))
    text = re.sub(r'\{([^}]*)\}', r'<\1>', text).replace('|', '<8001>').replace('^', '<8036>')
    parts = re.split(r'(<[^>]*>)', text)
    text = ''.join(p if p.startswith('<') else re.sub('#', lambda _: next(numbers), p) for p in parts)
    return text + ('<END>' if row['source'].endswith('<END>') else '')


def groups():
    found = collections.OrderedDict()
    for row in load_book():
        if row['legible'] and JAPANESE.search(plain(row['source'])):
            found.setdefault(template(row['source']), []).append(row)
    return found


def split(count):
    rows = [(items[0]['id'], text) for text, items in groups().items() if not all(r['target'] for r in items)]
    size = math.ceil(sum(len(text) + 6 for _, text in rows) / count)
    batches, used = [[]], 0
    for row in rows:
        if used > size and len(batches) < count:
            batches.append([])
            used = 0
        batches[-1].append(row)
        used += len(row[1]) + 6
    FOLDER.mkdir(parents=True, exist_ok=True)
    for number, batch in enumerate(batches, 1):
        (FOLDER / f'lote{number}.txt').write_text(''.join(f'{i}\t{t}\n' for i, t in batch), encoding='utf8', newline='\n')
        print(f'lote{number}', len(batch), sum(len(t) for _, t in batch))


def read(path):
    rows = {}
    for line in path.read_text(encoding='utf8').splitlines():
        if '\t' in line:
            identifier, text = line.split('\t', 1)
            rows[int(identifier)] = text
    return rows


MARK = re.compile(r'\{[^}]*\}|[|^#]')
ALLOWED = set(LATIN) | set('【】『』○×△□♪…～')


def issues(source, target):
    found = []
    if MARK.findall(source) != MARK.findall(target):
        found.append(f"marcas {''.join(MARK.findall(source))} -> {''.join(MARK.findall(target))}")
    strange = sorted(set(re.sub(r'\{[^}]*\}', '', target)) - ALLOWED)
    if strange:
        found.append('caracteres no permitidos ' + ''.join(strange))
    clean = lambda t: [re.sub(r'\{[^}]*\}', '', x) for x in re.split(r'[|^]', t)]
    limit = max(34, 2 * max(map(len, clean(source))))
    longest = max(map(len, clean(target)))
    if longest > limit:
        found.append(f'linea de {longest} letras, maximo {limit}')
    return found


def check(path):
    source = read(path.with_name(path.name.replace('.es.txt', '.txt')))
    target = read(path)
    bad = [(i, x) for i, t in target.items() if i in source for x in issues(source[i], t)]
    for i, x in bad[:60]:
        print(i, x)
    missing = [i for i in source if i not in target]
    print(f'traducidos={len(target)} de {len(source)} faltan={len(missing)} {missing[:15]} problemas={len(bad)}')


def merge():
    done = {}
    for path in sorted(FOLDER.glob('lote*.es.txt')):
        done.update(read(path))
    book = {row['source']: row for row in load_book()}
    count = bad = 0
    for text, items in groups().items():
        target = done.get(items[0]['id'])
        if target is None:
            continue
        if 'ILEGIBLE' in target or issues(text, target):
            bad += 1
            continue
        for row in items:
            if not row['target']:
                book[row['source']]['target'] = expand(row, target)
                count += 1
    with BOOK.open('w', encoding='utf8', newline='\n') as out:
        for row in book.values():
            out.write(json.dumps(row, ensure_ascii=False) + '\n')
    print(f'aplicados={count} plantillas_rechazadas={bad}')


if __name__ == '__main__':
    command = sys.argv[1]
    if command == 'split':
        split(int(sys.argv[2]))
    elif command == 'check':
        check(FOLDER / sys.argv[2])
    else:
        merge()
