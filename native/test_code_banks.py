"""Compile the actual bank resolver against small tables to exercise ELF/overlay selection."""
import json
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent


def main():
    modules = json.loads((ROOT.parent / 'reports/overlay_layout.json').read_text())
    names = ['BATTLES'] + [Path(module['source']).stem for module in modules]
    with tempfile.TemporaryDirectory(prefix='bl3-bank-test-') as directory:
        directory = Path(directory)
        (directory / 'ps2_runtime.h').write_text('''#pragma once
#include <cstdint>
class PS2Runtime { public: using RecompiledFunction = void(*)(uint8_t*, void*, PS2Runtime*); };
''')
        for filename in ['game_code_banks.h', 'resolve_game_code.cpp']:
            shutil.copyfile(ROOT / 'generated/banks' / filename, directory / filename)
        source = ['#include "game_code_banks.h"', '#include <cassert>', '#include <cstring>', '#include <vector>']
        for name in names:
            source += [f'void test_{name}(uint8_t*, void*, PS2Runtime*) {{}}',
                       f'extern const uint32_t bank_{name}_g_ps2RecompiledFunctionTableBase = 0x1000;',
                       f'extern const uint32_t bank_{name}_g_ps2RecompiledFunctionTableEnd = 0x1008;',
                       f'PS2Runtime::RecompiledFunction bank_{name}_g_ps2RecompiledFunctionTable[] = {{test_{name}, nullptr}};']
        source += ['unsigned installations = 0;',
                   'void installBattleSdkBindings() { ++installations; bank_BATTLES_g_ps2RecompiledFunctionTable[0] = test_BATTLES; }',
                   'int main() {', 'std::vector<uint8_t> ram(32*1024*1024);',
                   'PS2Runtime::RecompiledFunction function = test_BATTLES;',
                   'bool owned = false;',
                   f'assert(gameCodeBankCount() == {len(names)});',
                   r'setGameCodeElf("C:\\x\\BaTtLeS.ElF");',
                   'assert(installations == 1);',
                   'assert(resolveGameCode(nullptr, 0x1000, function) && function == test_BATTLES);',
                   'assert(replaceGameCode(nullptr, 0x1000, test_A017, owned) && owned);',
                   'assert(resolveGameCode(nullptr, 0x1000, function) && function == test_A017);',
                   'assert(!replaceGameCode(nullptr, 0x1001, test_BATTLES, owned) && owned);',
                   'assert(!replaceGameCode(nullptr, 0x9000, test_BATTLES, owned) && owned);',
                   'assert(resolveGameCode(nullptr, 0x1004, function) && !function);',
                   'assert(resolveGameCode(nullptr, 0x1001, function) && !function);',
                   'assert(resolveGameCode(nullptr, 0x9000, function) && !function);',
                   'setGameCodeElf("SLPM_626.43");',
                   'assert(installations == 1);',
                   'assert(!replaceGameCode(nullptr, 0x1000, test_BATTLES, owned) && !owned);',
                   'assert(!resolveGameCode(ram.data(), 0x1000, function) && !function);',
                   'assert(!resolveGameCode(nullptr, 0x1000, function) && !function);']
        for module in modules:
            name = Path(module['source']).stem
            header = (ROOT.parent / 'work/original/OVL' / module['source']).read_bytes()[:64]
            fingerprint = ''.join(f'\\x{byte:02x}' for byte in header)
            source += ['std::memset(ram.data(), 0, ram.size());',
                       f'std::memcpy(ram.data()+{module["base"]}, "{fingerprint}", 64);',
                       f'assert(resolveGameCode(ram.data(), 0x1000, function) && function == test_{name});',
                       'assert(replaceGameCode(ram.data(), 0x1000, test_BATTLES, owned) && owned);',
                       'assert(resolveGameCode(ram.data(), 0x1000, function) && function == test_BATTLES);',
                       'assert(resolveGameCode(ram.data(), 0x1004, function) && !function);',
                       'assert(!resolveGameCode(ram.data(), 0x1001, function) && !function);',
                       f'ram[{module["base"]}+63] ^= 1;',
                       'assert(!resolveGameCode(ram.data(), 0x1000, function) && !function);']
        source += ['setGameCodeElf("BATTLES.ELF");', 'assert(installations == 2);',
                   'assert(resolveGameCode(nullptr, 0x1000, function) && function == test_BATTLES);',
                   'return 0;', '}']
        (directory / 'test.cpp').write_text('\n'.join(source), encoding='utf-8')
        vswhere = Path('C:/Program Files (x86)/Microsoft Visual Studio/Installer/vswhere.exe')
        installation = subprocess.check_output([str(vswhere), '-latest', '-products', '*', '-requires',
                                               'Microsoft.VisualStudio.Component.VC.Tools.x86.x64',
                                               '-property', 'installationPath'], text=True).strip()
        assert installation, 'MSVC toolchain unavailable'
        (directory / 'run.cmd').write_text(f'''@echo off
call "{installation}\\Common7\\Tools\\VsDevCmd.bat" -arch=x64 -host_arch=x64 >nul
if errorlevel 1 exit /b 1
cl /nologo /std:c++20 /EHsc /utf-8 /I. resolve_game_code.cpp test.cpp /Fe:test.exe
if errorlevel 1 exit /b 1
test.exe
exit /b %errorlevel%
''')
        result = subprocess.run(['cmd', '/c', str(directory / 'run.cmd')], cwd=directory,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        output = result.stdout.decode('utf-8', errors='replace')
        if result.returncode:
            raise RuntimeError(output)
        print(f'Actual C++ resolver passed: {len(names)} banks, 21 fingerprints, bank-specific overrides, missing/misaligned entries, ELF switching and SDK reinstallation.')
        (ROOT.parent / 'reports/native_code_banks_test.log').write_text(output, encoding='utf-8')


if __name__ == '__main__':
    main()
