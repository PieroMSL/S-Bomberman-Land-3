"""Create the folder the port reads for the Spanish game.

usage: build_localized_folder.py <folder with translated files> <output folder>

The runtime takes every disc file from the folder that holds SLPM_626.43 before looking at the ISO.
The output folder therefore holds the translated files as copies, and hard links to the extracted
originals for everything else, so it takes almost no disk space. The originals are never written.
"""
import os
from pathlib import Path
import shutil
import sys

import small_text

ORIGINAL = Path(__file__).resolve().parents[1] / 'work/original'
EXECUTABLE = 'SLPM_626.43'
TEXTS = Path(__file__).resolve().parents[1] / 'native/localization/es/ejecutable.json'
# Answers of the yes/no windows, stored in the executable as 8-byte Shift-JIS slots. The game looks every two bytes up
# in the font, so F04B is the private code main_font.extend_font gives to the accented i.
YES_NO = bytes.fromhex('82cd82a200000000 82a282a282a60000')
SI_NO = bytes.fromhex('8272f04b00000000 826d828f00000000')


def translate_executable(data, texts=None):
    if data.count(YES_NO) != 6:
        raise ValueError('unexpected yes/no texts in the executable')
    return small_text.translate(data, small_text.load(TEXTS) if texts is None else texts).replace(YES_NO, SI_NO)


def build(translated, output, original=ORIGINAL):
    replaced = {p.name.upper(): p for p in Path(translated).iterdir() if p.is_file()}
    known = {p.name.upper() for p in Path(original).iterdir() if p.is_file()}
    if not replaced or set(replaced) - known:
        raise SystemExit(f'not disc files: {sorted(set(replaced) - known) or "empty folder"}')
    output = Path(output)
    if output.resolve() == Path(original).resolve():
        raise SystemExit('the output cannot be the original folder')
    linked = copied = 0
    for source in Path(original).rglob('*'):
        if not source.is_file():
            continue
        relative = source.relative_to(original)
        target = output / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        target.unlink(missing_ok=True)  # never write through an old link into the original
        translation = replaced.get(source.name.upper()) if len(relative.parts) == 1 else None
        if translation:
            shutil.copyfile(translation, target)
            copied += 1
        elif relative.as_posix() == EXECUTABLE:
            target.write_bytes(translate_executable(source.read_bytes()))
            copied += 1
        else:
            os.link(source, target)
            linked += 1
    return copied, linked


if __name__ == '__main__':
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    print('copied %d, linked %d' % build(sys.argv[1], sys.argv[2]))
