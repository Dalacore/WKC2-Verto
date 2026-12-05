"""run_mapped.py -- run one of WK2D's v1.00 hook installers against a v1.01 lift.

WK2D's installers (tools/apply_port_hooks.py, tools/apply_diagnostics.py) name v1.00 function
addresses, labels and return addresses as 8-digit hex inside their source text. This runner reads
the installer, replaces every such address that appears in the verified map (map_v101.json:
functions, inner addresses, overrides) with its v1.01 address, and executes the result with the
original arguments. Addresses not in the map are left alone and reported if they look like code
addresses, so an unmapped hook fails loudly in the installer instead of silently patching the
wrong function. The installer files themselves are not modified.

usage: python run_mapped.py <map.json> <installer.py> [installer args...]
"""
import json, re, sys

mp = json.load(open(sys.argv[1]))
script = sys.argv[2]
table = {}
for k, v in mp['functions'].items():
    table[k.upper()] = v['v101'].upper()
for k, v in mp.get('inner', {}).items():
    table[k.upper()] = v.upper()
for k, v in mp.get('overrides', {}).items():
    table[k.upper()] = v.upper()

src = open(script, encoding='utf-8').read()
seen, unmapped = set(), set()


def sub(m):
    h = m.group(0).upper()
    if h in table:
        seen.add(h)
        return table[h]
    if 0x00010000 <= int(h, 16) < 0x01060000:
        unmapped.add(h)
    return m.group(0)


out = re.sub(r'(?<![0-9A-Fa-f])[0-9A-Fa-f]{8}(?![0-9A-Fa-f])', sub, src)
print('[run_mapped] %s: %d address(es) mapped to v1.01' % (script.replace('\\', '/').split('/')[-1], len(seen)))
if unmapped:
    print('[run_mapped] WARNING unmapped code-range addresses: ' + ', '.join(sorted(unmapped)))
sys.argv = [script] + sys.argv[3:]
exec(compile(out, script, 'exec'), {'__name__': '__main__', '__file__': script})
