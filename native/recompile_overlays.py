"""Generate each overlay independently; fail on missing maps or reported errors."""
import csv
import struct
import json
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]


# Ghidra stopped these functions at JR, leaving their case bodies outside
# the map. Keep each existing continuation as a separate registered chunk.
MINIGAME_SWITCHES = (
    # owner, first case, continuation, table, number of entries
    (0x3F8BA0, 0x3F8BC8, 0x3F8F50, 0x49CFC0, 75),
    (0x3F8F90, 0x3F8FB8, 0x3F9334, 0x49D0F0, 75),
    (0x3F9380, 0x3F93A8, 0x3F9754, 0x49D220, 75),
    (0x43D170, 0x43D234, 0x43D590, 0x49D520, 8),
    (0x471840, 0x471AE0, 0x471B3C, 0x49D6A0, 8),
    (0x477AD0, 0x477B24, 0x477BE0, 0x49D780, 16),
)


# The inner switch (0x3fba84) is inside the first case of the outer one.
A314_SWITCHES = (
    (0x3FBA30, 0x3FBA5C, 0x3FBB7C, 0x469700, 14),
    (0x3FBA30, 0x3FBA8C, 0x3FBB7C, 0x4696E0, 6),
)
SWITCH_MAPS = {"MINIGAME": (0x3B8180, MINIGAME_SWITCHES),
               "A314": (0x3F8E80, A314_SWITCHES)}


def switch_map(mapping, elf, name):
    expected_base, switches = SWITCH_MAPS[name]
    data = Path(elf).read_bytes()
    phoff = struct.unpack_from('<I', data, 28)[0]
    segment, offset, base = struct.unpack_from('<III', data, phoff)
    if segment != 1 or base != expected_base:
        raise ValueError(f'Unexpected {name} ELF layout')
    with mapping.open(newline='') as src:
        rows = list(csv.DictReader(src))
    by_start = {int(row['Start'], 16): row for row in rows}
    for owner, first, end, table, count in switches:
        row = by_start[owner]
        targets = struct.unpack_from(f'<{count}I', data, offset + table - base)
        if (int(row['End'], 16) not in (first, end) or end not in by_start
                or any(owner < addr < end for addr in by_start)
                or min(targets) != first or any(t % 4 or t >= end for t in targets)):
            raise ValueError(f'Unexpected switch at {owner:#x}')
        row.update(End=f'0x{end:08X}', Size=str(end - owner))
    result = mapping.with_suffix('.switches.csv')
    with result.open('w', newline='') as dst:
        writer = csv.DictWriter(dst, fieldnames=rows[0].keys())
        writer.writeheader()
        writer.writerows(rows)
    return result


def main():
    from assess_probe import parse_report
    modules = json.loads((ROOT / 'reports/overlay_layout.json').read_text())
    executable = ROOT / 'native/build/tools/ps2xRecomp/ps2_recomp.exe'
    results = []
    selected = set(sys.argv[1:])
    for module in modules:
        name = Path(module['source']).stem
        if selected and name not in selected:
            continue
        mapping = ROOT / f'native/analysis/overlay_maps/{name}.elf.csv'
        if not mapping.is_file():
            raise ValueError('Missing disassembly map: ' + str(mapping))
        if name in SWITCH_MAPS:
            mapping = switch_map(mapping, module['analysis_elf'], name)
        config = ROOT / f'native/analysis/{name}.toml'
        output = ROOT / f'native/generated/overlays/{name}'
        values = dict(input=module['analysis_elf'], output=str(output), ghidra_output=str(mapping))
        lines = ['[general]'] + [f'{k} = {json.dumps(v.replace(chr(92), chr(47)))}' for k, v in values.items()]
        lines += ['single_file_output = false', 'low_memory_mode = true', 'output_worker_threads = 1',
                  'patch_syscalls = false', 'patch_cop0 = false', 'patch_cache = false', 'stubs = []', 'skip = []']
        # Functions reached only through pointers, recovered by scanning the overlay's data.
        entries = ROOT / f'native/analysis/overlay_entries/{name}.txt'
        points = entries.read_text().split() if entries.is_file() else []
        if name == 'A314':
            # The first case restores ra in its branch delay slot and skips LD.
            points.append('0x3fbb80')
        if points:
            lines.append('entry_points = ' + json.dumps(points))
        config.write_text('\n'.join(lines) + '\n')
        log = ROOT / f'reports/native_overlay_{name}.log'
        with log.open('w', encoding='utf-8') as stream:
            process = subprocess.run([str(executable), str(config)], cwd=ROOT, stdout=stream,
                                     stderr=subprocess.STDOUT, creationflags=subprocess.CREATE_NO_WINDOW)
        result = parse_report(log.read_text(encoding='utf-8', errors='replace'))
        result.update(name=name, process_exit=process.returncode,
                      generated_cpp_files=len(list(output.glob('*.cpp'))))
        results.append(result)
        print(f"{name}: {result['generated_cpp_files']} C++ files; {result['errors']} errors", flush=True)
    report = ROOT / ('reports/native_overlay_generation.json' if not selected else
                     'reports/native_overlay_generation_' + '_'.join(sorted(selected)) + '.json')
    report.write_text(json.dumps(results, indent=2))
    return all(r['process_exit'] == 0 and r['passes_generation_gate'] for r in results)


if __name__ == '__main__':
    sys.exit(0 if main() else 1)
