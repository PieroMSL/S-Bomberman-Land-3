"""Use disassembled code ranges for the first native main executable build."""
import csv
from pathlib import Path
import re
import tomllib

ROOT = Path(__file__).resolve().parent
source = (ROOT / 'main.ghidra.toml').read_text(encoding='utf-8')
rows = list(csv.DictReader((ROOT / 'main.code_ranges.csv').open()))
assert rows and all(int(row['End'], 0) > int(row['Start'], 0) for row in rows)
source = re.sub(r'^output = .*$', 'output = "./native/generated/main_native/"', source, flags=re.M)
source = re.sub(r'^ghidra_output = .*$', 'ghidra_output = "./native/main.code_ranges.csv"', source, flags=re.M)
source = source.replace('single_file_output = false', 'single_file_output = false\nlow_memory_mode = true\noutput_worker_threads = 1')
source = source.replace('patch_cop0 = true', 'patch_cop0 = false').replace('patch_cache = true', 'patch_cache = false')
parsed = tomllib.loads(source)
assert not parsed['general']['skip'] and not parsed.get('patches')
(ROOT / 'main.native.toml').write_text(source, encoding='utf-8')
print(f'{len(rows)} Ghidra code ranges; no automatic instruction patches')
