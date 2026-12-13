"""Build per-ELF BATTLES SDK bindings from pattern matches and checked static evidence."""
from pathlib import Path
import hashlib
import json
import re
import struct
import tomllib

ROOT = Path(__file__).resolve().parent
REPORTS = ROOT.parent / 'reports'


def selectors(filename):
    config = tomllib.loads((ROOT / filename).read_text())['general']
    return {name: int(address, 16) for key in ['stubs', 'entry_points']
            for selector in config.get(key, []) for name, address in [selector.split('@')]}


def elf_bytes(path, address, size):
    data = path.read_bytes()
    phoff = struct.unpack_from('<I', data, 28)[0]
    phentsize, phnum = struct.unpack_from('<HH', data, 42)
    for i in range(phnum):
        kind, offset, base, _, filesz, _, _, _ = struct.unpack_from('<8I', data, phoff + i * phentsize)
        if kind == 1 and base <= address and address + size <= base + filesz:
            return data[offset + address - base:offset + address - base + size]
    raise ValueError(hex(address))


def file_address(path, offset):
    data = path.read_bytes()
    phoff = struct.unpack_from('<I', data, 28)[0]
    phentsize, phnum = struct.unpack_from('<HH', data, 42)
    for i in range(phnum):
        kind, start, base, _, filesz, _, _, _ = struct.unpack_from('<8I', data, phoff + i * phentsize)
        if kind == 1 and start <= offset < start + filesz:
            return base + offset - start
    raise ValueError(hex(offset))


def generate_bindings():
    main_symbols = selectors('main.analyzer.toml')
    battle_symbols = selectors('battles.analyzer.toml')
    game_main = (ROOT / 'game_main.cpp').read_text()
    names = re.findall(r'sdkService<ps2_(?:stubs|syscalls)::(\w+)>', game_main)
    names += re.findall(r'BL3_SDK\(\w+,\s*(\w+)\)', (ROOT / 'reviewed_sdk_bindings.inc').read_text())
    names = sorted(set(names) - {'Name'})
    rows = []
    unresolved = []
    for name in names:
        if name in battle_symbols:
            namespace = 'ps2_syscalls' if name == 'sceSifCallRpc' else 'ps2_stubs'
            rows.append(dict(name=name, address=f'0x{battle_symbols[name]:08x}', namespace=namespace,
                             evidence='BATTLES analyzer SDK pattern match'))
        else:
            unresolved.append(name)
    main_binary = ROOT.parent / 'work/original/SLPM_626.43'
    battle_binary = ROOT.parent / 'work/original/BATTLES.ELF'
    battle_data = battle_binary.read_bytes()
    assert hashlib.sha256(battle_data).hexdigest() == 'a1e6eb7f1ef970884b5ddcc817b22f212ff1805b035e7b15887e9b42aa14838f'
    detail = json.loads((REPORTS / 'battle_sdk_abi_detail.json').read_text())
    disk_ready = next(row['pseudocode'] for row in detail['functions'] if row['address'] == '00280888')
    assert '8000059a' in disk_ready and 'param_1' in disk_ready
    rows.append(dict(name='sceCdDiskReady', address='0x00280888', namespace='ps2_stubs',
                     evidence='Ghidra: SID 0x8000059a, command 0, one 32-bit argument/response'))
    unresolved.remove('sceCdDiskReady')
    pair = elf_bytes(main_binary, 0x111d98, 112)
    pair_matches = [match.start() for match in re.finditer(re.escape(pair), battle_data)]
    assert len(pair_matches) == 1
    helpers = []
    for name, address, size, displacement in [('Copy', 0x111d98, 56, 0), ('FindAddress', 0x111dd0, 56, 56)]:
        payload = elf_bytes(main_binary, address, size)
        offset = pair_matches[0] + displacement
        helpers.append(dict(name=name, main_address=f'0x{address:08x}', byte_count=size,
                            main_bytes_sha256=hashlib.sha256(payload).hexdigest(),
                            battle_address=f'0x{file_address(battle_binary, offset):08x}',
                            status='Unique exact 112-byte helper pair; Ghidra kernel setup references both addresses.'))
    private_load = battle_symbols.get('_sceSifLoadModule')
    assert private_load == 0x2a79d0
    abi = json.loads((REPORTS / 'battle_sdk_abi.json').read_text())
    loader = next(row['pseudocode'] for row in abi['functions'] if row['address'] == '002a79d0')
    assert '*param_4 = DAT_00572284' in loader and 'param_5,0,0x572280' in loader
    result = dict(bindings=rows, missing_public_services=unresolved, kernel_helpers=helpers,
                  private_load_module=dict(address=f'0x{private_load:08x}' if private_load else None,
                                           abi='Ghidra confirms a3 start-result pointer and t0 RPC selector; SDK wrappers select command 0.'),
                  runtime_registration='Installed into BATTLES table on each successful ELF selection; runtime execution remains unverified.',
                  coverage='SDK pattern matches and exact bytes are static evidence only; no BATTLES runtime execution verified.')
    (REPORTS / 'native_battle_sdk_proposal.json').write_text(json.dumps(result, indent=2) + '\n')
    lines = ['// Proposal only: BATTLES analyzer matches, not runtime-tested.',
             '// Insert into per-ELF registration that writes the selected code bank table.']
    lines += [f'BL3_BATTLE_SDK({row["address"]}u, {row["namespace"]}::{row["name"]})' for row in rows]
    (REPORTS / 'native_battle_sdk_proposal.inc').write_text('\n'.join(lines) + '\n')
    lines = ['// BATTLES.ELF SHA256 a1e6eb7f1ef970884b5ddcc817b22f212ff1805b035e7b15887e9b42aa14838f',
             '// Generated from checked SDK pattern matches and Ghidra evidence.']
    lines += [f'BL3_BATTLE_SDK({row["address"]}u, {row["namespace"]}::{row["name"]})' for row in rows]
    for helper in helpers:
        lines += [f'BL3_BATTLE_SDK({helper["battle_address"]}u, ps2_syscalls::{helper["name"]})']
    lines += [f'BL3_BATTLE_CUSTOM(0x{private_load:08x}u, battleLoadModule)',
              # _sceSifLoadModuleBuffer: IRX images copied from IRX.MRG into IOP heap.
              'BL3_BATTLE_CUSTOM(0x002a73c0u, battleLoadModuleBuffer)',
              'BL3_BATTLE_CUSTOM(0x002a12c0u, battleTtyWrite)',
              'BL3_BATTLE_CUSTOM(0x0027fde8u, battleLayerSearchFile)',
              'BL3_BATTLE_CUSTOM(0x0027f850u, battleSetDiscCallback)',
              'BL3_BATTLE_CUSTOM(0x00280b48u, battleReadDisc)']
    (ROOT / 'battle_sdk_bindings.inc').write_text('\n'.join(lines) + '\n')
    return result


def main():
    result = generate_bindings()
    rows, unresolved, helpers = result['bindings'], result['missing_public_services'], result['kernel_helpers']
    print(json.dumps(dict(binding_count=len(rows), unresolved=unresolved, kernel_helpers=helpers,
                          private_load_module=result['private_load_module']), indent=2))


if __name__ == '__main__':
    main()
