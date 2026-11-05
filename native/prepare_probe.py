"""Derive reproducible code-generation probes, without automatic NOP patches."""
from pathlib import Path
import re
import tomllib

ROOT = Path(__file__).resolve().parent
for name in ['main', 'battles']:
    text = (ROOT / f'{name}.analyzer.toml').read_text(encoding='utf-8')
    text, count = re.subn(r'^output = .*$', f'output = "./native/generated/{name}/"', text, count=1, flags=re.M)
    assert count == 1
    text = text.replace('single_file_output = false', 'single_file_output = false\nlow_memory_mode = true\noutput_worker_threads = 1')
    text = re.sub(r'^patch_(cop0|cache) = true$', r'patch_\1 = false', text, flags=re.M)
    text = re.sub(r'^\[patches\]\n.*?(?=^\[performance\])', '', text, flags=re.M | re.S)
    # SDK address matches are hypotheses. Preserve code until each binding is reviewed.
    text, count = re.subn(r'^stubs = \[.*?^\]', 'stubs = []', text, count=1, flags=re.M | re.S)
    assert count == 1
    result = tomllib.loads(text)
    assert result['general']['skip'] == [] and result['general']['stubs'] == []
    assert not result.get('patches')
    (ROOT / f'{name}.probe.toml').write_text(text, encoding='utf-8')
    print(f'{name}: no skipped functions, no forced SDK stubs, no automatic instruction patches')
