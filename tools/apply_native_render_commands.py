"""Install project-written parts of SPU image 20's render-command interpreter.

Each entry replaces one compiled function at a pinned boundary; the original
stays as the compiled reference the C++ declines to. Command handlers return
to the interpreter loop; the loop head (0x1308) and return path (0x1968) hand
the C++ loop's chosen next function to SPU_JUMP; a called routine returns
through its link like the compiled code. A routine's pin also covers every
lifted block its C++ replaces, so a change anywhere in it is caught. With
WKC_NATIVE_RENDER_VERIFY set, a routine runs both ways and compares them.
Only the identity of the generated blocks is public; their bytes stay in the
private generated tree. Blocks are hashed with SPU_JUMP spelled as the plain
trampoline, so the result does not depend on whether apply_spu_direct_jumps.py
has already run. A region installed by an earlier version is extended in place.
"""
import argparse
import hashlib
import re
from pathlib import Path

IMAGE = 'zz_raw_job_01294400'
BEGIN = '/* WKC_NATIVE_RENDER_COMMANDS_BEGIN */\n'
END = '/* WKC_NATIVE_RENDER_COMMANDS_END */\n'
# name: (entry address, pinned SHA-256 of the lifted blocks, kind, argument[, covered blocks])
ENTRIES = {
    'command 25': ('00001C70', '479056e95d8b442402a8d3d2826fda912dea0257ed94638cf7553eaf36e11132',
                   'handler', 'wkc_native_render_cmd25'),
    'loop head': ('00001308', '67945f39c0869dd4aac723cd2605ba34bc02d2fea70797c951041a51443dc0da', 'loop', 0),
    'loop return': ('00001968', 'a19b6a82f067470375764254e5cfba9ff5fd4c2d1244b31c04292edf25c31eed', 'loop', 1),
    'transform constants': ('0000A8E0', '2fb181c64f233ccdf36a21f23499196440060c33371db53447dbe468239b2b51', 'routine', 'wkc_native_render_transform_constants',
                            ('0000A950', '0000AB74', '0000AB94', '0000AB98', '0000ABB0', '0000AC20',
                             '0000ACF4', '0000AD2C', '0000AD34', '0000AD3C')),
    'table constants': ('000053C8', 'ef4e64a5ca15325b246997c30440ae97b11a9b95a9840da65532499638f03aab', 'routine', 'wkc_native_render_table_constants',
                        ('000053D8', '00005430', '00005460', '000054C0', '00005550', '00005908',
                         '00005980', '00005A28', '00005A40')),
    'state flush': ('0000AD50', '15aa08a27f713820e49bea28eb713f066ec30459037cd63d2f3bacf26b96bc56', 'routine', 'wkc_native_render_state_flush',
                    ('0000ADCC', '0000ADE0', '0000ADF0', '0000AE00', '0000AE40', '0000AE98', '0000AF48',
                     '0000AF9C', '0000AFB0', '0000B210', '0000B270', '0000B290', '0000B368', '0000B3D8',
                     '0000B410')),
    'draw': ('00009D58', 'cdd0b0f49181898ac247f0be331d3ce14f5a92857173789d16df8b0285274250', 'routine', 'wkc_native_render_draw',
             ('00009E60', '00009E90', '00009EA4', '00009EB8', '00009EF0', '00009FA4', '0000A004', '0000A018',
              '0000A0E0', '0000A168', '0000A2B8', '0000A3B8', '0000A3D8', '0000A4B0', '0000A4D0', '0000A520',
              '0000A570', '0000A630', '0000A670', '0000A7C0', '0000A810', '0000A89C')),
    'vertex formats': ('000072C8', '81f9f6e63589222370e721c682fd1b96056dba1b5817ed0bca491b0d97bd9137', 'routine', 'wkc_native_render_vertex_formats',
                       ('00007334', '00007348', '00007400', '0000C3C8')),
    'command 10': ('00007430', 'a8e11bf2fc0dc719670e4b945d726c9204635ca43722a1dde5e4894cab63787e', 'routine', 'wkc_native_render_cmd10',
                   ('00007440', '000074D8', '000074E0', '00007690', '000076A0', '000076F0', '00007748',
                    '00007798', '000077D4', '00007810', '0000788C', '000078B4', '000046D8', '000046E8',
                    '000009B0')),
    'fragment upload': ('000007B0', '3395a8eb35b637d1a8032bac14ff3c6da74a4b988a7edabfd98845a1060964a0', 'routine', 'wkc_native_render_fragment_upload',
                        ('000007B4', '00000630', '00000634', '00000654', '00000670', '00000674', '00000694',
                         '000006B4', '000006D4', '00000704', '00000734', '000000B0', '000000B8', '000000C8',
                         '000000D8', '000005C0', '000005D4', '000005F4', '000005F8', '00000618', '00000438',
                         '000004D0', '000004E8', '00000540', '00000550', '00000580', '00000030', '00000034',
                         '00000038', '0000003C', '00000040', '00000044', '00000048', '0000004C', '00000054',
                         '00000058', '0000005C', '00000064', '00000068', '0000006C', '00000078', '00000080',
                         '00000088', '00000094', '00000098', '000000A8')),
    'draw methods': ('00007C80', '7371826a7da79a9c1f1de8811b802a9eed93a9cf413e4eb7f7e550c0492c02ba', 'routine', 'wkc_native_render_draw_methods', ()),
    'draw option': ('00002228', 'd8be5224249256e3a57a80ed09eed25033ce1f56a1a17c95cdd09cd81f283e18', 'routine', 'wkc_native_render_draw_option', ()),
    'output space': ('00000FF0', 'cc15e970ddbf1f0558fc9f5fc7be780d2284307de65a5e6c523efa77c689a010', 'routine', 'wkc_native_render_output_space', ('00000FC0',)),
    'index data': ('00000E50', '59ff6ee36fadb3a1364dae8d6e7b0851931c16cfe7585a4b7520d26205e5b0b4', 'routine', 'wkc_native_render_index_data',
                   ('00000F20', '00000F70', '00000FB0', '000000B0', '000000B8', '000000C8', '000000D8')),
    'output flush': ('00000C40', 'cfd0de8ef2ef75dbb63730fc1e2e4a48a10b4462033abb0d84fa3ccbabdbd796', 'routine', 'wkc_native_render_flush',
                     ('00000C78', '00000CA0', '00000DF0', '00000E28', '000009C0', '000009C8', '000009F0',
                      '00000A04', '00000A24', '00000A44', '00000A4C', '00000A64', '00000A78', '00000A80',
                      '00000A90', '00000ABC', '00000AD0', '00000AE0', '00000B00', '00000B40', '00000B80',
                      '000007C0', '000007D4', '000007F4', '00000800', '00000810', '00000814', '00000834',
                      '00000854', '00000874', '00000894', '0000CCE0', '0000CD38', '0000CD50', '0000CD70',
                      '0000CD88', '0000CDB4', '0000CC20', '0000CC78', '0000CCA4', '0000CCC0', '000005C0',
                      '000005D4', '000005F4', '000005F8', '00000618', '00000438', '000004D0', '000004E8',
                      '00000540', '00000550', '00000580', '00000030', '00000034', '00000038', '0000003C',
                      '00000040', '00000044', '00000048', '0000004C', '00000054', '00000058', '0000005C',
                      '00000064', '00000068', '0000006C', '00000078', '00000080', '00000088', '00000094',
                      '00000098', '000000A8', '000000B0', '000000B8', '000000C8', '000000D8')),
    'set 1FF0': ('00001FF0', '1cac3d8dffb6edfec7b6b9bc3cdc405723f7fb62f966d1b58e7b5d6e963202e6', 'routine', 'wkc_native_render_set_1ff0', ('00001FFC', '00002000')),
    'set 2078': ('00002078', '6f99a1d022c97bf2a3a986902955737895fb7e0f7adac364a5b7ee4ccbe65b44', 'routine', 'wkc_native_render_set_2078', ()),
    'set 2108': ('00002108', '96f7592a78a1df4f1550c3c6e695493482ae4ff26bc30a420e3b6f29b404258d', 'routine', 'wkc_native_render_set_2108', ()),
    'set 2198': ('00002198', '5873524f5188f6172f8828426238c8782388b2aed10c31d2e9b61765e61c4ee9', 'routine', 'wkc_native_render_set_2198', ()),
    'set 22B0': ('000022B0', '86844e77352a2fa7da1b02f8680f138647993925ba3f29f3ca4b09ef872131ac', 'routine', 'wkc_native_render_set_22b0', ()),
    'set 2340': ('00002340', 'f048f15c883b836a0f48e510ddedbf433f2c0da7ace8909dfef20bed8defbe13', 'routine', 'wkc_native_render_set_2340', ()),
    'set 23D8': ('000023D8', 'a2b3745c24448103fbf4672d7ef9665e044451bfed843c48c8efea9668fb43a4', 'routine', 'wkc_native_render_set_23d8', ()),
    'set 24C0': ('000024C0', 'ebf14e100f44591b3b1bda83211d013cd4517c0bc76afddd7de4ded0af7d2dfb', 'routine', 'wkc_native_render_set_24c0', ()),
    'set 2560': ('00002560', 'd7cb6988b5924cede3ea33f77c8c87494cc93233f19dbff61aeb92e3bff8b36a', 'routine', 'wkc_native_render_set_2560', ()),
    'set 25F0': ('000025F0', 'dd76dc33c71d31a0e65b09d79d3de2a48e12c7bb8c19190978daa49cf0631066', 'routine', 'wkc_native_render_set_25f0', ()),
    'set 26E8': ('000026E8', '83e75899715cad26781167482fbf8e59062b8e9b37d968cb8bffa34442ce1f09', 'routine', 'wkc_native_render_set_26e8', ()),
    'set 2A00': ('00002A00', '970c05741010dd5545d35e9655ef53afbe1d1a54fb185341565e57f7cffb67b5', 'routine', 'wkc_native_render_set_2a00', ()),
    'set 2E30': ('00002E30', '83e9f7baafdfcf3fe3567f14d97033ae32c93618e83d9fb3d7bf9428e297d5ba', 'routine', 'wkc_native_render_set_2e30',
                 ('00002E90', '00002F6C', '00002DF0', '00002DF8')),
    'set 2FE0': ('00002FE0', 'ac65d425ff26fae30e3dfaa9f4aab62db03a496c5edd1b575c7fe3c3f5763179', 'routine', 'wkc_native_render_set_2fe0',
                 ('000030E0', '00002FA0', '00002FA8', '00002FC0')),
    'set 35D8': ('000035D8', '17ec3e8fed37781932937d3638b3b1c14f7ab4ba403645e675429357c3b56fd8', 'routine', 'wkc_native_render_set_35d8', ('00003680', '0000369C', '000036A0')),
    'set 36B0': ('000036B0', 'c504bb6de67ece1b5baf7910282086172a1b9f871fff8acacd795dc4c39f6c5f', 'routine', 'wkc_native_render_set_36b0', ('000036B4',)),
    'command 4': ('00003788', '56fe52f7451e4d7f1664c360283dba028fc124e84c819fabea48b66306caefa6', 'routine', 'wkc_native_render_cmd4',
                  ('00003818', '000039F8', '000039FC', '00003A00', '000009B0')),
    'set 2780': ('00002780', 'cb2fdb29608cdcbc8a2767c2d95d978d480939ba8b9cfa929c0717ed1d6aa958', 'routine', 'wkc_native_render_set_2780', ()),
    'command 14': ('000032A0', '5f1e187f5de7628685cfd8f7e2ab2b8e3445bfc447bd9da71268a37307832b88', 'routine', 'wkc_native_render_cmd14',
                   ('000032B8', '000033C0', '000033C8', '000033CC', '000033D0', '00003510', '000009B0')),
    'set 2AC0': ('00002AC0', 'd3d90df3d525cedc2fba62919cc0b4b10c90794d1a7d9c9f96182e20f643f02f', 'routine', 'wkc_native_render_set_2ac0', ()),
    'set 2B68': ('00002B68', '655f96fd7b5e5a737c3b17a1869ed4b3b50e934fbdd6165b02e6c7be84d451b6', 'routine', 'wkc_native_render_set_2b68', ('00002BC0',)),
    'set 2C60': ('00002C60', 'ec5c17bc66ade9f11225e954e7decf24076140f86188e5258809b7df212c36fb', 'routine', 'wkc_native_render_set_2c60', ()),
    'command 15': ('00003110', 'a71c0ff6ee18a401796434ee66e1cb04e7b18d88b43a3cc278c25112d37d19f6', 'routine', 'wkc_native_render_cmd15', ('000009B0',)),
    'command 13': ('00004378', '3e37d519aaa152bd70142cd474da24d800c0a3e481f10d23af86050011ae2013', 'routine', 'wkc_native_render_cmd13',
                   ('00004570', '000046B4', '00002D50', '000009B0')),
    'set 6F28': ('00006F28', '6d3e0b7be7336b39040699e32cacc032b5597d15702d3b43996998e3821035f9', 'routine', 'wkc_native_render_set_6f28', ()),
    'command 5': ('000071B8', '29c33c0cc29267097ba8e15b71d6d36b6c1c6a210bfbfaca1402c5cbf9e2915e', 'routine', 'wkc_native_render_cmd5', ('00007250', '00007298', '000009B0')),
    'command 18': ('00009090', '4632c78911f190c4e3fe4211b14a35020dc9d10ee9b4ea1f446e8adeaa21c00b', 'routine', 'wkc_native_render_cmd18',
                   ('000090C8', '00009180', '00009188', '00009290', '000092A0', '000092B0')),
    'command 16': ('000092B8', '32fcb60723bead604024fbf61a9a7792679b31d2526343339c8d59437b8ced34', 'routine', 'wkc_native_render_cmd16', ()),
    'command 1': ('00003D98', '67f8837135345e364df72aceabf6d228d7d92a897ced78691dfc31d2c2416f5d', 'routine', 'wkc_native_render_cmd1',
                  ('00003DA8', '00003E60', '00003E68', '00003E70', '00003E78', '00003E80', '00003E88',
                   '00003FDC', '00004000', '00004008', '00004028', '00004048', '00004068', '00004080',
                   '000040A0', '000046D0', '000009B0')),
    'command 19': ('00006208', 'b444e540918b9320e1af17f48809e3bb0dea39e187fb391851e033cfc9a2cdb2', 'routine', 'wkc_native_render_cmd19',
                   ('00006290', '00006648', '000066C0', '00006768', '000009B0')),
    'command 2': ('00001E78', '2bd986eddafd72625e3632118aa01a656f5a116f1ba9d6595b913ebf93f31545', 'routine', 'wkc_native_render_cmd2', ('00001EA0',)),
}
JUMP = re.compile(r'SPU_JUMP\(ctx, (0x[0-9A-F]+), ([A-Za-z_][A-Za-z0-9_]*)\);')


