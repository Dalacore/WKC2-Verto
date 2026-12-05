"""WKC local (hotbar P2): extract the SDK's overlay composite shader (s_ovc_hlsl in rsx_vulkan_backend.c) for the
GPU fixture test tests/overlay_composite_gpu_test.cpp (prepare_present_fixture.py / prepare_depth_shader_fixture.py
pattern: the test runs the production text, not a copy)."""
import argparse
import re
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--source', type=Path, required=True)
parser.add_argument('--output', type=Path, required=True)
args = parser.parse_args()
source = args.source.read_text(encoding='utf-8')
match = re.search(r'static const char s_ovc_hlsl\[\] =\s*\n(.*?);\s*\nstatic vk_cpass s_ovc;', source, re.S)
if not match:
    parser.error('The production overlay composite shader (s_ovc_hlsl) was not found.')
args.output.parent.mkdir(parents=True, exist_ok=True)
args.output.write_text('static const char s_ovc_hlsl[] =\n' + match[1] + ';\n', encoding='utf-8')
