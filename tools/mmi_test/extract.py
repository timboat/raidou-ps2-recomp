"""Copies ps2_paddsw / ps2_psubsw / ps2_qfsrv out of the runtime's ps2_runtime_macros.h (which needs the whole
runtime to compile) into ps2_runtime_macros_mmi_subset.h, namespace subset, so mmi_test checks the real code."""
import os, re, sys
here = os.path.dirname(os.path.abspath(__file__))
hdr = os.path.join(here, '..', '..', 'deps', 'PS2Recomp', 'ps2xRuntime', 'include', 'ps2_runtime_macros.h')
src = open(hdr, encoding='utf-8').read()
out = ['#pragma once', '#include <immintrin.h>', '#include <cstdint>', '#include <cstring>', 'namespace subset', '{']
for name in ('ps2_paddsw', 'ps2_psubsw', 'ps2_qfsrv'):
    m = re.search(r'inline __m128i ' + name + r'\(.*?\n\}', src, re.S)
    if not m:
        sys.exit('missing ' + name)
    out.append(m.group(0).replace('inline __m128i ' + name, 'inline __m128i ' + name[4:]))
out.append('}')
open(os.path.join(here, 'ps2_runtime_macros_mmi_subset.h'), 'w', encoding='utf-8').write('\n'.join(out) + '\n')
print('ok')
