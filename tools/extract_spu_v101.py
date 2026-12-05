"""Extract the 24 SPU programs from the BLUS30784 v01.01 (update) executable under their v01.00 names.

Update 1.01 carries the same 24 SPU programs as the disc release, byte for byte; only their addresses
moved. WK2D's SPU lift, native job replacements and the runtime registry identify them by their v01.00
names, so this writes exactly the files tools/extract_spu_images.py + tools/extract_raw_jobs.py write
for v01.00, and checks every one against its v01.00 SHA-256.
"""
import argparse
import hashlib
import subprocess
import sys
from pathlib import Path

V101_SHA256 = 'a88f20b429fa72996999b508b994ada1d9b85c6dccad43fdda9a0052953f9213'
# embedded SPU ELFs: found by the SDK scanner, renamed by content (IMAGE_SHA256 below)
EMBEDDED_COUNT = 5
# raw SPURS jobs (no ELF header): v01.01 address, size, v01.00 address (= the file name)
RAW = [
    (0x012BA480, 64656, 0x0121D800),
    (0x012CA180, 13968, 0x0122D500),
    (0x012CD880, 17552, 0x01230C00),
    (0x012D1D80, 73616, 0x01235100),
    (0x012E3D80, 34704, 0x01247100),
    (0x012EC580, 19616, 0x0124F900),
    (0x012F1280, 24720, 0x01254600),
    (0x012F7380, 25232, 0x0125A700),
    (0x012FD680, 9488, 0x01260A00),
    (0x012FFC00, 43600, 0x01262F80),
    (0x0130A680, 20752, 0x0126DA00),
    (0x0130F800, 53024, 0x01272B80),
    (0x0131C780, 16912, 0x0127FB00),
    (0x01320A00, 67200, 0x01283D80),
    (0x01331080, 54544, 0x01294400),
    (0x0133E600, 1968, 0x012A1980),
    (0x0133EE00, 18784, 0x012A2180),
    (0x01343780, 11856, 0x012A6B00),
    (0x0122C680, 21408, 0x0118FA00),
]
IMAGE_SHA256 = {
    'spu_0000_at_01184E00.elf': '83b0bc054de1b6ecba6f7dfa763ea2f2bcf2535183c567607bedbeeeb037ed9a',
    'spu_0001_at_0118DB00.elf': '8ed1a8037eadc3e5628ac47ae0cc383fa860bc9e5f037aee152a5ba5b9b6b62a',
    'spu_0002_at_011B2C10.elf': '1a81d3934492ee34decb7ade894c5dd9261b5dd7ffa1e4496467dee33fd3ac95',
    'spu_0003_at_011D3600.elf': '2ba62ad6d1ad6f122929b65c6f13cebea2e2dc73742db6bb793b0ca23dd239bc',
    'spu_0004_at_011ED2E0.elf': 'e144641f58cd16854f504fc7362adaaf51aa9236cf2a73990cabd505e842f55e',
    'zz_raw_job_0121D800.elf': 'bb7f4622928993ae98b0f24ecb365173dc61a667936a1f4fede00b67c1da62d0',
    'zz_raw_job_0122D500.elf': '8e22b497d7c99ad56f1c36aa03b8bf5498f004ecde144154c0c39c5089f8aabf',
    'zz_raw_job_01230C00.elf': '6095fd0b148edddbd6af473e988e35e05dc457934826a3d0eb2021f7e9f2affa',
    'zz_raw_job_01235100.elf': 'd6ee2bee3744d5d925313e0d0c3012f74427e5d72bde93fd1b966a4be990251c',
    'zz_raw_job_01247100.elf': '9e8d5bbd15b6cc8191dc85790d94f99a5eedc36619599ba3c0f2b8a185cc13b3',
    'zz_raw_job_0124F900.elf': 'dccd359688d94c13abf924a580d827d2ce8577cbaed11c634a2889d145970e97',
    'zz_raw_job_01254600.elf': '687b19feb895ff3f12698887dcddbddf2f850cf871f2e18b23b482055b892b03',
    'zz_raw_job_0125A700.elf': 'dda5f84f406f48c103c7295833948ae5ceef46caddecc099711a91f4351b2b04',
    'zz_raw_job_01260A00.elf': 'f8b541031501c13bcf329f8d8c073d9c9258959ed7c0a3b2eced4114cfdc6752',
    'zz_raw_job_01262F80.elf': '1d12bc5045a5b225e881f27fcf81681ec4c64d2f518caa969ab591371634b649',
    'zz_raw_job_0126DA00.elf': '06cd74eb732fe6f2488073b55689a29bd91a49faa366a7f436174e2e4a52cbdc',
    'zz_raw_job_01272B80.elf': 'e35c4f01ee691cb585987595edb49b44e85ab7822ebf0244b09dec4f852cdbdc',
    'zz_raw_job_0127FB00.elf': '8befddccd9abf9f4ed7c017941d9e0e6e0e9cd7605c6d4f5d6fda9c73bf0e523',
    'zz_raw_job_01283D80.elf': '2a7f2d82a4e290fb13c84a542d1c50b886e06a4ae2b34ceaf01f1aac31d3925e',
    'zz_raw_job_01294400.elf': '634909202f7e92cfd39c1e80150987dc627593d698c648c4e0d34e639bba96b8',
    'zz_raw_job_012A1980.elf': '1289dc1436a485dfb8005e07bc81fda6fa3d0a89cd0383723e458a2e70972ecb',
    'zz_raw_job_012A2180.elf': '7cbe5701c8fa619cc2ffc499897ee34c588c8055a2a61565a0abd384e4b1a940',
    'zz_raw_job_012A6B00.elf': '0555c9f490fa14359f6f1b9ec6f7345e0e75e39a87f05f62de33149a838097de',
    'zzz_queue_job_0118FA00.elf': '94c0466b9a2750e431de67143e3aabdbb65e39c8ebd38be7bbff97348279387c',
}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--sdk', type=Path, required=True)
    p.add_argument('--elf', type=Path, required=True)
    p.add_argument('--images', type=Path, required=True)
    p.add_argument('--python', default=sys.executable)
    a = p.parse_args()
    data = a.elf.read_bytes()
    if hashlib.sha256(data).hexdigest() != V101_SHA256:
        sys.exit('Expected the BLUS30784 v01.01 executable (decrypted EBOOT.elf of update 1.01)')
    sys.path.insert(0, str(a.sdk.resolve() / 'tools'))
    from elf_parser import ELFFile
    from wrap_spu_elf import wrap
    a.images.mkdir(parents=True, exist_ok=True)
    # 1. embedded ELFs: the SDK scanner names them by their v01.01 address; rename to v01.00
    scratch = a.images / '_v101_scan'
    r = subprocess.run([a.python, str(a.sdk / 'tools' / 'extract_spu_images.py'), str(a.elf), '--output', str(scratch)])
    if r.returncode:
        sys.exit('extract_spu_images.py failed')
    found = sorted(scratch.glob('spu_*_at_*.elf'))
    if len(found) != EMBEDDED_COUNT:
        sys.exit(f'expected {EMBEDDED_COUNT} embedded SPU images, found {len(found)}')
    by_hash = {h: n for n, h in IMAGE_SHA256.items() if n.startswith('spu_')}
    for f in found:
        name = by_hash.get(hashlib.sha256(f.read_bytes()).hexdigest())
        if not name:
            sys.exit(f'unexpected SPU image {f.name} (not one of the v01.00 programs)')
        (a.images / name).write_bytes(f.read_bytes())
        f.unlink()
    scratch.rmdir()
    # 2. raw jobs
    elf = ELFFile(str(a.elf)); elf.load()
    for va101, size, va100 in RAW:
        for s in elf.program_headers:
            if s.p_type == 1 and s.p_vaddr <= va101 and va101 + size <= s.p_vaddr + s.p_filesz:
                off = s.p_offset + va101 - s.p_vaddr
                raw = data[off:off + size]
                break
        else:
            sys.exit(f'job {va101:08X} lies outside file-backed segments')
        prefix = 'zzz_queue_job' if va100 == 0x0118FA00 else 'zz_raw_job'
        (a.images / f'{prefix}_{va100:08X}.elf').write_bytes(wrap(raw, base=0, entry=0))
    # 3. every image must equal its v01.00 counterpart
    bad = [n for n, h in IMAGE_SHA256.items()
           if not (a.images / n).exists() or hashlib.sha256((a.images / n).read_bytes()).hexdigest() != h]
    if bad:
        sys.exit('SPU images differ from v01.00: ' + ', '.join(bad))
    print(f'{len(IMAGE_SHA256)} SPU images extracted from v01.01, all identical to v01.00')


if __name__ == '__main__':
    main()