def canonical(block):
    return JUMP.sub(r'{ ctx->pc = \1; g_spu_trampoline_fn = \2; return; }', block)


def entry(address):
    return IMAGE + '_spu_func_' + address


def reference(address):
    return 'wkc_render_command_reference_' + address


def wrapper(address, kind, argument):
    if kind == 'routine':
        return (f'extern int {argument}(spu_context* ctx);\n'
                f'void {entry(address)}(spu_context* ctx) {{\n'
                '    if (wkc_native_render_verify_enabled()) {\n'
                f'        wkc_native_render_verify(ctx, {reference(address)}, {argument}, 0x{address}u);\n'
                '        SPU_RET(ctx);\n'
                '    }\n'
                f'    if (!{argument}(ctx)) {{ {reference(address)}(ctx); return; }}\n'
                '    SPU_RET(ctx);\n'
                '}\n')
    if kind == 'handler':
        return (f'extern int {argument}(spu_context* ctx);\n'
                f'void {entry(address)}(spu_context* ctx) {{\n'
                f'    if (!{argument}(ctx)) {{ {reference(address)}(ctx); return; }}\n'
                f'    SPU_JUMP(ctx, 0x1968, {entry("00001968")});\n'
                '}\n')
    return (f'void {entry(address)}(spu_context* ctx) {{\n'
            f'    wkc_spu_fn next = wkc_native_render_loop(ctx, {argument});\n'
            f'    if (!next) {{ {reference(address)}(ctx); return; }}\n'
            '    SPU_JUMP(ctx, ctx->pc, next);\n'
            '}\n')


