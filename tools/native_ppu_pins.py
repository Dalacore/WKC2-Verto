"""Find the lifted PPU functions that native_ppu_render.cpp replaces, and check their pins.

CMake runs this at configure time with the lift directory. For each replaced function it looks up
the defining translation unit and hashes the lifted body (the text from its signature line to the
closing brace). Only when every body matches its pin does it print one "<function> <file>" line
per function and exit 0; CMake then renames those definitions to <function>_lifted and compiles
the C++ replacements. Any mismatch (another lift, another game version, a hook that rewrote a body)
prints the reason on stderr and exits 1, and the build keeps the lifted code unchanged.

--print-pins prints the current hashes instead (for updating PINS after a deliberate re-lift).
"""
import hashlib
import sys
from pathlib import Path

# BLUS30784 v1.01 lift (wkc2-generated-101): the mxlib render-list packet allocator, the per-list
# scratch allocator and the 16-byte state packet emitter. See native_ppu_render.cpp.
PINS = {
    'func_00C5F984': '97d2e97c5897a9544edec06bd412e587d7cc82a4abbf7cf4ba728d35e0dc79ed',
    'func_00B2F754': '28444ea65b3f662cc0ab076de9cb63cd956afe7b166464eb2dc30f95012f9122',
    'func_00AFF8C4': '631d1eb3a2e6a7fd01093f0c9dccb15635bced5b4ad2609b429692f0e0fef240',
}


def body(text, name):
    sig = 'void %s(ppu_context* ctx) {\n' % name
    i = text.find(sig)
    if i < 0:
        return None
    j = text.find('\n}\n', i)
    return text[i:j + 3] if j >= 0 else None


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    show = '--print-pins' in sys.argv
    lift = Path(args[0])
    found = {}
    for path in sorted(lift.glob('ppu_recomp_*.cpp')):
        text = path.read_text(encoding='latin-1')
        for name in PINS:
            if name in found:
                continue
            b = body(text, name)
            if b is not None:
                found[name] = (path.name, hashlib.sha256(b.encode('latin-1')).hexdigest())
        if len(found) == len(PINS):
            break
    if show:
        for name in PINS:
            print(name, *(found.get(name) or ('missing', '-')))
        return 0
    bad = [n for n in PINS if n not in found or found[n][1] != PINS[n]]
    if bad:
        for n in bad:
            print('native PPU port: %s %s' % (n, 'not found' if n not in found else
                  'body changed (pin %s, now %s)' % (PINS[n], found[n][1])), file=sys.stderr)
        return 1
    for n in PINS:
        print(n, found[n][0])
    return 0


if __name__ == '__main__':
    sys.exit(main())
