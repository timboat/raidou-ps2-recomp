"""Minimal VU micro-instruction disassembler (lower ops in full for integer/branch/load-store/kick; upper ops by
name only, with the E/D/T/M/I bits). Reads a raw micro-memory image or extracts the game's VU1 microcode from the
ELF's VIF MPG stream.

  python tools/vudis.py game/SLUS_214.31 --elf-vif 0x3A9494 [start end]
"""
import struct
import sys


def sx(v, bits):
    return v - (1 << bits) if v & (1 << (bits - 1)) else v


DEST = lambda i: ''.join(c for c, b in zip('xyzw', (24, 23, 22, 21)) if (i >> b) & 1)
UPPER0 = {0x28: 'ADD', 0x2C: 'SUB', 0x2A: 'MUL', 0x29: 'MADD', 0x2D: 'MSUB', 0x2B: 'MAX', 0x2F: 'MINI', 0x1C: 'MULq',
          0x1D: 'MAXi', 0x1E: 'MULi', 0x1F: 'MINIi', 0x20: 'ADDq', 0x21: 'MADDq', 0x22: 'ADDi', 0x23: 'MADDi',
          0x24: 'SUBq', 0x25: 'MSUBq', 0x26: 'SUBi', 0x27: 'MSUBi', 0x2E: 'OPMSUB'}
SPECIAL2 = {0x30: 'MOVE', 0x31: 'MR32', 0x34: 'LQI', 0x35: 'SQI', 0x36: 'LQD', 0x37: 'SQD', 0x38: 'DIV', 0x39: 'SQRT',
            0x3A: 'RSQRT', 0x3B: 'WAITQ', 0x3C: 'MTIR', 0x3D: 'MFIR', 0x3E: 'ILWR', 0x3F: 'ISWR', 0x40: 'RNEXT',
            0x41: 'RGET', 0x42: 'RINIT', 0x43: 'RXOR', 0x64: 'MFP', 0x68: 'XTOP', 0x69: 'XITOP', 0x6C: 'XGKICK',
            0x70: 'ESADD', 0x71: 'ERSADD', 0x72: 'ELENG', 0x73: 'ERLENG', 0x74: 'EATANxy', 0x75: 'EATANxz',
            0x76: 'ESUM', 0x78: 'ESQRT', 0x79: 'ERSQRT', 0x7A: 'ERCPR', 0x7B: 'WAITP', 0x7C: 'ESIN', 0x7D: 'EATAN',
            0x7E: 'EEXP'}


