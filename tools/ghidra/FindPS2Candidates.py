# -*- coding: utf-8 -*-
# Ghidra Jython script. Run after ELF import and R5900 analysis.
# @category PS2
"""Export evidence candidates; names and loop heuristics do not prove roles."""
import json
import re
from ghidra.program.model.listing import CodeUnit

args = getScriptArgs()
output = args[0] if args else str(askFile('Save candidate JSON', 'Save'))
fm = currentProgram.getFunctionManager()
listing = currentProgram.getListing()
refs = currentProgram.getReferenceManager()
keywords = re.compile(r'pad|controller|syncv|vblank|render|scegs|scedma|rwengine|rwcamera|font|msg\.mgc|cddata|\.bin', re.I)
evidence = {}


def mark(function, item):
    if function is not None:
        key = str(function.getEntryPoint())
        if key not in evidence:
            evidence[key] = {'address': key, 'name': function.getName(), 'evidence': []}
        evidence[key]['evidence'].append(item)


for data in listing.getDefinedData(True):
    if monitor.isCancelled():
        break
    if data.hasStringValue():
        value = unicode(data.getValue())
        if keywords.search(value):
            for ref in refs.getReferencesTo(data.getAddress()):
                mark(fm.getFunctionContaining(ref.getFromAddress()),
                     {'kind': 'string_xref', 'at': str(ref.getFromAddress()), 'text': value[:240]})

loops = []
for function in fm.getFunctions(True):
    if monitor.isCancelled():
        break
    if keywords.search(function.getName()):
        mark(function, {'kind': 'name_candidate'})
    backedges, calls = [], 0
    for instruction in listing.getInstructions(function.getBody(), True):
        flow = instruction.getFlowType()
        if flow.isCall():
            calls += 1
        if flow.isJump():
            for target in instruction.getFlows():
                if target.compareTo(instruction.getAddress()) <= 0 and function.getBody().contains(target):
                    if len(backedges) < 20:
                        backedges.append({'from': str(instruction.getAddress()), 'to': str(target)})
    if backedges:
        loops.append({'address': str(function.getEntryPoint()), 'name': function.getName(),
                      'direct_calls': calls, 'backedges': backedges})

hardware = []
# Addresses are PS2 hardware locations, not game function addresses.
for address, role in [(0x10003000, 'GIF control'), (0x1000a000, 'GIF DMA channel'),
                      (0x12000000, 'GS privileged registers'), (0x12001000, 'GS CSR')]:
    for ref in refs.getReferencesTo(toAddr(address)):
        function = fm.getFunctionContaining(ref.getFromAddress())
        row = {'kind': 'hardware_xref', 'at': str(ref.getFromAddress()), 'target': hex(address), 'role': role}
        hardware.append(row)
        mark(function, row)

result = {'program': currentProgram.getName(), 'language': str(currentProgram.getLanguageID()),
          'cancelled': monitor.isCancelled(), 'role_candidates': list(evidence.values()),
          'loop_candidates': sorted(loops, key=lambda x: x['direct_calls'], reverse=True)[:100],
          'hardware_refs': hardware,
          'limitations': ['Static candidates only; indirect calls and unresolved constants may be missing.',
                         'Validate frame/input/render roles in PCSX2. Loop list capped at 100.']}
with open(output, 'w') as stream:
    json.dump(result, stream, indent=2, ensure_ascii=True)
print('Saved ' + output)
