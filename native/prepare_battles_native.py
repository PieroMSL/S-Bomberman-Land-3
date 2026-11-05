"""Use disassembled BATTLES function ranges instead of heuristic merged SDK bodies."""
import json
from pathlib import Path
import tomllib
from prepare_battle_bindings import selectors

ROOT = Path(__file__).resolve().parent


def main():
    symbols = selectors('battles.analyzer.toml')
    main = tomllib.loads((ROOT / 'main.native.toml').read_text())['general']
    stubs = sorted({f'{name}@0x{symbols[name]:08x}' for selector in main['stubs']
                    for name in [selector.split('@')[0]] if name in symbols})
    mapping = ROOT / 'battles.code_ranges.csv'
    assert mapping.is_file()
    records = mapping.read_text().splitlines()
    assert any('0x002A7BF8,' in line for line in records)
    assert any('0x002A7C18,' in line for line in records)
    paths = dict(input=str(ROOT.parent / 'work/original/BATTLES.ELF'),
                 output=str(ROOT / 'generated/battles_native'), ghidra_output=str(mapping))
    lines = ['[general]'] + [f'{name} = {json.dumps(value.replace(chr(92), chr(47)))}'
                               for name, value in paths.items()]
    lines += ['single_file_output = false', 'low_memory_mode = true', 'output_worker_threads = 1',
              'patch_syscalls = false', 'patch_cop0 = false', 'patch_cache = false',
              'stubs = ' + json.dumps(stubs), 'skip = []']
    (ROOT / 'battles.native.toml').write_text('\n'.join(lines) + '\n')
    print(f'BATTLES: {len(records)-1} disassembled ranges and {len(stubs)} kernel SDK bindings.')


if __name__ == '__main__':
    main()
