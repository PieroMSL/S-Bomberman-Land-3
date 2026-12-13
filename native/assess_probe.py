"""Check ps2xRecomp reports independently of process exit status."""
import re


def parse_report(text):
    summary = re.findall(r'Warnings:\s*(\d+),\s*errors:\s*(\d+)', text)
    if not summary:
        return {'report_present': False, 'warnings': None, 'errors': None, 'passes_generation_gate': False}
    warnings, errors = map(int, summary[-1])
    return dict(report_present=True, warnings=warnings, errors=errors,
                passes_generation_gate=errors == 0 and 'Recompilation completed successfully' in text)
