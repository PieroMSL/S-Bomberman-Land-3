"""Give independently compiled code banks unique symbols and emit a RAM-bound resolver."""
import json
from pathlib import Path
import re
import hashlib

ROOT = Path(__file__).resolve().parent
TOKEN = re.compile(r'\b[A-Za-z_][A-Za-z_0-9]*\b')
TABLE_NAMES = ['g_ps2RecompiledFunctionTableBase', 'g_ps2RecompiledFunctionTableEnd',
               'g_ps2RecompiledFunctionTableSlotCount', 'g_ps2RecompiledFunctionTable',
               'GeneratedFunctionTableInitializer', 'g_generatedFunctionTableInitializer',
               'PS2_RECOMPILED_FUNCTIONS_H']


def transform(text, names):
    return TOKEN.sub(lambda match: names.get(match[0], match[0]), text)


def write_changed(path, text):
    if not path.exists() or path.read_text(encoding='utf-8') != text:
        path.write_text(text, encoding='utf-8')


def bank(name, source):
    assert re.fullmatch(r'[A-Za-z_][A-Za-z_0-9]*', name), name
    destination = ROOT / 'generated/banks' / name
    destination.mkdir(parents=True, exist_ok=True)
    header = (source / 'ps2_recompiled_functions.h').read_text()
    functions = re.findall(r'^void (\w+)\(', header, re.M)
    assert functions
    assert len(set(functions)) == len(functions), name
    mapping = {symbol: f'bank_{name}_{symbol}' for symbol in functions + TABLE_NAMES}
    expected = set()
    for path in source.iterdir():
        if path.suffix not in ('.cpp', '.h'):
            continue
        text = path.read_text(encoding='utf-8')
        text = text.replace('<ps2_recompiled_functions.h>', f'"bank_{name}_functions.h"')
        text = text.replace('<ps2_recompiled_stubs.h>', f'"bank_{name}_stubs.h"')
        text = transform(text, mapping)
        filename = f'bank_{name}_functions.h' if path.name == 'ps2_recompiled_functions.h' else (
            f'bank_{name}_stubs.h' if path.name == 'ps2_recompiled_stubs.h' else path.name)
        expected.add(filename)
        write_changed(destination / filename, text)
    # Changing from heuristic to Ghidra names must not leave stale C++ in CMake's glob.
    for path in destination.iterdir():
        if path.suffix in ('.cpp', '.h') and path.name not in expected:
            path.unlink()
    print(f'{name}: {len(functions)} uniquely named functions', flush=True)
    return len(functions)


