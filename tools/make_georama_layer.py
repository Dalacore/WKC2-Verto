"""make_georama_layer.py -- WKC local (dlc extras): the GeoRama-ONLY "1.02" layer for DLC & Extras.

Report (2026-12-01): load 1.02 with the GeoRama parts only -- split quest qs0006 off. The published
community patch (http://play.wkcgeo.net:10095/downloads/p0102h.psarc.sdat, sha256 6bd2f24f...) carries
12 files: the Papitaur Workshop recipes (gd_dioramaparts_0_01.hpk: 70 -> 144 rows, the 74 paid parts),
quest qs0006 (8 files) and three text/worldmap packs that only exist for qs0006. This keeps exactly the
one workshop member, byte-identical, in a new plain PSARC (v1.4, zlib, 64 KB blocks, flags 3 -- the
same shape as Sony's p0101h and the published 1.02). The part names come from Sony's own 1.01 text.

    python make_georama_layer.py <published p0102h.psarc.sdat> <out p0102h.psarc.sdat>

The PSARC read/build logic follows the GeoNet server project's psarc tool.
Reads the input, never writes it; verifies the output by reading it back."""
import hashlib, struct, sys, zlib

PUBLISHED_SHA256 = '6bd2f24f402f7b4094fbb815c5a29c2e09f2b3612bf15e7e71874807b5dfa11a'
MEMBER = '/data/rc/pack/game/menu/gd_dioramaparts_0_01.hpk'
BLOCK = 0x10000


def _blockwidth(block_size):
    w = 1
    while (1 << (8 * w)) < block_size:
        w += 1
    return w


def read_psarc(path):
    fh = open(path, 'rb')
    head = fh.read(32)
    magic, major, minor, comp, toc_len, entry_size, n_files, block_size, flags = struct.unpack('>4sHH4sIIIII', head)
    assert magic == b'PSAR' and comp == b'zlib' and entry_size == 30, 'not a plain zlib PSARC'
    raw = fh.read(toc_len - 32)
    ents = []
    for i in range(n_files):
        o = i * 30
        ents.append([raw[o:o + 16], int.from_bytes(raw[o + 16:o + 20], 'big'),
                     int.from_bytes(raw[o + 20:o + 25], 'big'), int.from_bytes(raw[o + 25:o + 30], 'big')])
    w = _blockwidth(block_size)
    tbl = raw[n_files * 30:]
    blocks = [int.from_bytes(tbl[i:i + w], 'big') for i in range(0, len(tbl) - w + 1, w)]

    def read(e):
        _, b, size, off = e
        fh.seek(off)
        out = bytearray()
        while len(out) < size:
            n = blocks[b]
            if n == 0:
                out += fh.read(block_size)
            else:
                chunk = fh.read(n)
                try:
                    out += zlib.decompress(chunk) if chunk[:1] == b'\x78' else chunk
                except zlib.error:
                    out += chunk
            b += 1
        return bytes(out[:size])

    names = read(ents[0]).decode('utf-8', 'replace').split('\n')
    members = [(nm.strip(), read(e), e[0]) for e, nm in zip(ents[1:], names)]
    fh.close()
    return members, block_size, flags, (major, minor)


def build_psarc(members, block_size=BLOCK, flags=3, version=(1, 4)):
    manifest = '\n'.join(n for n, _ in members).encode('utf-8')
    items = [('', manifest)] + list(members)
    w = _blockwidth(block_size)
    blocks, payloads, starts = [], [], []
    for name, data in items:
        starts.append(len(blocks))
        buf = bytearray()
        for i in range(0, max(len(data), 1), block_size):
            chunk = data[i:i + block_size]
            if not chunk and i:
                break
            c = zlib.compress(chunk, 9)
            if len(c) >= len(chunk) and len(chunk) == block_size:
                blocks.append(0); buf += chunk
            else:
                blocks.append(len(c)); buf += c
        payloads.append(bytes(buf))
    n = len(items)
    toc_len = 32 + n * 30 + len(blocks) * w
    out = bytearray(struct.pack('>4sHH4sIIIII', b'PSAR', version[0], version[1], b'zlib', toc_len, 30, n, block_size, flags))
    off = toc_len
    for i, (name, data) in enumerate(items):
        out += b'\0' * 16 if i == 0 else hashlib.md5(name.upper().encode('utf-8')).digest()
        out += struct.pack('>I', starts[i]) + len(data).to_bytes(5, 'big') + off.to_bytes(5, 'big')
        off += len(payloads[i])
    for b in blocks:
        out += b.to_bytes(w, 'big')
    assert len(out) == toc_len
    for p in payloads:
        out += p
    return bytes(out)


def main():
    src, dst = sys.argv[1], sys.argv[2]
    data = open(src, 'rb').read()
    sha = hashlib.sha256(data).hexdigest()
    print('published 1.02:', src, len(data), 'bytes, sha256', sha)
    assert sha == PUBLISHED_SHA256, 'not the published 1.02 (sha256 differs)'
    members, bs, flags, ver = read_psarc(src)
    print('published members (%d):' % len(members))
    for n, d, _ in members:
        print('   %8d  %s%s' % (len(d), n, '   <- kept' if n == MEMBER else ''))
    keep = [(n, d) for n, d, md5 in members if n == MEMBER]
    assert len(keep) == 1, 'workshop member not found'
    md5 = [m for n, _, m in members if n == MEMBER][0]
    assert md5 == hashlib.md5(MEMBER.upper().encode()).digest(), 'TOC name hash rule differs'
    out = build_psarc(keep, bs, flags, ver)
    back, _, _, _ = read_psarc_bytes(out)
    assert [n for n, _, _ in back] == [MEMBER] and back[0][1] == keep[0][1], 'read-back mismatch'
    open(dst, 'wb').write(out)
    print('GeoRama-only layer:', dst, len(out), 'bytes, sha256', hashlib.sha256(out).hexdigest())
    print('member sha256', hashlib.sha256(keep[0][1]).hexdigest(), '(byte-identical to the published member)')


def read_psarc_bytes(b):
    import tempfile, os
    fd, p = tempfile.mkstemp(suffix='.psarc'); os.write(fd, b); os.close(fd)
    try:
        return read_psarc(p)
    finally:
        os.remove(p)


if __name__ == '__main__':
    main()
