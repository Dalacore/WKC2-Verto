"""SPU function finder: a switch table is read to its own bounds check, not to a blanket cap.

Usage: test_spu_jump_tables.py <ps3recomp SDK dir>

Synthetic code (encoded here, checked through the SDK disassembler) covers:
  * a 40-entry TABLE-RELATIVE switch (clgti 39): every entry, including the eight past the
    walk's 32-entry cap, becomes a function start;
  * a 40-entry ABSOLUTE switch reached by a brz-gated jump to a shared `bi`, with the bound OR-ed
    into the exit condition: same, and no table-relative reading is added past the cap;
  * a 4-entry switch followed by code-like data: the bound is 4 (the walk's own behaviour for the
    first 32 words is unchanged -- that is what keeps every existing lift byte-identical);
  * a 40-entry table with NO bounds check: still capped at 32 (no bound, no guess).
With the private WKC2 images present (work/wkc2-analysis/spu-images next to the SDK), it also checks
that the detector alone now finds the pinned table entries of images 15, 17 and 20 (build_spu.py
keeps the pins anyway).
"""
import hashlib
import importlib.util
import struct
import sys
from pathlib import Path

sdk = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parents[3] / 'wk2d_work/work/deps/ps3recomp'
sys.path.insert(0, str(sdk / 'tools'))
import find_spu_functions as F  # noqa: E402
from spu_disasm import disassemble_spu  # noqa: E402


def rr(op11, rt, ra, rb): return (op11 << 21) | (rb << 14) | (ra << 7) | rt
def ri7(op11, rt, ra, i7): return (op11 << 21) | ((i7 & 0x7F) << 14) | (ra << 7) | rt
def ri10(op8, rt, ra, i10): return (op8 << 24) | ((i10 & 0x3FF) << 14) | (ra << 7) | rt
def ri16(op9, rt, i16): return (op9 << 23) | ((i16 & 0xFFFF) << 7) | rt
def ila(rt, v): return (0x21 << 25) | ((v & 0x3FFFF) << 7) | rt
def shli(rt, ra, n): return ri7(0x07B, rt, ra, n)
def clgti(rt, ra, n): return ri10(0x5C, rt, ra, n)
def lqx(rt, ra, rb): return rr(0x1C4, rt, ra, rb)
def rotqby(rt, ra, rb): return rr(0x1DC, rt, ra, rb)
def a(rt, ra, rb): return rr(0x0C0, rt, ra, rb)
def or_(rt, ra, rb): return rr(0x041, rt, ra, rb)
def bi(ra): return rr(0x1A8, 0, ra, 0)
def brnz(rt, at, to): return ri16(0x042, rt, (to - at) >> 2)
def brz(rt, at, to): return ri16(0x040, rt, (to - at) >> 2)
def br(at, to): return ri16(0x064, 0, (to - at) >> 2)
NOP, RET = 0x4020007F, bi(0)

CODE = 0x1000          # code base; handlers are a run of `nop; bi $r0` pairs
words = {}


def put(at, w): words[at] = w


HANDLERS = 0x4000
handler = [HANDLERS + 8 * k for k in range(200)]
for h in handler:
    put(h, NOP); put(h + 4, RET)

# (1) relative switch, 40 entries, table right after the bi.
s1 = CODE
seq = [ila(10, 0), shli(11, 3, 2), clgti(12, 3, 39), lqx(13, 10, 11), a(14, 11, 10), rotqby(15, 13, 14),
       a(2, 15, 10)]
t1 = s1 + 4 * (len(seq) + 2)
seq[0] = ila(10, t1)
for k, w in enumerate(seq):
    put(s1 + 4 * k, w)
put(s1 + 4 * len(seq), brnz(12, s1 + 4 * len(seq), HANDLERS - 8))
put(s1 + 4 * len(seq) + 4, bi(2))
for k in range(40):
    put(t1 + 4 * k, (handler[k] - t1) & 0xFFFFFFFF)
REL40 = {handler[k] for k in range(40)}

# (2) absolute switch, 40 entries, computation hoisted: brz-gated jump to a shared `bi`, bound OR-ed.
s2 = 0x1400
shared_bi = 0x1600
seq = [ila(20, 0), shli(21, 4, 2), clgti(22, 4, 39), or_(23, 22, 9), lqx(24, 20, 21), a(25, 21, 20),
       rotqby(2, 24, 25)]
t2 = shared_bi + 4
seq[0] = ila(20, t2)
for k, w in enumerate(seq):
    put(s2 + 4 * k, w)
put(s2 + 4 * len(seq), brz(23, s2 + 4 * len(seq), shared_bi))
put(s2 + 4 * len(seq) + 4, RET)
put(shared_bi - 4, RET)
put(shared_bi, bi(2))
for k in range(40):
    put(t2 + 4 * k, handler[40 + k])
