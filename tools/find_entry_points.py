"""List code addresses the game uses as function pointers that the recompiler does not know as function starts.

  python tools/find_entry_points.py game/SLUS_214.31 recompiled/ps2_recompiled_functions.h > candidates.txt

A candidate is a 4-aligned address in the code segment that is referenced as data (a 32-bit word in the data segment,
or a lui/addiu|ori pair in code) and that looks like a function start: the instruction two words earlier is `jr $ra`
(the previous function's return), or the instruction itself allocates a stack frame (addiu $sp, $sp, -N).
"""
import re
import struct
import sys

elf = open(sys.argv[1], 'rb').read()
known = set(int(m, 16) for m in re.findall(r'void \w+?_0x([0-9a-f]+)\(', open(sys.argv[2]).read()))
phoff = struct.unpack_from('<I', elf, 0x1C)[0]
segs = []
for i in range(struct.unpack_from('<H', elf, 0x2C)[0]):
    t, off, va, pa, fs, ms, fl, al = struct.unpack_from('<8I', elf, phoff + 32 * i)
    if t == 1:
        segs.append((off, va, fs, fl))
code = [s for s in segs if s[1] == 0x100000][0]
cbeg, cend = code[1], code[1] + code[2]


def word(a):
    for off, va, fs, fl in segs:
        if va <= a < va + fs:
            return struct.unpack_from('<I', elf, off + a - va)[0]
    return None


def looks_like_start(a):
    if not (cbeg <= a < cend) or a & 3 or a in known:
        return False
    w = word(a)
    prev2 = word(a - 8)
    if prev2 == 0x03E00008:  # jr $ra two words back: a leaf right after the previous function
        return True
    return (w >> 16) == 0x27BD and (w & 0x8000) != 0  # addiu $sp, $sp, -N


refs = {}
for off, va, fs, fl in segs:
    if va == 0x100000:
        continue
    for k in range(0, fs - 3, 4):
        a = struct.unpack_from('<I', elf, off + k)[0]
        if looks_like_start(a):
            refs.setdefault(a, []).append(va + k)
# lui rX, hi / addiu|ori rX, rX, lo in code
off, va, fs, fl = code
for k in range(0, fs - 4, 4):
    w = struct.unpack_from('<I', elf, off + k)[0]
    if (w >> 26) != 0x0F:
        continue
    rt = (w >> 16) & 31
    hi = (w & 0xFFFF) << 16
    for j in range(1, 8):
        w2 = struct.unpack_from('<I', elf, off + k + 4 * j)[0]
        op = w2 >> 26
        if op in (0x09, 0x0D) and ((w2 >> 21) & 31) == rt:
            lo = w2 & 0xFFFF
            a = (hi + (lo - 0x10000 if (op == 0x09 and lo & 0x8000) else lo)) & 0xFFFFFFFF
            if looks_like_start(a):
                refs.setdefault(a, []).append(va + k)
            break
for a in sorted(refs):
    print(f'0x{a:08X}  refs={len(refs[a])} first=0x{refs[a][0]:08X}')
