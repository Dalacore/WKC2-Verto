"""WKC local (r34): extract the production WKC_VPC_DELTA / WKC_VPC_SPARSE helpers and the constant helpers they sit
on (rsx_vulkan_backend.c) for tests/vk_vpc_test.c."""
import argparse
from pathlib import Path
import re

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--source', type=Path, required=True)
parser.add_argument('--output', type=Path, required=True)
args = parser.parse_args()
source = args.source.read_text(encoding='utf-8')


def function(name):
    match = re.search(r'static (?:void|int|VkDeviceSize) ' + name + r'\([^;]*?\)\s*\{', source)
    if not match:
        raise RuntimeError('Production function missing: ' + name)
    position = match.end()
    depth = 1
    while depth:
        char = source[position]
        depth += (char == '{') - (char == '}')
        position += 1
    return source[match.start():position]


# The sparse block must be prepared after reserve (which may switch arenas) and before the take finds it.
draw = source[source.index('/* Everything that can flush the batch'):]
r = draw.index('if (vk_eb_reserve(')
p = draw.index('vk_vpc_sparse_prepare(P, vsb)')
t = draw.index('const VkDeviceSize vsoff = vk_eng_constant_take(')
assert r < p < t, 'sparse prepare must sit between reserve and the stage-0 take'
names = ('vk_constant_reuse_enabled', 'vk_eb_align', 'vk_eb_fits', 'vk_eb_take', 'vk_eng_batch_reset',
         'vk_eng_bind_vs_constants', 'vk_eng_constant_take')
start = source.index('/* WKC local (r34): WKC_VPC_DELTA -- vk_eng_bind_vs_constants for a block')
end = source.index('static void vk_eng_bind_textures(', start)
args.output.parent.mkdir(parents=True, exist_ok=True)
args.output.write_text('\n\n'.join(function(name) for name in names) + '\n\n' + source[start:end] + '\n',
                       encoding='utf-8')