ABS40 = {handler[40 + k] for k in range(40)}

# (3) a 4-entry relative switch followed by words that would read as code.
s3 = 0x1800
seq = [ila(30, 0), shli(31, 5, 2), clgti(32, 5, 3), lqx(33, 30, 31), a(34, 31, 30), rotqby(35, 33, 34),
       a(2, 35, 30)]
t3 = s3 + 4 * (len(seq) + 2)
seq[0] = ila(30, t3)
for k, w in enumerate(seq):
    put(s3 + 4 * k, w)
put(s3 + 4 * len(seq), brnz(32, s3 + 4 * len(seq), HANDLERS - 8))
put(s3 + 4 * len(seq) + 4, bi(2))
for k in range(4):
    put(t3 + 4 * k, (handler[80 + k] - t3) & 0xFFFFFFFF)
for k in range(4, 60):                       # data after the table (relative offsets into code)
    put(t3 + 4 * k, (handler[100 + k] - t3) & 0xFFFFFFFF)

# (4) a 40-entry relative table with no bounds check at all.
s4 = 0x1C00
seq = [ila(40, 0), shli(41, 6, 2), lqx(43, 40, 41), a(44, 41, 40), rotqby(45, 43, 44), a(2, 45, 40)]
t4 = s4 + 4 * (len(seq) + 1)
seq[0] = ila(40, t4)
for k, w in enumerate(seq):
    put(s4 + 4 * k, w)
put(s4 + 4 * len(seq), bi(2))
for k in range(40):
    put(t4 + 4 * k, (handler[160 + k % 40] - t4) & 0xFFFFFFFF)

put(HANDLERS - 8, NOP); put(HANDLERS - 4, RET)
end = max(words) + 4
code = bytearray(b'\x40\x20\x00\x7F' * ((end - CODE) // 4))
for at, w in words.items():
    struct.pack_into('>I', code, at - CODE, w)
code = bytes(code)
insns = disassemble_spu(code, CODE)
by = {i.addr: i for i in insns}
for at, mn in ((s1 + 8, 'clgti'), (s1 + 12, 'lqx'), (s1 + 20, 'rotqby'), (s1 + 28, 'brnz'), (s1 + 32, 'bi'),
               (s2 + 12, 'or'), (s2 + 28, 'brz'), (s1, 'ila')):
    assert by[at].mnemonic == mn, (hex(at), by[at].mnemonic, mn)
assert by[s1 + 8].operands.replace(' ', '').endswith('39'), by[s1 + 8].operands

targets = F.collect_jump_table_targets(insns, code, CODE, CODE + len(code))
assert REL40 <= targets, sorted(hex(x) for x in REL40 - targets)
assert ABS40 <= targets, sorted(hex(x) for x in ABS40 - targets)
tables = F.collect_switch_tables(insns, CODE, CODE + len(code))
assert tables.get(t1) == (40, True), tables.get(t1)
assert tables.get(t2) == (40, False), tables.get(t2)
assert tables.get(t3) == (4, True), tables.get(t3)
assert t4 not in tables, 'a table without a bounds check got a bound'
rel_reading_t2 = {(t2 + h) & 0x3FFFF for h in ABS40}
past_cap = {(t2 + handler[40 + k]) & 0x3FFFF for k in range(32, 40)}
assert not (past_cap & targets - ABS40), 'table-relative reading of an absolute table seeded past the cap'
unbounded = {handler[160 + k] for k in range(40)}
assert len(unbounded & targets) == 32, len(unbounded & targets)   # the walk's cap, unchanged
after_short = {handler[100 + k] for k in range(32, 60)}
assert not (after_short & targets), 'data after a short table read past the walk cap'
print('bounded switch tables: 40/40 relative, 40/40 absolute (hoisted, OR-ed bound), 4-entry table bound 4, '
      'unbounded table still capped at 32')

# Real images (private inputs; skipped when absent): the detector alone finds the pinned entries.
images = sdk.parent.parent / 'wkc2-analysis' / 'spu-images'
spec = importlib.util.spec_from_file_location('build_spu', Path(__file__).parent / 'build_spu.py')
bs = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bs)
checked = 0
for name in ('zz_raw_job_01262F80', 'zz_raw_job_01272B80', 'zz_raw_job_01294400'):
    path = images / (name + '.elf')
    sha, pins = bs.ENTRY_IMAGES[name]
    if not path.is_file() or hashlib.sha256(path.read_bytes()).hexdigest() != sha:
        continue
    funcs, _ = F.detect_functions(path.read_bytes(), verbose=False)
    starts = {s for s, _ in funcs}
    missing = [hex(p) for p in pins if p not in starts]
    assert not missing, (name, missing)
    checked += 1
print(f'pinned table entries found by the detector alone in {checked} of 3 WKC2 images'
      + ('' if checked else ' (private images not present: skipped)'))
