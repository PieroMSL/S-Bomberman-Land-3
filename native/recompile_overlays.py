"""Generate each overlay independently; fail on missing maps or reported errors."""
import json
from pathlib import Path
import subprocess
import sys
from assess_probe import parse_report

ROOT = Path(__file__).resolve().parents[1]


def main():
    modules = json.loads((ROOT / 'reports/overlay_layout.json').read_text())
    executable = ROOT / 'native/build/tools/ps2xRecomp/ps2_recomp.exe'
    results = []
    for module in modules:
        name = Path(module['source']).stem
        mapping = ROOT / f'native/analysis/overlay_maps/{name}.elf.csv'
        if not mapping.is_file():
            raise ValueError('Missing disassembly map: ' + str(mapping))
        config = ROOT / f'native/analysis/{name}.toml'
        output = ROOT / f'native/generated/overlays/{name}'
        values = dict(input=module['analysis_elf'], output=str(output), ghidra_output=str(mapping))
        lines = ['[general]'] + [f'{k} = {json.dumps(v.replace(chr(92), chr(47)))}' for k, v in values.items()]
        lines += ['single_file_output = false', 'low_memory_mode = true', 'output_worker_threads = 1',
                  'patch_syscalls = false', 'patch_cop0 = false', 'patch_cache = false', 'stubs = []', 'skip = []']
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
    (ROOT / 'reports/native_overlay_generation.json').write_text(json.dumps(results, indent=2))
    return all(r['process_exit'] == 0 and r['passes_generation_gate'] for r in results)


if __name__ == '__main__':
    sys.exit(0 if main() else 1)