def lower(i, pc):
    op = i >> 25
    it, is_, imm11 = (i >> 16) & 31, (i >> 11) & 31, sx(i & 0x7FF, 11)
    ft, fs = it, is_
    tgt = lambda: f'0x{(pc + 8 + imm11 * 8) & 0x3FFF:04X}'
    if op == 0x00: return f'LQ.{DEST(i)} vf{ft}, {imm11}(vi{is_})'
    if op == 0x01: return f'SQ.{DEST(i)} vf{fs}, {imm11}(vi{it})'
    if op == 0x04: return f'ILW.{DEST(i)} vi{it}, {imm11}(vi{is_})'
    if op == 0x05: return f'ISW.{DEST(i)} vi{it}, {imm11}(vi{is_})'
    if op == 0x08: return f'IADDIU vi{it}, vi{is_}, 0x{((i >> 10) & 0x7800) | (i & 0x7FF):X}'
    if op == 0x09: return f'ISUBIU vi{it}, vi{is_}, 0x{((i >> 10) & 0x7800) | (i & 0x7FF):X}'
    if 0x10 <= op <= 0x1C:
        n = {0x10: 'FCEQ', 0x11: 'FCSET', 0x12: 'FCAND', 0x13: 'FCOR', 0x14: 'FSEQ', 0x15: 'FSSET', 0x16: 'FSAND',
             0x17: 'FSOR', 0x18: 'FMEQ', 0x1A: 'FMAND', 0x1B: 'FMOR', 0x1C: 'FCGET'}.get(op, f'op{op:X}')
        return f'{n} vi{it}, 0x{i & 0xFFFFFF:X}' if op in (0x10, 0x12, 0x13, 0x1C) else f'{n} vi{it}, vi{is_} 0x{i & 0xFFF:X}'
    if op == 0x20: return f'B {tgt()}'
    if op == 0x21: return f'BAL vi{it}, {tgt()}'
    if op == 0x24: return f'JR vi{is_}'
    if op == 0x25: return f'JALR vi{it}, vi{is_}'
    if op in (0x28, 0x29): return f'{"IBEQ" if op == 0x28 else "IBNE"} vi{it}, vi{is_}, {tgt()}'
    if op in (0x2C, 0x2D, 0x2E, 0x2F): return f'{["IBLTZ", "IBGTZ", "IBLEZ", "IBGEZ"][op - 0x2C]} vi{is_}, {tgt()}'
    if op == 0x40:
        low6 = i & 0x3F
        idd = (i >> 6) & 31
        if low6 == 0x30: return f'IADD vi{idd}, vi{is_}, vi{it}'
        if low6 == 0x31: return f'ISUB vi{idd}, vi{is_}, vi{it}'
        if low6 == 0x32: return f'IADDI vi{it}, vi{is_}, {sx(idd, 5)}'
        if low6 == 0x34: return f'IAND vi{idd}, vi{is_}, vi{it}'
        if low6 == 0x35: return f'IOR vi{idd}, vi{is_}, vi{it}'
        if low6 >= 0x3C:
            code = ((i >> 6) & 31) << 2 | (i & 3)
            n = SPECIAL2.get(code, f'sp2_{code:X}')
            if n in ('XTOP', 'XITOP'): return f'{n} vi{it}'
            if n == 'XGKICK': return f'XGKICK vi{is_}'
            if n in ('ILWR', 'ISWR'): return f'{n}.{DEST(i)} vi{it}, (vi{is_})'
            if n in ('SQI', 'SQD'): return f'{n}.{DEST(i)} vf{fs}, (vi{it}{"++" if n == "SQI" else "--"})'
            if n in ('LQI', 'LQD'): return f'{n}.{DEST(i)} vf{ft}, (vi{is_}{"++" if n == "LQI" else "--"})'
            if n == 'MTIR': return f'MTIR vi{it}, vf{fs}'
            if n == 'MFIR': return f'MFIR.{DEST(i)} vf{ft}, vi{is_}'
            return f'{n} {DEST(i)} vf{fs} vf{ft}'
        return f'special 0x{low6:X}'
    return f'op{op:02X} 0x{i:08X}'


def upper(i):
    flags = ''.join(f for f, b in zip('IEMDT', (31, 30, 29, 28, 27)) if (i >> b) & 1)
    if (i & 0x7FFFFFF) == 0x2FF:
        return 'NOP' + (f' [{flags}]' if flags else '')
    low6 = i & 0x3F
    name = UPPER0.get(low6, f'u{low6:02X}')
    if low6 >= 0x3C:
        name = 'u2'
    return f'{name}.{DEST(i)} vf{(i >> 6) & 31}, vf{(i >> 11) & 31}, vf{(i >> 16) & 31}' + (f' [{flags}]' if flags else '')


def extract_from_elf(path, vif_addr):
    d = open(path, 'rb').read()
    phoff = struct.unpack_from('<I', d, 0x1C)[0]
    segs = []
    for k in range(struct.unpack_from('<H', d, 0x2C)[0]):
        t, off, va, pa, fs, ms, fl, al = struct.unpack_from('<8I', d, phoff + 32 * k)
        if t == 1:
            segs.append((off, va, fs))

    def rd(a, n):
        for off, va, fs in segs:
            if va <= a < va + fs:
                return d[off + a - va:off + a - va + n]
        raise ValueError(hex(a))
    code = bytearray(0x4000)
    pos = vif_addr
    while True:
        w = struct.unpack('<I', rd(pos, 4))[0]
        cmd = (w >> 24) & 0x7F
        if cmd == 0x4A:
            n = (((w >> 16) & 0xFF) or 256) * 8
            imm = w & 0xFFFF
            code[imm * 8:imm * 8 + n] = rd(pos + 4, n)
            pos += 4 + n
        elif cmd == 0:
            pos += 4
        else:
            break
    return code


def main():
    if '--elf-vif' in sys.argv:
        k = sys.argv.index('--elf-vif')
        code = extract_from_elf(sys.argv[1], int(sys.argv[k + 1], 16))
        rest = sys.argv[k + 2:]
    else:
        code = open(sys.argv[1], 'rb').read()
        rest = sys.argv[2:]
    start = int(rest[0], 16) if rest else 0
    end = int(rest[1], 16) if len(rest) > 1 else start + 0x100
    for pc in range(start, end, 8):
        lo, up = struct.unpack_from('<II', code, pc)
        print(f'{pc:04X}: {lower(lo, pc):40s} | {upper(up)}')


if __name__ == '__main__':
    main()
