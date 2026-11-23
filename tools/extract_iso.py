"""Extract every file of a PS2 DVD image (ISO9660) into a folder. Reads only the image you give it.

  python tools/extract_iso.py <your disc image .iso> <out folder>

Prints SYSTEM.CNF's BOOT2 line (the main ELF, named after the serial, e.g. SLUS_214.31). File names lose their
ISO9660 ";1" version suffix. Nothing from the game belongs in git: game/ is git-ignored.
"""
import os
import struct
import sys

SECTOR = 2048


def dir_entries(f, lba, size):
    f.seek(lba * SECTOR)
    d = f.read(size)
    i = 0
    while i < len(d):
        n = d[i]
        if n == 0:   # records never cross a sector: skip to the next one
            i = (i // SECTOR + 1) * SECTOR
            continue
        elba = struct.unpack_from('<I', d, i + 2)[0]
        esize = struct.unpack_from('<I', d, i + 10)[0]
        flags = d[i + 25]
        raw = d[i + 33:i + 33 + d[i + 32]]
        i += n
        if raw in (b'\x00', b'\x01'):   # . and ..
            continue
        name = raw.decode('ascii', 'replace').split(';')[0].rstrip('.')
        yield name, elba, esize, bool(flags & 2)


def extract(f, lba, size, out, stats):
    os.makedirs(out, exist_ok=True)
    for name, elba, esize, is_dir in dir_entries(f, lba, size):
        p = os.path.join(out, name)
        if is_dir:
            extract(f, elba, esize, p, stats)
            continue
        f.seek(elba * SECTOR)
        left = esize
        with open(p, 'wb') as o:
            while left:
                chunk = f.read(min(left, 8 << 20))
                if not chunk:
                    raise IOError(f'{name}: image ends early')
                o.write(chunk)
                left -= len(chunk)
        stats[0] += 1
        stats[1] += esize


def main():
    img, out = sys.argv[1], sys.argv[2]
    with open(img, 'rb') as f:
        f.seek(16 * SECTOR)
        pvd = f.read(SECTOR)
        assert pvd[1:6] == b'CD001', 'not an ISO9660 image'
        root = pvd[156:156 + 34]
        stats = [0, 0]
        extract(f, struct.unpack_from('<I', root, 2)[0], struct.unpack_from('<I', root, 10)[0], out, stats)
    print(f'{stats[0]} files, {stats[1] / 2**20:.0f} MB -> {out}')
    cnf = os.path.join(out, 'SYSTEM.CNF')
    if os.path.isfile(cnf):
        print(open(cnf, encoding='ascii', errors='replace').read().strip())


if __name__ == '__main__':
    main()