def resolver_source(modules, bank_names, original):
    assert len(bank_names) == len(set(bank_names))
    assert len(modules) + 1 == len(bank_names)
    declarations = []
    for name in bank_names:
        declarations += [f'extern const uint32_t bank_{name}_g_ps2RecompiledFunctionTableBase;',
                         f'extern const uint32_t bank_{name}_g_ps2RecompiledFunctionTableEnd;',
                         f'extern PS2Runtime::RecompiledFunction bank_{name}_g_ps2RecompiledFunctionTable[];']
    code = ['#include "game_code_banks.h"', '#include <atomic>', '#include <cstring>',
            '#include <iostream>', '#include <algorithm>'] + declarations
    overlays = [Path(m['source']).stem for m in modules]
    code += ['// Every overlay loads above the main ELF: calls into main code skip the overlay scan.',
             'static const uint32_t lowestOverlayAddress = std::min({' + ', '.join(f'bank_{n}_g_ps2RecompiledFunctionTableBase' for n in overlays) + '});']
    code += ['void installBattleSdkBindings();',
             'namespace { std::atomic<bool> battlesActive{false}; }',
             f'uint32_t gameCodeBankCount() {{ return {len(bank_names)}u; }}',
             'void setGameCodeElf(std::string_view path) {',
             '  const auto separator = path.find_last_of("/\\\\");',
             '  if (separator != std::string_view::npos) path.remove_prefix(separator + 1);',
             '  constexpr std::string_view expected = "BATTLES.ELF";',
             '  bool battles = path.size() == expected.size();',
             '  for (size_t i = 0; battles && i < expected.size(); ++i) {',
             "    const char c = path[i] >= 'a' && path[i] <= 'z' ? path[i] - ('a'-'A') : path[i];",
             '    battles = c == expected[i];', '  }',
             '  if (battles) installBattleSdkBindings();',
             '  battlesActive.store(battles, std::memory_order_release);',
             '  std::cerr << "[native:banks] selected=" << (battles ? "BATTLES" : "main+overlays")',
             '            << " compiled=" << gameCodeBankCount() << std::endl;', '}',
             'static PS2Runtime::RecompiledFunction* gameCodeSlot(const uint8_t* ram, uint32_t address, bool& owned) {',
             '  owned = false;',
             '  if (battlesActive.load(std::memory_order_acquire)) {',
             '    owned = true;',
             '    if (address >= bank_BATTLES_g_ps2RecompiledFunctionTableBase && address < bank_BATTLES_g_ps2RecompiledFunctionTableEnd && !(address & 3u))',
             '      return &bank_BATTLES_g_ps2RecompiledFunctionTable[(address-bank_BATTLES_g_ps2RecompiledFunctionTableBase)/4];',
             '    return nullptr; // An absent battle entry must never execute main-ELF code.',
             '  }', '  if (address < lowestOverlayAddress || !ram || (address & 3u)) return nullptr;']
    fingerprints = set()
    for module in modules:
        name = Path(module['source']).stem
        assert name in bank_names
        raw = (original / module['source']).read_bytes()
        assert hashlib.sha256(raw).hexdigest() == module['source_sha256'], name
        header = raw[:64]
        assert len(header) == 64 and header[:4] == b'MWo3', name
        assert header not in fingerprints, name
        fingerprints.add(header)
        assert 0 <= module['base'] <= 32 * 1024 * 1024 - 64, name
        fingerprint = ''.join(f'\\x{b:02x}' for b in header)
        code += [f'  if (address >= bank_{name}_g_ps2RecompiledFunctionTableBase && address < bank_{name}_g_ps2RecompiledFunctionTableEnd',
                 f'      && std::memcmp(ram + 0x{module["base"]:x}u, "{fingerprint}", 64) == 0) {{',
                 '    owned = true;',
                 f'    return &bank_{name}_g_ps2RecompiledFunctionTable[(address-bank_{name}_g_ps2RecompiledFunctionTableBase)/4];', '  }']
    code += ['  return nullptr;', '}',
             'bool resolveGameCode(const uint8_t* ram, uint32_t address, PS2Runtime::RecompiledFunction& function) {',
             '  bool owned = false;', '  const auto slot = gameCodeSlot(ram, address, owned);',
             '  function = slot ? *slot : nullptr;', '  return owned;', '}',
             'bool replaceGameCode(const uint8_t* ram, uint32_t address, PS2Runtime::RecompiledFunction function, bool& owned) {',
             '  const auto slot = gameCodeSlot(ram, address, owned);',
             '  if (!slot) return false;', '  *slot = function;', '  return true;', '}']
    return '\n'.join(code) + '\n'


def main():
    modules = json.loads((ROOT.parent / 'reports/overlay_layout.json').read_text())
    from assess_probe import parse_report
    report = parse_report((ROOT.parent / 'reports/native_recompile_battles_mapped.log').read_text())
    assert report['passes_generation_gate'], report
    banks = [('BATTLES', ROOT / 'generated/battles_native')]
    banks += [(Path(m['source']).stem, ROOT / 'generated/overlays' / Path(m['source']).stem) for m in modules]
    counts = {name: bank(name, source) for name, source in banks}
    code = resolver_source(modules, [name for name, _ in banks], ROOT.parent / 'work/original/OVL')
    write_changed(ROOT / 'generated/banks/resolve_game_code.cpp', code)
    write_changed(ROOT / 'generated/banks/game_code_banks.h', '''#pragma once
#include "ps2_runtime.h"
#include <string_view>
uint32_t gameCodeBankCount();
void setGameCodeElf(std::string_view path);
// True means the selected bank owns this address, including when function is absent.
bool resolveGameCode(const uint8_t* ram, uint32_t address, PS2Runtime::RecompiledFunction& function);
// A true owned output prevents callers from changing the main table after a bank rejects an address.
bool replaceGameCode(const uint8_t* ram, uint32_t address, PS2Runtime::RecompiledFunction function, bool& owned);
''')
    from prepare_battle_bindings import generate_bindings
    generate_bindings()
    write_changed(ROOT / 'generated/banks/battle_sdk_bindings.cpp', (ROOT / 'battle_sdk_bindings.cpp').read_text())
    write_changed(ROOT / 'generated/banks/battle_sdk_bindings.inc', (ROOT / 'battle_sdk_bindings.inc').read_text())
    write_changed(ROOT.parent / 'reports/native_code_banks.json', json.dumps({
        'banks': counts, 'bank_count': len(counts), 'function_count': sum(counts.values()),
        'selector': 'loaded ELF identity plus exact 64-byte MWo3 RAM fingerprints',
        'integrated_into_runtime': False,
    }, indent=2) + '\n')
    print('RAM header fingerprints select overlays; no code is interpreted by this resolver')


if __name__ == '__main__':
    main()
