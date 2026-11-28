"""DEBUG ONLY: patch calls to the heap / load-job loggers into the generated code in recompiled/.

The loggers live in overrides/zz_raidou_overrides.cpp (raidouHeapAllocEntry / raidouHeapAllocExit /
raidouHeapFreeEntry, raidouJobLog) and do nothing unless PS2X_HEAP_CHECK=1 / PS2X_JOB_LOG=1. They have to be
called from inside the generated functions: `j func` tail calls are emitted as direct C++ calls, so a
function-table hook (replaceFunction) misses part of the calls.

    python tools/instrument_heap.py           (then rebuild)
    python tools/instrument_heap.py --remove  (takes the calls out again; so does regenerating with ps2_recomp)

recompiled/ holds code generated from the game: never commit it.
"""
import os
import re
import sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'recompiled')
DECLS = {
    b'raidouHeap': b'void raidouHeapAllocEntry(R5900Context *ctx, PS2Runtime *runtime);\n'
                   b'void raidouHeapAllocExit(R5900Context *ctx, PS2Runtime *runtime);\n'
                   b'void raidouHeapFreeEntry(R5900Context *ctx, PS2Runtime *runtime);\n',
    b'raidouJobLog': b'void raidouJobLog(const char *where, R5900Context *ctx, PS2Runtime *runtime);\n',
}


def patch(name, marker, edits):
    path = os.path.join(ROOT, name)
    s = open(path, 'rb').read()
    if '--remove' in sys.argv:
        lines = s.splitlines(keepends=True)
        kept = [line for line in lines if b'raidouHeap' not in line and b'raidouJobLog' not in line]
        if len(kept) != len(lines):
            open(path, 'wb').write(b''.join(kept))
            print('removed from', name)
        return
    if marker in s:
        print('already patched', name)
        return
    nl = b'\r\n' if b'\r\n' in s else b'\n'
    for regex, insert, after in edits:
        m = re.search(regex, s)
        if not m:
            sys.exit('pattern not found in %s: %r' % (name, regex))
        pos = m.end() if after else m.start()
        s = s[:pos] + (nl if after else b'') + insert + (b'' if after else nl) + s[pos:]
    i = s.find(b'// Function: ')
    s = s[:i] + DECLS[marker].replace(b'\n', nl) + s[i:]
    open(path, 'wb').write(s)
    print('patched', name)


# heap: alloc entry + return, free entry
patch('sub_00356948_0x356948.cpp', b'raidouHeap', [
    (rb'label_356948:', b'    raidouHeapAllocEntry(ctx, runtime);', True),
    (rb'        #if defined\(PS2X_STRICT_RETURN_DIAGNOSTICS\)', b'        raidouHeapAllocExit(ctx, runtime);', False),
])
patch('sub_00356A28_0x356a28.cpp', b'raidouHeap', [
    (rb'default: break;\r?\n    \}', b'    raidouHeapFreeEntry(ctx, runtime);', True),
])
# load jobs: the two load callbacks, the main thread's job release, the request release
patch('sub_001D3E38_0x1d3e38.cpp', b'raidouJobLog', [(rb'default: break;\r?\n    \}', b'    raidouJobLog("callback", ctx, runtime);', True)])
patch('sub_001D4080_0x1d4080.cpp', b'raidouJobLog', [(rb'default: break;\r?\n    \}', b'    raidouJobLog("callback0", ctx, runtime);', True)])
patch('sub_001D3768_0x1d3768.cpp', b'raidouJobLog', [(rb'default: break;\r?\n    \}', b'    raidouJobLog("release1D3768", ctx, runtime);', True)])
patch('sub_001D3250_0x1d3250.cpp', b'raidouJobLog', [(rb'label_1d36f0:', b'    if (ctx->pc == 0x1d36f0u) raidouJobLog("release1D36F0", ctx, runtime);', True)])
patch('sub_0036DE48_0x36de48.cpp', b'raidouJobLog', [(rb'default: break;\r?\n    \}', b'    raidouJobLog("rel36DE48", ctx, runtime);', True)])