def pin(block, covered):
    return hashlib.sha256((canonical(block) + ''.join(map(canonical, covered))).encode('utf-8')).hexdigest()


def covered_blocks(text, covers):
    return [text[slice(*function_block(text, 'void ' + entry(address)))] for address in covers]


def install(blocks, text, report=False):
    out = [BEGIN, 'typedef void (*wkc_spu_fn)(spu_context*);\n',
           'extern wkc_spu_fn wkc_native_render_loop(spu_context* ctx, int from_return);\n',
           'extern int wkc_native_render_verify_enabled(void);\n',
           'extern int wkc_native_render_verify(spu_context* ctx, void (*reference)(spu_context*),\n'
           '                                    int (*native)(spu_context*), unsigned entry);\n']
    for name, (address, expected, kind, argument, *covers) in ENTRIES.items():
        block = blocks[name]
        actual = pin(block, covered_blocks(text, covers[0] if covers else ()))
        if report: print(f'{name}: {actual}')
        elif actual != expected:
            raise ValueError(f'{name} differs from the validated baseline lift')
        out.append(block.replace('void ' + entry(address), 'static void ' + reference(address), 1) + '\n')
        out.append(wrapper(address, kind, argument))
    out.append(END)
    return ''.join(out)


def function_block(text, name, start=0):
    begin = text.index(name + '(spu_context* ctx) {', start)
    begin = text.rindex('\n', 0, begin) + 1
    match = re.search(r'^}\n', text[begin:], re.M)
    return begin, begin + match.end()


