"""Check that every write of a flag folded into g_vm_slow also flips its bit.

The lifted code's inline guest accessors (ppu_recomp.h) test one word, g_vm_slow, instead of the
individual flags (ps3recomp runtime/memory/vm_slow.h). A write to any of those flags that does not
also call vm_slow_set() would let inline stores skip a diagnostic or an SPU reservation check. This
scans the runtime, the HLE libraries and this port for assignments to the folded flags and fails
unless each one is a zero/null definition or carries vm_slow_set(...) or a "vm_slow:" note on the
same line. Test sources are skipped (they set flags on purpose).

usage: check_vm_slow_writers.py <ps3recomp dir> <port src dir>
"""
import re
import sys
from pathlib import Path

FLAGS = ['g_vm_inline', 'g_ppu_store_trace_hook', 'g_barrier_sync_watch', 'g_null_sweep_hi',
         'g_spu_coh_armed', 's_coh_armed']
ASSIGN = re.compile(r'\b(%s)\s*(\|=|&=|\+=|-=|=(?!=))' % '|'.join(FLAGS))
ZERO_DEF = re.compile(r'=\s*(0|0u|nullptr|NULL)\s*;')


def scan(root, dirs):
    bad = []
    for d in dirs:
        base = Path(root) / d
        if not base.exists():
            continue
        for p in base.rglob('*'):
            if p.suffix not in ('.c', '.cpp', '.h', '.hpp') or 'tests' in p.parts or 'scratch' in p.parts:
                continue
            for n, line in enumerate(p.read_text(encoding='latin-1').splitlines(), 1):
                code = line.split('//')[0]
                m = ASSIGN.search(code)
                if not m or code.lstrip().startswith(('*', '/*', '#define')):
                    continue
                if 'vm_slow_set' in line or 'vm_slow:' in line:
                    continue
                if ZERO_DEF.search(code) and re.search(r'\b(int|uint32_t|void|extern)\b', code[:m.start()]):
                    continue   # a definition with a zero initializer
                bad.append('%s:%d: %s' % (p, n, line.strip()))
    return bad


def main():
    ps3recomp, port = sys.argv[1], sys.argv[2]
    bad = scan(ps3recomp, ['runtime', 'libs']) + scan(port, ['.'])
    for b in bad:
        print('flag written without vm_slow_set:', b)
    if bad:
        return 1
    print('vm_slow writers: ok')
    return 0


if __name__ == '__main__':
    sys.exit(main())
