"""Hard-link the recompiler output (recompiled/) into PS2Recomp's runner: .cpp -> ps2xRuntime/src/runner,
.h -> ps2xRuntime/include. Removes stale generated .cpp files from the runner first (keeps zz_* overrides).
Re-run cmake's configure step afterwards when the set of files changed (the runner globs its sources)."""
import os
import shutil
import sys

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
gen = os.path.join(root, 'recompiled')
runner = os.path.join(root, 'deps', 'PS2Recomp', 'ps2xRuntime', 'src', 'runner')
include = os.path.join(root, 'deps', 'PS2Recomp', 'ps2xRuntime', 'include')
removed = 0
for name in os.listdir(runner):
    if name.endswith('.cpp') and not name.startswith('zz_'):
        os.remove(os.path.join(runner, name))
        removed += 1
linked = 0
for name in os.listdir(gen):
    src = os.path.join(gen, name)
    if name.endswith('.cpp'):
        dst = os.path.join(runner, name)
    elif name.endswith('.h'):
        dst = os.path.join(include, name)
        if os.path.exists(dst):
            os.remove(dst)
    else:
        continue
    try:
        os.link(src, dst)
    except OSError:   # a drive without hard links (FAT32 / exFAT): a copy with the same time instead
        shutil.copy2(src, dst)
    linked += 1
print(f'removed {removed} old runner .cpp, linked {linked} files')