def apply(text, report=False):
    blocks, insert_at = {}, None
    if BEGIN in text:
        if text.count(BEGIN) != 1 or text.count(END) != 1:
            raise ValueError('Duplicate render-command hooks')
        start = text.index(BEGIN); stop = text.index(END, start) + len(END)
        region = text[start:stop]
        for name, (address, *_) in ENTRIES.items():
            ref = 'static void ' + reference(address)
            if ref + '(spu_context* ctx) {' in region:
                b, e = function_block(region, ref)
                blocks[name] = region[b:e].replace(ref, 'void ' + entry(address), 1)
        text, insert_at = text[:start] + text[stop:], start
    spans = []
    for name, (address, *_) in ENTRIES.items():
        if name not in blocks:
            b, e = function_block(text, 'void ' + entry(address))
            blocks[name] = text[b:e]; spans.append((b, e))
    for b, e in sorted(spans, reverse=True):
        text = text[:b] + text[e:]
        if insert_at is not None and b < insert_at: insert_at -= e - b
    if insert_at is None: insert_at = min(b for b, _ in spans)
    return text[:insert_at] + install(blocks, text, report) + text[insert_at:]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('generated_spu', type=Path)
    parser.add_argument('--print-pins', action='store_true', help='print each entry\'s hash; change nothing')
    args = parser.parse_args()
    path = args.generated_spu / IMAGE / 'spu_recomp.c'
    before = path.read_text(encoding='utf-8')
    if args.print_pins:
        apply(before, report=True); return
    after = apply(before)
    if before != after:
        path.write_text(after, encoding='utf-8', newline='\n')
    print('Native render commands: validated pinned blocks', ', '.join(ENTRIES))


if __name__ == '__main__':
    main()
