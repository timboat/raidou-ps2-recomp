"""Raidou Kuzunoha vs. the Soulless Army PC port -- the one-click setup that SETUP.bat runs.

From your own disc image (USA, SLUS-21431) it:
  1. checks the image and extracts the game files into game/
  2. downloads PS2Recomp (the recompiler + runtime) at the pinned commit into deps/PS2Recomp and applies
     patches/0001-raidou-runtime-fixes.patch
  3. builds the recompiler (build/tools)
  4. recompiles the game's code from the disc (recompiled/) and puts it into PS2Recomp's runner
  5. turns the game's VU1 microcode into C++ with ps2_vu1_emit (field and battles at 60 instead of ~30 fps)
  6. builds the game, build/runtime/ps2xRuntime/Release/ps2EntryRunner.exe
  7. builds the launcher, RaidouLauncher.exe
  8. offers a desktop shortcut and to start the launcher
The compiler (clang-cl, with Visual Studio's SDK or one fetched by xwin) is found or downloaded by toolchain.py when
the first build needs it.

Nothing from the game is in this repo: the disc's files, the code made from them and everything built from that
stay on your PC. Finished steps are skipped when you run it again; after an update (git pull or a new ZIP) it
re-applies a changed patch and rebuilds what changed. Everything is logged in logs/setup.log.

usage: setup.py [disc image .iso] [--check]
  --check   report what each step would do, and change, download or build nothing

Test switches (see also toolchain.py): RAIDOU_ISO=<image> (as the first argument), RAIDOU_ASSUME_YES=1 (every
[Y/n] gets its default; no desktop shortcut and no launcher start then, unless RAIDOU_TEST_DESKTOP=<folder> names
where a test shortcut goes), RAIDOU_TEST_DESKTOP=<folder>.
"""
import filecmp
import hashlib
import importlib.util
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
import traceback
import zlib

sys.dont_write_bytecode = True   # no __pycache__ folders in the repo
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import netcert      # noqa: E402
import toolchain    # noqa: E402
from toolchain import ROOT, ask, say, yes, fwd   # noqa: E402

TITLE = 'Raidou Kuzunoha vs. the Soulless Army (PC port)'

# --- the disc ---
SECTOR = 2048
ISO_SIZE = 3186098176                     # the USA disc as a plain 2048-byte-sector image
ELF_NAME = 'SLUS_214.31'
ELF_SIZE = 3624592
ELF_CRC = 0x58ECD41E
GAME = os.path.join(ROOT, 'game')
ELF = os.path.join(GAME, ELF_NAME)
GAME_PART = os.path.join(GAME, '.extracting')   # the launcher's extraction uses the same folder name

# --- PS2Recomp ---
DEPS = os.path.join(ROOT, 'deps')
PS2RECOMP = os.path.join(DEPS, 'PS2Recomp')
PS2RECOMP_URL = 'https://github.com/ran-j/PS2Recomp.git'
PS2RECOMP_COMMIT = 'e5636981a1c9de368f6b71e819c3dc188dfedbf4'
PATCH = os.path.join(ROOT, 'patches', '0001-raidou-runtime-fixes.patch')
PATCH_RECORD = os.path.join(DEPS, '.raidou_patch_sha256')         # "<sha256 of the applied patch>\n<commit>\n"
PATCH_COPY = os.path.join(DEPS, '.raidou_patch_applied.patch')    # that patch, to take it out again after an update
GENERATED_TRACKED = {'ps2xRuntime/src/runner/register_functions.cpp'}   # tracked upstream, replaced by ours
RUNNER = os.path.join(PS2RECOMP, 'ps2xRuntime', 'src', 'runner')
INCLUDE = os.path.join(PS2RECOMP, 'ps2xRuntime', 'include')

# --- what is built ---
BUILD = os.path.join(ROOT, 'build')
TOOLS_BUILD = os.path.join(BUILD, 'tools')
RUNTIME_BUILD = os.path.join(BUILD, 'runtime')
LAUNCHER_BUILD = os.path.join(BUILD, 'launcher')
RECOMP_EXE = os.path.join(TOOLS_BUILD, 'ps2xRecomp', 'Release', 'ps2_recomp.exe')
GAME_EXE = os.path.join(RUNTIME_BUILD, 'ps2xRuntime', 'Release', 'ps2EntryRunner.exe')
EMIT_TARGET = 'ps2xVu1Emit'
EMIT_EXE = os.path.join(RUNTIME_BUILD, 'ps2xRuntime', 'Release', 'ps2_vu1_emit.exe')
LAUNCHER_OUT = os.path.join(LAUNCHER_BUILD, 'Release', 'RaidouLauncher.exe')
LAUNCHER_EXE = os.path.join(ROOT, 'RaidouLauncher.exe')
TOML = os.path.join(ROOT, 'config', 'raidou_analyzer.toml')
RECOMPILED = os.path.join(ROOT, 'recompiled')
RECOMP_STAMP = os.path.join(RECOMPILED, '.raidou_stamp')
RECOMP_TMP = os.path.join(BUILD, 'recompile_tmp')
VU1_TMP = os.path.join(BUILD, 'vu1_tmp')
OVERRIDE = os.path.join(ROOT, 'overrides', 'zz_raidou_overrides.cpp')
LOGS = os.path.join(ROOT, 'logs')
SHORTCUT_NAME = 'Raidou Kuzunoha.lnk'

COMMON_DEFS = ['-DPS2X_BUILD_TEST=OFF', '-DPS2X_BUILD_STUDIO=OFF']
TOOLS_DEFS = ['-DPS2X_BUILD_RECOMP=ON', '-DPS2X_BUILD_ANALYZER=OFF', '-DPS2X_BUILD_RUNTIME=OFF'] + COMMON_DEFS
RUNTIME_DEFS = ['-DPS2X_BUILD_RUNTIME=ON', '-DPS2X_BUILD_RECOMP=OFF', '-DPS2X_BUILD_ANALYZER=OFF',
                '-DPS2X_ENABLE_FFMPEG=OFF', '-DPS2X_ENABLE_AGRESSIVE_LOGS=OFF', '-DPS2X_ENABLE_DEBUG_UI=ON',
                '-DPS2X_ENABLE_SCCACHE=OFF'] + COMMON_DEFS
STEPS = 8


class Stop(Exception):
    """The setup cannot go on; the message says why and what to do."""


# =================================================================================================
# small helpers
# =================================================================================================

def rel(p):
    try:
        return os.path.relpath(p, ROOT)
    except ValueError:
        return p


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''):
            h.update(b)
    return h.hexdigest()


def crc32_file(path):
    c = 0
    with open(path, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''):
            c = zlib.crc32(b, c)
    return c & 0xFFFFFFFF


def read_text(path):
    try:
        with open(path, encoding='utf-8', errors='replace') as f:
            return f.read()
    except OSError:
        return None


def write_text(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path + '.part', 'w', encoding='utf-8', newline='\n') as f:
        f.write(text)
    os.replace(path + '.part', path)


def same_bytes(a, b):
    return os.path.isfile(a) and os.path.isfile(b) and filecmp.cmp(a, b, shallow=False)


def free_gb(path):
    while path and not os.path.isdir(path):
        path = os.path.dirname(path)
    return shutil.disk_usage(path).free / 2 ** 30


def mmss(sec):
    sec = int(sec)
    return f'{sec // 60}:{sec % 60:02d}'


def patch_sha():
    return sha256_file(PATCH)


def scan(roots, skip=()):
    """(fingerprint, newest mtime, files) of everything under roots (files or folders): path, size and mtime of
    each file. os.stat, not the directory listing: a hard link's listing can show an old size and time."""
    h = hashlib.sha256()
    newest, n = 0, 0
    skip = {os.path.normcase(os.path.normpath(s)) for s in skip}

    def add(p):
        nonlocal newest, n
        try:
            st = os.stat(p)
        except OSError:
            return
        h.update(f'{rel(p)}\0{st.st_size}\0{st.st_mtime_ns}\n'.encode('utf-8', 'replace'))
        newest = max(newest, st.st_mtime_ns)
        n += 1

    for r in roots:
        if os.path.isfile(r):
            add(r)
            continue
        for d, dirs, files in os.walk(r):
            dirs[:] = sorted(x for x in dirs if x != '.git' and os.path.normcase(os.path.join(d, x)) not in skip)
            for f in sorted(files):
                p = os.path.join(d, f)
                if f.startswith('.raidou_') or os.path.normcase(p) in skip:
                    continue
                add(p)
    return h.hexdigest(), newest, n


def built_state(out, stamp, roots, skip=()):
    """(up to date?, why) for a build output: the setup's stamp (the inputs as they were at its last build) when it
    has one, else the output's date against its newest input (a developer's build)."""
    if not os.path.isfile(out):
        return False, f'{rel(out)} is not built yet'
    fp, newest, _ = scan(roots, skip)
    try:
        with open(stamp) as f:
            s = json.load(f)
    except (OSError, ValueError):
        s = None
    st = os.stat(out)
    if s:
        if s.get('inputs') == fp and s.get('out') == [st.st_size, st.st_mtime_ns]:
            return True, f'{rel(out)} is up to date (nothing changed since the setup built it)'
        return False, f'sources changed since the setup built {rel(out)}'
    if st.st_mtime_ns >= newest:
        return True, f'{rel(out)} is newer than all its sources'
    return False, f'sources are newer than {rel(out)}'


def mark_built(out, stamp, fp):
    if os.path.isfile(out):
        st = os.stat(out)
        write_text(stamp, json.dumps({'inputs': fp, 'out': [st.st_size, st.st_mtime_ns]}) + '\n')


def running_paths(name):
    """Full paths of the running processes named name (e.g. ps2EntryRunner.exe)."""
    found = []
    if os.name != 'nt':
        return found
    try:
        import ctypes
        from ctypes import wintypes
        k = ctypes.windll.kernel32
        arr = (wintypes.DWORD * 8192)()
        needed = wintypes.DWORD()
        if not k.K32EnumProcesses(arr, ctypes.sizeof(arr), ctypes.byref(needed)):
            return found
        k.OpenProcess.restype = wintypes.HANDLE
        for pid in arr[:needed.value // ctypes.sizeof(wintypes.DWORD)]:
            h = k.OpenProcess(0x1000, False, pid)   # PROCESS_QUERY_LIMITED_INFORMATION
            if not h:
                continue
            buf = ctypes.create_unicode_buffer(32768)
            size = wintypes.DWORD(len(buf))
            if k.QueryFullProcessImageNameW(wintypes.HANDLE(h), 0, buf, ctypes.byref(size)):
                if os.path.basename(buf.value).lower() == name.lower():
                    found.append(buf.value)
            k.CloseHandle(wintypes.HANDLE(h))
    except (OSError, AttributeError, ValueError):
        pass
    return found


def is_running(path):
    want = os.path.normcase(os.path.abspath(path))
    return any(os.path.normcase(p) == want for p in running_paths(os.path.basename(path)))


def step(n, text):
    say()
    say(f'[{n}/{STEPS}] {text}')


# =================================================================================================
# 1. the disc image -> game/
# =================================================================================================

def extract_iso_module():
    spec = importlib.util.spec_from_file_location('raidou_extract_iso', os.path.join(ROOT, 'tools', 'extract_iso.py'))
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


def elf_ok():
    try:
        return os.path.getsize(ELF) == ELF_SIZE and crc32_file(ELF) == ELF_CRC
    except OSError:
        return False


def game_state():
    if elf_ok() and os.path.isfile(os.path.join(GAME, 'SYSTEM.CNF')):
        n = sum(len(fs) for _, _, fs in os.walk(GAME))
        return True, f'game\\{ELF_NAME} is the USA game (CRC32 {ELF_CRC:08X}); {n} files in game\\'
    if os.path.isfile(ELF):
        return False, f'game\\{ELF_NAME} is there but not the expected one: it is extracted again from your disc image'
    return False, 'game\\ has no game files yet: they are extracted from your disc image (3 GB)'


def check_boot(text):
    """SYSTEM.CNF's text: Stop unless it boots this game's program."""
    m = re.search(r'BOOT2\s*=\s*cdrom0:\\?([^;\s]+)', text, re.I)
    boot = m.group(1) if m else '(nothing)'
    if boot.upper() != ELF_NAME:
        if re.match(r'SL[PK]M_|SCPS_|SLPS_', boot.upper()):
            raise Stop(f'a PS2 game that boots {boot} (a Japanese or Asian disc?); only the USA disc '
                       f'(SLUS-21431) is supported')
        if boot.upper().startswith('SLES_'):
            raise Stop(f'a PS2 game that boots {boot} (a European disc?); only the USA disc (SLUS-21431) '
                       f'is supported')
        raise Stop(f'a PS2 game, but not Raidou Kuzunoha vs. the Soulless Army (USA): it boots {boot}')


def disc_folder(path):
    """The folder of the disc's own files that path names (a mounted image or the disc in its drive, such as E:\\,
    or a copy of its files; also SYSTEM.CNF or SLUS_214.31 in it), or None."""
    if os.path.isdir(path):
        d = path
    elif os.path.basename(path).upper() in ('SYSTEM.CNF', ELF_NAME):
        d = os.path.dirname(path)
    else:
        return None
    return d if os.path.isfile(os.path.join(d, 'SYSTEM.CNF')) else None


def check_folder(d):
    """The disc's files in folder d as [(relative path, None, size)] when they are Raidou Kuzunoha (USA)."""
    try:
        if os.path.samefile(d, GAME):
            raise Stop('that is this setup\'s own game folder: give your disc image, or the disc in its drive')
    except OSError:
        pass
    with open(os.path.join(d, 'SYSTEM.CNF'), 'rb') as f:
        check_boot(f.read(4096).decode('ascii', 'replace'))
    elf = os.path.join(d, ELF_NAME)
    if not os.path.isfile(elf):
        raise Stop(f'SYSTEM.CNF names {ELF_NAME}, but the folder has no such file (an incomplete copy?)')
    size, crc = os.path.getsize(elf), crc32_file(elf)
    if size != ELF_SIZE or crc != ELF_CRC:
        raise Stop(f'the USA disc, but its game program is not the one this port is made for (CRC32 {crc:08X}, '
                   f'expected {ELF_CRC:08X}): a modified copy?')
    out = []
    for root, dirs, files in os.walk(d):
        dirs[:] = sorted(x for x in dirs if x.upper() not in ('SYSTEM VOLUME INFORMATION', '$RECYCLE.BIN') and
                         not x.startswith('.'))
        for n in sorted(files):
            p = os.path.join(root, n)
            out.append((os.path.relpath(p, d).replace('\\', '/'), None, os.path.getsize(p)))
    return out


def image_path(path):
    """The disc image file to read for path (a .cue: the .bin it names), or Stop for what cannot be read."""
    ext = os.path.splitext(path)[1].lower()
    if os.path.isdir(path):
        raise Stop('a folder without the disc\'s files in it: give the .iso file itself, or the disc\'s drive or '
                   'folder (the one with SYSTEM.CNF and SLUS_214.31 in it)')
    if not os.path.isfile(path):
        raise Stop('no such file')
    if ext in ('.zip', '.7z', '.rar'):
        raise Stop('a compressed archive: unpack it first (Explorer: right-click -> Extract All; 7-Zip for .7z and '
                   '.rar) and give the .iso that is inside')
    if ext == '.chd':
        raise Stop('a CHD image (an emulator format): turn it back into an .iso with chdman, which comes with MAME: '
                   'chdman extractdvd -i "<name>.chd" -o "<name>.iso", then give that .iso')
    if ext in ('.cso', '.zso'):
        raise Stop('a compressed CSO/ZSO image (an emulator format): decompress it to an .iso first, for example '
                   'with maxcso --decompress, then give that .iso')
    if ext == '.cue':
        text = read_text(path) or ''
        m = re.search(r'^\s*FILE\s+"([^"]+)"', text, re.I | re.M) or re.search(r'^\s*FILE\s+(\S+)', text, re.I | re.M)
        if not m:
            raise Stop('a .cue sheet that names no image file')
        b = os.path.join(os.path.dirname(path), m.group(1))
        if not os.path.isfile(b):
            raise Stop(f'the .cue sheet names {m.group(1)}, which is not next to it')
        say(f'  (the .cue sheet names {b}: reading that)')
        return b
    return path


def iso_tree(path):
    """The files of an ISO9660 image as [(relative path, sector, size)], or raises Stop with what is wrong."""
    xi = extract_iso_module()
    out = []
    with open(path, 'rb') as f:
        f.seek(16 * SECTOR)
        pvd = f.read(SECTOR)
        if pvd[1:6] != b'CD001':
            raise Stop('not an ISO disc image (no ISO9660 volume where an .iso has it). A raw .bin (2352-byte '
                       'sectors) or another format has to be converted to an .iso first (most disc image tools can '
                       'save as .iso); you can also make a new .iso from your disc, or put the disc in the drive and '
                       'give the drive (such as E:\\)')
        root = pvd[156:156 + 34]

        def walk(lba, size, prefix, depth):
            if size > 16 << 20 or depth > 16:
                raise Stop('its file system is damaged (a directory record does not make sense)')
            for name, elba, esize, is_dir in xi.dir_entries(f, lba, size):
                if not name or name in ('.', '..') or '/' in name or '\\' in name:
                    continue
                if is_dir:
                    walk(elba, esize, prefix + name + '/', depth + 1)
                else:
                    out.append((prefix + name, elba, esize))

        walk(int.from_bytes(root[2:6], 'little'), int.from_bytes(root[10:14], 'little'), '', 0)
    return out


def read_from_iso(f, lba, size):
    f.seek(lba * SECTOR)
    data = f.read(size)
    if len(data) != size:
        raise Stop('the image ends early (an incomplete copy?)')
    return data


def check_iso(path):
    """The image's file list when it is Raidou Kuzunoha (USA), else Stop with a clear reason."""
    if not os.path.isfile(path):
        raise Stop('no such file')
    if os.path.getsize(path) < 64 * SECTOR:
        raise Stop('too small to be a disc image')
    tree = iso_tree(path)
    names = {p.upper(): (p, lba, size) for p, lba, size in tree}
    cnf = names.get('SYSTEM.CNF')
    if not cnf:
        raise Stop('a disc image, but not of a PS2 game (no SYSTEM.CNF)')
    with open(path, 'rb') as f:
        check_boot(read_from_iso(f, cnf[1], min(cnf[2], 4096)).decode('ascii', 'replace'))
        e = names.get(ELF_NAME)
        if not e:
            raise Stop(f'SYSTEM.CNF names {ELF_NAME}, but the disc has no such file (a damaged image?)')
        crc = zlib.crc32(read_from_iso(f, e[1], e[2])) & 0xFFFFFFFF
    if e[2] != ELF_SIZE or crc != ELF_CRC:
        raise Stop(f'the USA disc, but its game program is not the one this port is made for (CRC32 {crc:08X}, '
                   f'expected {ELF_CRC:08X}): a bad or modified dump?')
    return tree


def try_iso(path):
    """(image file or disc folder, its files) when path is this game's disc, else None (after saying why)."""
    raw = path.strip().strip('"')
    if re.fullmatch(r'[A-Za-z]:', raw):   # a drive typed as E: (abspath would give that drive's current folder)
        raw += '\\'
    path = os.path.abspath(raw)
    try:
        d = disc_folder(path)
        if d:
            path, tree = d, check_folder(d)
        else:
            path = image_path(path)
            tree = check_iso(path)
    except Stop as e:
        say(f'  {path}:')
        say(f'    {e}')
        return None
    except OSError as e:
        say(f'  {path}: cannot read it ({e.strerror or e})')
        return None
    say(f'  {path}: Raidou Kuzunoha vs. the Soulless Army (USA, SLUS-21431)' +
        (' (the disc\'s files: copied from there)' if os.path.isdir(path) else ''))
    return path, tree


def iso_candidates():
    """Disc images next to the repo (its folder and the one above it) that look like this game."""
    seen = []
    for d in (ROOT, os.path.dirname(ROOT)):
        try:
            names = sorted(os.listdir(d))
        except OSError:
            continue
        for n in names:
            p = os.path.join(d, n)
            if not n.lower().endswith('.iso') or p in seen:
                continue
            try:
                size = os.path.getsize(p)
            except OSError:
                continue
            if 'raidou' in n.lower() or size == ISO_SIZE:
                seen.append(p)
    return seen


def pick_file():
    """A file dialog for the disc image: tkinter, else Windows' own (PowerShell). '' when cancelled or none works."""
    say('  A window asks for your disc image (it may be behind this one).')
    start = os.path.dirname(ROOT)
    try:
        import tkinter
        from tkinter import filedialog
        r = tkinter.Tk()
        r.withdraw()
        r.attributes('-topmost', True)
        p = filedialog.askopenfilename(parent=r, title='Your Raidou Kuzunoha disc image (USA, SLUS-21431)',
                                       initialdir=start, filetypes=[('Disc images', '*.iso *.cue'), ('All files', '*.*')])
        r.destroy()
        return os.path.normpath(p) if p else ''
    except Exception:   # no tkinter in this Python (the portable one), or no display
        pass
    ps = ("[Console]::OutputEncoding = [Text.Encoding]::UTF8; Add-Type -AssemblyName System.Windows.Forms; "
          "$o = New-Object System.Windows.Forms.Form; $o.TopMost = $true; "
          "$d = New-Object System.Windows.Forms.OpenFileDialog; "
          "$d.Title = 'Your Raidou Kuzunoha disc image (USA, SLUS-21431)'; "
          "$d.Filter = 'Disc images (*.iso;*.cue)|*.iso;*.cue|All files (*.*)|*.*'; $d.InitialDirectory = $env:RAIDOU_DIR; "
          "if ($d.ShowDialog($o) -eq [System.Windows.Forms.DialogResult]::OK) { [Console]::Out.Write($d.FileName) }")
    try:
        r = subprocess.run(['powershell', '-NoProfile', '-STA', '-Command', ps], capture_output=True,
                           env=dict(os.environ, RAIDOU_DIR=start), timeout=3600)
        return r.stdout.decode('utf-8', 'replace').strip()
    except (OSError, subprocess.SubprocessError):
        return ''


def extract(path, tree):
    total = sum(s for _, _, s in tree)
    need = total / 2 ** 30 + 0.5
    if free_gb(GAME) < need:
        raise Stop(f'extracting needs {need:.1f} GB free on the drive of {GAME}; there are {free_gb(GAME):.1f} GB. '
                   f'Free some space and run SETUP.bat again.')
    folder = os.path.isdir(path)   # the disc's own files (a mounted image, the drive, a copy): copied
    say(f'  {"copying" if folder else "extracting"} {len(tree)} files ({total / 2 ** 20:,.0f} MB) into game\\ ...')
    shutil.rmtree(GAME_PART, ignore_errors=True)
    os.makedirs(GAME_PART, exist_ok=True)
    done, shown, t0 = 0, 0.0, time.time()
    img = None if folder else open(path, 'rb')
    try:
        for name, lba, size in tree:
            out = os.path.join(GAME_PART, *name.split('/'))
            os.makedirs(os.path.dirname(out), exist_ok=True)
            if folder:
                f = open(os.path.join(path, *name.split('/')), 'rb')
            else:
                f = img
                f.seek(lba * SECTOR)
            left = size
            try:
                with open(out, 'wb') as o:
                    while left:
                        chunk = f.read(min(left, 8 << 20))
                        if not chunk:
                            raise Stop(f'{name}: ' + ('the file is shorter than its folder listing says (a read '
                                                      'error?)' if folder else
                                                      'the image ends early (an incomplete copy?)'))
                        o.write(chunk)
                        left -= len(chunk)
                        done += len(chunk)
                        if time.time() - shown > 0.5:
                            shown = time.time()
                            sys.stdout.write(f'\r  {done / 2 ** 20:,.0f} of {total / 2 ** 20:,.0f} MB  -  '
                                             f'{mmss(shown - t0)}   ')
                            sys.stdout.flush()
            finally:
                if folder:
                    f.close()
    finally:
        if img:
            img.close()
    sys.stdout.write(f'\r  {total / 2 ** 20:,.0f} of {total / 2 ** 20:,.0f} MB  -  {mmss(time.time() - t0)}   \n')
    # into game\, the game program last: game\SLUS_214.31 there means the extraction is complete
    for name, _, _ in sorted(tree, key=lambda t: t[0].upper() == ELF_NAME):
        dst = os.path.join(GAME, *name.split('/'))
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        if os.path.isfile(dst) and not os.access(dst, os.W_OK):
            os.chmod(dst, 0o666)   # a read-only file from an earlier copy: replace it all the same
        os.replace(os.path.join(GAME_PART, *name.split('/')), dst)
    shutil.rmtree(GAME_PART, ignore_errors=True)
    if not elf_ok():
        raise Stop(f'game\\{ELF_NAME} does not check out after extracting it (CRC32): is the drive failing?')
    say(f'  game\\: {len(tree)} files')


def get_game(arg):
    ok, why = game_state()
    if ok:
        say(f'  {why}: OK')
        return
    say('  ' + why)
    for p in [a for a in (arg, os.environ.get('RAIDOU_ISO')) if a]:
        found = try_iso(p)
        if found:
            return extract(*found)
    for p in iso_candidates():
        if arg and os.path.normcase(os.path.abspath(p)) == os.path.normcase(os.path.abspath(arg)):
            continue
        found = try_iso(p)
        if found and yes(f'  Found your disc image next to this folder:\n    {found[0]}\n  Use it?'):
            return extract(*found)
    if toolchain.assume_yes():
        raise Stop('no disc image (RAIDOU_ASSUME_YES run: give it as the first argument or in RAIDOU_ISO)')
    say('  Your Raidou Kuzunoha vs. the Soulless Army disc image is needed: the USA disc (SLUS-21431) as an .iso,')
    say('  or the disc itself in its drive (or a mounted .iso): then give the drive, such as E:\\')
    browse = True
    while True:
        p = pick_file() if browse else ''
        browse = False
        if not p:
            a = ask('  Drag the .iso file (or type the disc\'s drive, such as E:) into this window and press Enter\n'
                    '  (B = browse, Enter alone = stop): ')
            if a.lower() == 'b':
                browse = True
                continue
            if not a:
                raise Stop('no disc image: run SETUP.bat again with it (drag the .iso onto SETUP.bat)')
            p = a
        found = try_iso(p)
        if found:
            return extract(*found)


# =================================================================================================
# 2. PS2Recomp + our patch
# =================================================================================================

def git(*args, cwd=None, check=True, env=None):
    """git in deps/PS2Recomp (or cwd). Its own config applies: a developer's clone made with core.autocrlf=true
    has CRLF files, which git apply / diff only match through that setting."""
    cwd = cwd or PS2RECOMP
    exe = shutil.which('git')
    if not exe:
        raise Stop('Git is missing: run SETUP.bat (it finds Git or downloads a portable one)')
    e = dict(env or os.environ, GIT_TERMINAL_PROMPT='0')
    toolchain.log_write(f'> git {" ".join(args)}  (in {rel(cwd)})\n')
    # safe.directory: see toolchain.git_longpaths (a folder owned by another account).
    r = subprocess.run([exe, '-c', 'advice.detachedHead=false', '-c', 'core.longpaths=true', '-c', 'safe.directory=*', *args], cwd=cwd,
                       capture_output=True, text=True, errors='replace', env=e, stdin=subprocess.DEVNULL)
    toolchain.log_write((r.stdout or '') + (r.stderr or ''))
    if check and r.returncode:
        say(((r.stdout or '') + (r.stderr or '')).rstrip())
        raise RuntimeError('git ' + ' '.join(args) + ' failed')
    return r


def retry(action, cleanup=None, tries=4):
    """Downloads from GitHub fail now and then (a dropped connection): wait and try again."""
    for n in range(1, tries + 1):
        try:
            return action()
        except RuntimeError:
            if n == tries:
                raise Stop('the download kept failing: check the internet connection and run SETUP.bat again '
                           '(it continues where it stopped)')
            say(f'  the download failed; trying again in {15 * n} s ...')
            if cleanup:
                cleanup()
            time.sleep(15 * n)


def read_record():
    t = read_text(PATCH_RECORD)
    if not t:
        return None
    lines = t.split()
    return (lines[0], lines[1] if len(lines) > 1 else PS2RECOMP_COMMIT)


def write_record():
    shutil.copyfile(PATCH, PATCH_COPY + '.part')
    os.replace(PATCH_COPY + '.part', PATCH_COPY)
    write_text(PATCH_RECORD, f'{patch_sha()}\n{PS2RECOMP_COMMIT}\n')


def tree_changes(patch):
    """The tracked files of deps/PS2Recomp that differ from HEAD + patch (patch None: from HEAD), worked out in a
    private index: the working tree and its index are not touched. None when the patch does not fit HEAD."""
    with tempfile.TemporaryDirectory(prefix='raidou_idx_') as td:
        env = dict(os.environ, GIT_INDEX_FILE=os.path.join(td, 'index'))
        git('read-tree', 'HEAD', env=env)
        if patch and git('apply', '--cached', '--whitespace=nowarn', patch, env=env, check=False).returncode:
            return None
        r = git('diff', '--name-only', env=env)
        return sorted(n for n in r.stdout.splitlines() if n and n not in GENERATED_TRACKED)


def patch_fits(patch, reverse=False):
    args = ['apply', '--check', '--whitespace=nowarn'] + (['-R'] if reverse else []) + [patch]
    return git(*args, check=False).returncode == 0


def ps2recomp_state():
    """(state, detail): missing, current, old-patch, unpatched, old-commit, other-commit, local-changes."""
    if not os.path.isdir(os.path.join(PS2RECOMP, '.git')):
        return 'missing', None
    head = git('rev-parse', 'HEAD', check=False).stdout.strip()
    rec = read_record()
    have_copy = rec and os.path.isfile(PATCH_COPY) and sha256_file(PATCH_COPY) == rec[0]
    if head == PS2RECOMP_COMMIT:
        if patch_fits(PATCH, reverse=True):
            return 'current', tree_changes(PATCH) or []
        if have_copy and rec[0] != patch_sha():
            extra = tree_changes(PATCH_COPY)
            if extra == []:
                return 'old-patch', None
            return 'local-changes', extra
        extra = tree_changes(None)
        if extra == [] and patch_fits(PATCH):
            return 'unpatched', None
        return 'local-changes', tree_changes(PATCH) or extra   # the files that differ from the patched state
    if have_copy and rec[1] == head and tree_changes(PATCH_COPY) == []:
        return 'old-commit', head
    if tree_changes(None) == []:
        return 'other-commit', head
    return 'local-changes', tree_changes(None)


def local_changes_stop(extra):
    files = extra or []
    lines = '\n'.join('    ' + f for f in files[:12]) + ('\n    ...' if len(files) > 12 else '')
    raise Stop('deps\\PS2Recomp has local changes that are not this repo\'s patch' + (':\n' + lines if files else '')
               + '\n  The setup does not touch them. Keep your work (commit it, or save it as a patch), then either '
                 'undo those changes or delete deps\\PS2Recomp so the setup downloads it again, and run SETUP.bat '
                 'again.')


def clone_ps2recomp():
    part = PS2RECOMP + '.part'
    if not (os.path.isdir(os.path.join(part, '.git')) and
            git('cat-file', '-e', PS2RECOMP_COMMIT + '^{commit}', cwd=part, check=False).returncode == 0):
        shutil.rmtree(part, ignore_errors=True)
        os.makedirs(part)
        say(f'  downloading PS2Recomp ({PS2RECOMP_URL}) at {PS2RECOMP_COMMIT[:7]} ...')
        git('init', '--quiet', cwd=part)
        git('config', 'core.autocrlf', 'false', cwd=part)   # the files as upstream has them (the patch is LF)
        git('remote', 'add', 'origin', PS2RECOMP_URL, cwd=part)

        def fetch():
            if git('fetch', '--quiet', '--depth', '1', 'origin', PS2RECOMP_COMMIT, cwd=part, check=False).returncode:
                git('fetch', '--quiet', 'origin', cwd=part)   # a server without fetch-by-commit: everything
        retry(fetch)
    git('checkout', '--quiet', '--force', PS2RECOMP_COMMIT, cwd=part)
    if os.path.exists(PS2RECOMP):   # a deps\PS2Recomp that is not a git checkout: keep it, out of the way
        aside = PS2RECOMP + '.old'
        n = 1
        while os.path.exists(aside):
            n += 1
            aside = f'{PS2RECOMP}.old{n}'
        os.replace(PS2RECOMP, aside)
        say(f'  (the earlier deps\\PS2Recomp was not a git checkout: moved to {rel(aside)})')
    os.replace(part, PS2RECOMP)


def apply_patch(patch, reverse=False):
    r = git('apply', '--whitespace=nowarn', *(['-R'] if reverse else []), patch, check=False)
    return r.returncode == 0


def switch_commit():
    """Clean tree (besides generated files) at another commit -> the pinned one."""
    reg = os.path.join(RUNNER, 'register_functions.cpp')
    if os.path.isfile(reg) and os.stat(reg).st_nlink > 1:
        os.remove(reg)   # a hard link to recompiled\ (sync_recompiled): git must write a new file, not into it
    if git('cat-file', '-e', PS2RECOMP_COMMIT + '^{commit}', check=False).returncode:
        retry(lambda: git('fetch', '--quiet', '--depth', '1', 'origin', PS2RECOMP_COMMIT))
    git('checkout', '--quiet', '--force', PS2RECOMP_COMMIT)


def get_ps2recomp(ctx):
    if not os.path.isfile(PATCH):
        raise Stop(f'{rel(PATCH)} is missing: download the whole repo again')
    os.makedirs(DEPS, exist_ok=True)
    state, detail = ps2recomp_state()
    if state == 'current':
        rec = read_record()
        if not rec or rec[0] != patch_sha() or not os.path.isfile(PATCH_COPY):
            write_record()
        say(f'  deps\\PS2Recomp: {PS2RECOMP_COMMIT[:7]} with the patch applied: OK')
        if detail:
            say(f'  ({len(detail)} more local change(s) in it, kept: {", ".join(detail[:4])}'
                f'{", ..." if len(detail) > 4 else ""})')
        return
    if state == 'local-changes':
        local_changes_stop(detail)
    ctx.patched = True
    if state == 'missing':
        clone_ps2recomp()
        if not apply_patch(PATCH):
            raise Stop(f'{rel(PATCH)} does not apply to PS2Recomp {PS2RECOMP_COMMIT[:7]} (see logs\\setup.log)')
        write_record()
        say('  deps\\PS2Recomp: downloaded and patched')
        return
    if state == 'unpatched':
        if not apply_patch(PATCH):
            raise Stop(f'{rel(PATCH)} does not apply to deps\\PS2Recomp (see logs\\setup.log)')
        write_record()
        say('  deps\\PS2Recomp: patch applied')
        return
    if state == 'old-patch':
        say('  deps\\PS2Recomp: this repo\'s patch changed (an update): applying the new one')
        if not apply_patch(PATCH_COPY, reverse=True):
            raise Stop('the earlier patch could not be taken out of deps\\PS2Recomp (see logs\\setup.log)')
        if not apply_patch(PATCH):
            apply_patch(PATCH_COPY)   # back as it was
            raise Stop(f'the new {rel(PATCH)} does not apply to deps\\PS2Recomp; it is left as it was '
                       f'(see logs\\setup.log)')
        write_record()
        say('  deps\\PS2Recomp: patch updated')
        return
    # another commit: old-commit (our earlier pin, with its patch) or a clean checkout of some other commit
    if state == 'other-commit' and not yes(f'  deps\\PS2Recomp is at {detail[:7]}, not the pinned '
                                           f'{PS2RECOMP_COMMIT[:7]}. Switch it (it has no local changes)?'):
        raise Stop('deps\\PS2Recomp is not at the pinned commit')
    say(f'  deps\\PS2Recomp: moving from {detail[:7]} to {PS2RECOMP_COMMIT[:7]}')
    if state == 'old-commit' and not apply_patch(PATCH_COPY, reverse=True):
        raise Stop('the earlier patch could not be taken out of deps\\PS2Recomp (see logs\\setup.log)')
    switch_commit()
    if not apply_patch(PATCH):
        raise Stop(f'{rel(PATCH)} does not apply to PS2Recomp {PS2RECOMP_COMMIT[:7]} (see logs\\setup.log)')
    write_record()
    say('  deps\\PS2Recomp: ready')


# =================================================================================================
# builds (3, 5, 6, 7)
# =================================================================================================

class Ctx:
    def __init__(self):
        self.tc = None
        self.patched = False          # the patch was (re)applied in this run
        self.runner_changed = False   # this run added or removed runner files
        self.times = []

    def toolchain(self):
        if self.tc is None:
            say('  finding the compiler ...')
            self.tc = toolchain.find()
            if self.tc is None:
                raise Stop('no compiler to build with (see above)')
        return self.tc


DOWNLOAD_ERRORS = re.compile(r'(failed to clone|unable to access|could not resolve|connection|timed out|early eof|'
                             r'rpc failed|remote end hung up|ssl|tls|failed to download|couldn\'t connect)', re.I)


def cmake_exe():
    c = toolchain.pip_tool('cmake')
    if not c:
        raise Stop('CMake is missing: run SETUP.bat (it installs it into .venv)')
    return c


def runner_set():
    try:
        names = sorted(n for n in os.listdir(RUNNER) if n.endswith('.cpp'))
    except OSError:
        names = []
    return hashlib.sha256('\n'.join(names).encode()).hexdigest()


def configure(ctx, src, bdir, defs):
    """First configure of a build folder the setup makes (FetchContent downloads: retried), or a re-configure of
    an existing one with its own cache."""
    foreign = toolchain.foreign_cache(bdir)
    for n in range(1, 4):
        if foreign:
            rc = toolchain.configure_foreign(cmake_exe(), src, bdir)
        else:
            rc = ctx.toolchain().configure(src, bdir, defs)
        if not rc:
            break
        tail = read_text(os.path.join(LOGS, 'setup.log')) or ''
        if n == 3 or not DOWNLOAD_ERRORS.search(tail[-6000:]):
            raise Stop(f'configuring {rel(bdir)} failed (see the messages above and logs\\setup.log)')
        say(f'  a download during the configure step failed; trying again in {15 * n} s ...')
        time.sleep(15 * n)
    marker = os.path.join(bdir, toolchain.CONFIGURING)
    if os.path.isfile(marker):
        os.remove(marker)   # configured to the end
    if bdir == RUNTIME_BUILD:
        write_text(os.path.join(bdir, '.raidou_runner_set'), runner_set() + '\n')


def has_target(bdir, target):
    """Whether a configured build folder knows the target (Visual Studio: its project; Ninja: a build line)."""
    import glob
    if glob.glob(os.path.join(glob.escape(bdir), target + '.vcxproj')) or \
            glob.glob(os.path.join(glob.escape(bdir), '*', target + '.vcxproj')):
        return True
    for n in ('build.ninja', os.path.join('CMakeFiles', 'impl-Release.ninja'), 'build-Release.ninja'):
        t = read_text(os.path.join(bdir, n))
        if t and re.search(r'^build ' + re.escape(target) + r'\b', t, re.M):
            return True
    return False


def build(ctx, src, bdir, defs, targets, what):
    if toolchain.needs_configure(bdir) or \
            (not toolchain.foreign_cache(bdir) and ctx.toolchain().stale_cache(bdir, src)):
        configure(ctx, src, bdir, defs)
    if toolchain.foreign_cache(bdir):
        say(f'  ({rel(bdir)} is a build folder of your own: building it as it is configured)')
        rc = toolchain.build_foreign(cmake_exe(), bdir, targets, what=what)
    else:
        rc = ctx.toolchain().build(bdir, targets, what=what)
    if rc:
        raise Stop(f'building {", ".join(targets)} failed (see the messages above; everything is in logs\\setup.log)')


def tools_inputs():
    inc = os.path.join(INCLUDE)
    return ([os.path.join(PS2RECOMP, 'ps2xRecomp'), os.path.join(PS2RECOMP, 'CMakeLists.txt')] +
            [os.path.join(inc, *p.split('/')) for p in ('ps2_runtime_calls.h', 'ps2_call_list.h',
                                                        'runtime/ps2_address.h', 'runtime/ps2_memory.h')])


def runtime_inputs():
    return [os.path.join(PS2RECOMP, 'ps2xRuntime'), os.path.join(PS2RECOMP, 'ps2xIOP'),
            os.path.join(PS2RECOMP, 'CMakeLists.txt')]


RUNTIME_SKIP = [os.path.join(PS2RECOMP, 'ps2xRuntime', 'src', 'tools')]   # the emitter's own source
EMIT_SKIP = [RUNNER]                                                       # not linked into the emitter


def build_tools(ctx):
    stamp = os.path.join(TOOLS_BUILD, '.raidou_built')
    ok, why = built_state(RECOMP_EXE, stamp, tools_inputs())
    if ok and not ctx.patched:
        say(f'  {why}: OK')
        return
    fp = scan(tools_inputs())[0]
    say('  building ps2_recomp (a few minutes the first time) ...')
    build(ctx, PS2RECOMP, TOOLS_BUILD, TOOLS_DEFS, ['ps2_recomp'], 'building the recompiler')
    if not os.path.isfile(RECOMP_EXE):
        raise Stop(f'the build finished but {rel(RECOMP_EXE)} is not there')
    mark_built(RECOMP_EXE, stamp, fp)
    say(f'  {rel(RECOMP_EXE)}: built')


# =================================================================================================
# 4. recompiling
# =================================================================================================

LEGACY_COMMIT = 'e5636981a1c9de368f6b71e819c3dc188dfedbf4'   # the pin of the stamps written without a commit line


def stamp_ok(text, key):
    """A stamp ("<key>\\n<PS2Recomp commit>\\n") made from these inputs by this pin's recompiler / emitter."""
    parts = (text or '').split()
    return bool(parts) and parts[0] == key and (parts[1] if len(parts) > 1 else LEGACY_COMMIT) == PS2RECOMP_COMMIT


def stamp_text(key):
    return f'{key}\n{PS2RECOMP_COMMIT}\n'


def recomp_key():
    h = hashlib.sha256()
    with open(TOML, 'rb') as f:
        h.update(f.read())
    h.update(f'elf {ELF_CRC:08x}\npatch {patch_sha()}\n'.encode())
    return h.hexdigest()


def generated_names():
    try:
        return sorted(n for n in os.listdir(RECOMPILED) if n.endswith(('.cpp', '.h')) and
                      os.path.isfile(os.path.join(RECOMPILED, n)))
    except OSError:
        return []


def same_file(a, b):
    """b is a's hard link (sync_recompiled), or a copy with its size and time (a drive without hard links)."""
    try:
        if os.path.samefile(a, b):
            return True
        sa, sb = os.stat(a), os.stat(b)
        return sa.st_size == sb.st_size and sa.st_mtime_ns == sb.st_mtime_ns
    except OSError:
        return False


def sync_needed():
    names = generated_names()
    if not names:
        return False
    for n in names:
        dst = os.path.join(RUNNER if n.endswith('.cpp') else INCLUDE, n)
        if not same_file(os.path.join(RECOMPILED, n), dst):
            return True
    have = set(names)
    try:
        for n in os.listdir(RUNNER):
            if n.endswith('.cpp') and not n.startswith('zz_') and n not in have:
                return True
    except OSError:
        return True
    return False


def recomp_state():
    names = generated_names()
    stamp = read_text(RECOMP_STAMP)
    if not names:
        return 'missing', 'recompiled\\ is empty: the game code is recompiled from your disc (a few minutes)'
    if stamp_ok(stamp, recomp_key()):
        return 'done', f'recompiled\\: {len(names):,} files, made from this config, game and patch'
    if stamp:
        return 'changed', (f'recompiled\\: {len(names):,} files from an earlier config / patch / recompiler: recompiled into a '
                           f'temporary folder, only the files that differ are replaced')
    return 'unverified', (f'recompiled\\: {len(names):,} files, no setup stamp yet: recompiled into a temporary folder, '
                          f'only the files that differ are replaced (nothing rebuilds when they match)')


def recompile(ctx):
    state, why = recomp_state()
    if state == 'done':
        say(f'  {why}: OK')
    else:
        say('  ' + why)
        run_recompiler()
    changed = False
    if sync_needed():
        before = runner_set()
        say('  linking the recompiled code into PS2Recomp\'s runner (tools\\sync_recompiled.py) ...')
        r = subprocess.run([sys.executable, os.path.join(ROOT, 'tools', 'sync_recompiled.py')], cwd=ROOT,
                           capture_output=True, text=True)
        toolchain.log_write(r.stdout + r.stderr)
        if r.returncode:
            say((r.stdout + r.stderr).rstrip())
            raise Stop('tools\\sync_recompiled.py failed')
        say('  ' + r.stdout.strip().splitlines()[-1] if r.stdout.strip() else '  linked')
        changed = runner_set() != before
    dst = os.path.join(RUNNER, os.path.basename(OVERRIDE))
    if not same_bytes(OVERRIDE, dst):
        existed = os.path.isfile(dst)
        shutil.copyfile(OVERRIDE, dst)
        changed = changed or not existed
        say(f'  {rel(OVERRIDE)} -> the runner (it changed)')
    else:
        say(f'  {rel(OVERRIDE)}: in the runner, OK')
    ctx.runner_changed = ctx.runner_changed or changed


def run_recompiler():
    if not os.path.isfile(RECOMP_EXE):
        raise Stop(f'{rel(RECOMP_EXE)} is missing')
    text = read_text(TOML)
    tmp_rel = fwd(rel(RECOMP_TMP)) + '/'
    new, n = re.subn(r'^(\s*output\s*=\s*)"[^"]*"', lambda m: m.group(1) + '"' + tmp_rel + '"', text, count=1,
                     flags=re.M)
    if not n:
        raise Stop(f'{rel(TOML)} has no output = "..." line')
    shutil.rmtree(RECOMP_TMP, ignore_errors=True)
    os.makedirs(RECOMP_TMP)
    tmp_toml = RECOMP_TMP + '.toml'
    write_text(tmp_toml, new)
    say('  recompiling the game code (ps2_recomp; a few minutes) ...')
    try:
        rc = toolchain.run_quiet([RECOMP_EXE, fwd(rel(tmp_toml))], what='recompiling', cwd=ROOT)
    finally:
        if os.path.isfile(tmp_toml):
            os.remove(tmp_toml)
    if rc:
        raise Stop('ps2_recomp failed (see the messages above and logs\\setup.log)')
    made = sorted(n for n in os.listdir(RECOMP_TMP) if n.endswith(('.cpp', '.h')))
    if 'register_functions.cpp' not in made or len(made) < 100:
        raise Stop(f'ps2_recomp finished but wrote only {len(made)} files')
    os.makedirs(RECOMPILED, exist_ok=True)
    replaced = same = 0
    for n in made:
        src, dst = os.path.join(RECOMP_TMP, n), os.path.join(RECOMPILED, n)
        if same_bytes(src, dst):
            os.remove(src)
            same += 1
        else:
            os.replace(src, dst)   # a new file: the runner's old hard link keeps the old text until the sync
            replaced += 1
    gone = 0
    keep = set(made)
    for n in generated_names():
        if n not in keep:
            os.remove(os.path.join(RECOMPILED, n))
            gone += 1
    shutil.rmtree(RECOMP_TMP, ignore_errors=True)
    write_text(RECOMP_STAMP, stamp_text(recomp_key()))
    say(f'  recompiled\\: {len(made):,} files: {same:,} unchanged, {replaced:,} new or changed, {gone:,} removed')


# =================================================================================================
# 5. VU1 code
# =================================================================================================

def vu1_entries():
    out = []
    for p in sorted(os.listdir(os.path.join(ROOT, 'config'))):
        m = re.fullmatch(r'vu1c_entries_([0-9a-f]{16})\.txt', p)
        if m:
            out.append((m.group(1), os.path.join(ROOT, 'config', p)))
    return out


def vu1_key(entries):
    h = hashlib.sha256()
    with open(entries, 'rb') as f:
        h.update(f.read())
    h.update(f'elf {ELF_CRC:08x}\npatch {patch_sha()}\n'.encode())
    return h.hexdigest()


def vu1_files(folder, code_hash):
    try:
        return sorted(n for n in os.listdir(folder) if n.startswith(f'zz_vu1c_{code_hash}') and
                      n.endswith(('.h', '.cpp')))
    except OSError:
        return []


def vu1_state(code_hash, entries):
    have = vu1_files(RUNNER, code_hash)
    stamp = read_text(os.path.join(RUNNER, f'.raidou_vu1_{code_hash}'))
    if f'zz_vu1c_{code_hash}.h' not in have or f'zz_vu1c_{code_hash}.cpp' not in have:
        return 'missing', f'no VU1 code {code_hash} in the runner yet: ps2_vu1_emit writes it'
    if stamp_ok(stamp, vu1_key(entries)):
        return 'done', f'VU1 code {code_hash}: {len(have)} files in the runner, made from this game and patch'
    return 'unverified', (f'VU1 code {code_hash}: {len(have)} files in the runner, ' +
                          ('from an earlier patch or emitter' if stamp else 'no setup stamp yet') +
                          ': ps2_vu1_emit writes them again, only the files that differ are copied')


def ensure_runtime_configured(ctx):
    """Configure build/runtime the first time; again when the runner's set of files changed since (it globs them)."""
    if toolchain.needs_configure(RUNTIME_BUILD):   # never configured, or a configure that did not finish
        say('  configuring build\\runtime (downloads raylib, imgui and rlImGui the first time) ...')
        configure(ctx, PS2RECOMP, RUNTIME_BUILD, RUNTIME_DEFS)
        return
    stored = read_text(os.path.join(RUNTIME_BUILD, '.raidou_runner_set'))
    if (stored and stored.strip() != runner_set()) or (not stored and ctx.runner_changed):
        say('  the runner\'s files changed: configuring build\\runtime again ...')
        configure(ctx, PS2RECOMP, RUNTIME_BUILD, RUNTIME_DEFS)


def make_vu1(ctx):
    entries = vu1_entries()
    if not entries:
        say('  no config\\vu1c_entries_<hash>.txt: skipped (the game runs field and battles on the VU1 interpreter)')
        return
    for code_hash, path in entries:
        state, why = vu1_state(code_hash, path)
        if state == 'done':
            say(f'  {why}: OK')
            continue
        say('  ' + why)
        try:
            emit_vu1(ctx, code_hash, path)
        except Stop as e:
            say(f'  {e}')
            say('  The game still builds and runs, but the field and battles run on the VU1 interpreter (about 30')
            say('  frames per second instead of 60). Please report this with logs\\setup.log.')


def emit_vu1(ctx, code_hash, entries):
    stamp = os.path.join(RUNTIME_BUILD, '.raidou_vu1emit_built')
    ok, why = built_state(EMIT_EXE, stamp, runtime_inputs(), EMIT_SKIP)
    if not ok or ctx.patched:
        ensure_runtime_configured(ctx)
        if toolchain.foreign_cache(RUNTIME_BUILD) and not has_target(RUNTIME_BUILD, EMIT_TARGET):
            say(f'  build\\runtime has no {EMIT_TARGET} target yet: configuring it again ...')
            configure(ctx, PS2RECOMP, RUNTIME_BUILD, RUNTIME_DEFS)
        fp = scan(runtime_inputs(), EMIT_SKIP)[0]
        say('  building ps2_vu1_emit (the runtime library without the game code) ...')
        build(ctx, PS2RECOMP, RUNTIME_BUILD, RUNTIME_DEFS, [EMIT_TARGET], 'building ps2_vu1_emit')
        if not os.path.isfile(EMIT_EXE):
            raise Stop(f'the build finished but {rel(EMIT_EXE)} is not there')
        mark_built(EMIT_EXE, stamp, fp)
    else:
        say(f'  {why}: OK')
    out = os.path.join(VU1_TMP, code_hash)
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    say('  writing the VU1 code from the game\'s microcode (ps2_vu1_emit) ...')
    # paths relative to the repo: the tool reads its arguments in the Windows code page
    rc = toolchain.run_quiet([EMIT_EXE, fwd(rel(ELF)), fwd(rel(entries)), fwd(rel(out))], what='ps2_vu1_emit',
                             cwd=ROOT)
    if rc:
        raise Stop('ps2_vu1_emit failed (see above)')
    made = vu1_files(out, code_hash)
    if f'zz_vu1c_{code_hash}.h' not in made or f'zz_vu1c_{code_hash}.cpp' not in made:
        raise Stop(f'ps2_vu1_emit finished but wrote no zz_vu1c_{code_hash}.h / .cpp')
    before = runner_set()
    copied = 0
    for n in made:
        dst = os.path.join(RUNNER, n)
        if not same_bytes(os.path.join(out, n), dst):
            shutil.copyfile(os.path.join(out, n), dst)
            copied += 1
    removed = 0
    for n in vu1_files(RUNNER, code_hash):
        if n not in made:
            os.remove(os.path.join(RUNNER, n))
            removed += 1
    shutil.rmtree(out, ignore_errors=True)
    write_text(os.path.join(RUNNER, f'.raidou_vu1_{code_hash}'), stamp_text(vu1_key(entries)))
    if runner_set() != before:
        ctx.runner_changed = True
    say(f'  VU1 code {code_hash}: {len(made)} files, {copied} new or changed, {removed} removed')


# =================================================================================================
# 6. the game, 7. the launcher
# =================================================================================================

def wait_game_closed():
    while is_running(GAME_EXE):
        say('  The game is running from this folder: it has to be closed before it can be rebuilt.')
        if toolchain.assume_yes() or ask('  Close the game, then press Enter (S = stop the setup): ').lower() == 's':
            raise Stop('the game is running (close it and run SETUP.bat again)')
    others = running_paths('ps2EntryRunner.exe')
    if others:
        say(f'  (another copy of the game is running, {others[0]}: the build will slow it down)')


def build_game(ctx):
    stamp = os.path.join(RUNTIME_BUILD, '.raidou_built')
    ok, why = built_state(GAME_EXE, stamp, runtime_inputs(), RUNTIME_SKIP)
    stored = read_text(os.path.join(RUNTIME_BUILD, '.raidou_runner_set'))
    if ok and not ctx.patched and not ctx.runner_changed and (not stored or stored.strip() == runner_set()):
        say(f'  {why}: OK')
        return
    wait_game_closed()
    ensure_runtime_configured(ctx)
    fp = scan(runtime_inputs(), RUNTIME_SKIP)[0]
    first = not os.path.isfile(GAME_EXE)
    say(f'  building the game with {toolchain.jobs()} parallel jobs: ' +
        ('about 15 to 40 minutes the first time, depending on the PC.' if first else
         'only what changed is compiled again.'))
    build(ctx, PS2RECOMP, RUNTIME_BUILD, RUNTIME_DEFS, ['ps2EntryRunner'], 'building the game')
    if not os.path.isfile(GAME_EXE):
        raise Stop(f'the build finished but {rel(GAME_EXE)} is not there')
    mark_built(GAME_EXE, stamp, fp)
    say(f'  {rel(GAME_EXE)}: built')


def launcher_state():
    ok, why = built_state(LAUNCHER_OUT, os.path.join(LAUNCHER_BUILD, '.raidou_built'),
                          [os.path.join(ROOT, 'launcher')])
    if not os.path.isfile(LAUNCHER_OUT) and os.path.isfile(LAUNCHER_EXE):
        ok, why = built_state(LAUNCHER_EXE, os.path.join(LAUNCHER_BUILD, '.raidou_built'),
                              [os.path.join(ROOT, 'launcher')])
        return ok, why
    if ok and not same_bytes(LAUNCHER_OUT, LAUNCHER_EXE):
        return False, 'RaidouLauncher.exe next to PLAY_RAIDOU.bat is not the one built: it is copied there'
    return ok, why


def build_launcher(ctx):
    ok, why = launcher_state()
    if ok:
        say(f'  {why}: OK')
        return
    stamp = os.path.join(LAUNCHER_BUILD, '.raidou_built')
    fp = scan([os.path.join(ROOT, 'launcher')])[0]
    if not built_state(LAUNCHER_OUT, stamp, [os.path.join(ROOT, 'launcher')])[0]:
        build(ctx, os.path.join(ROOT, 'launcher'), LAUNCHER_BUILD, [], ['RaidouLauncher'], 'building the launcher')
        if not os.path.isfile(LAUNCHER_OUT):
            raise Stop(f'the build finished but {rel(LAUNCHER_OUT)} is not there')
        mark_built(LAUNCHER_OUT, stamp, fp)
    if not same_bytes(LAUNCHER_OUT, LAUNCHER_EXE):   # the build copies it; an open launcher locks its exe
        try:
            shutil.copyfile(LAUNCHER_OUT, LAUNCHER_EXE)
        except OSError:
            say('  RaidouLauncher.exe is open, so the new one could not replace it: close the launcher and run')
            say('  SETUP.bat again (it only copies it then).')
            return
    say('  RaidouLauncher.exe: built')


# =================================================================================================
# 8. finishing
# =================================================================================================

def desktop_dir(create=True):
    t = os.environ.get('RAIDOU_TEST_DESKTOP')
    if t:
        if create:
            os.makedirs(t, exist_ok=True)
        return t
    if toolchain.assume_yes():
        return None
    try:
        import ctypes
        buf = ctypes.create_unicode_buffer(32768)
        if ctypes.windll.shell32.SHGetFolderPathW(None, 0x10, None, 0, buf) == 0:   # CSIDL_DESKTOPDIRECTORY
            return buf.value
    except (OSError, AttributeError, ValueError):
        pass
    return None


def make_shortcut(lnk):
    ps = ("$s = (New-Object -ComObject WScript.Shell).CreateShortcut($env:RAIDOU_LNK); "
          "$s.TargetPath = $env:RAIDOU_TARGET; $s.WorkingDirectory = $env:RAIDOU_ROOT; "
          "$s.IconLocation = $env:RAIDOU_TARGET + ',0'; "
          "$s.Description = 'Raidou Kuzunoha vs. the Soulless Army (PC port): the launcher'; $s.Save()")
    r = subprocess.run(['powershell', '-NoProfile', '-NonInteractive', '-Command', ps], capture_output=True, text=True,
                       env=dict(os.environ, RAIDOU_LNK=lnk, RAIDOU_TARGET=LAUNCHER_EXE, RAIDOU_ROOT=ROOT))
    toolchain.log_write(r.stdout + r.stderr)
    return r.returncode == 0 and os.path.isfile(lnk)


def shortcut_target(lnk):
    ps = ("[Console]::OutputEncoding = [Text.Encoding]::UTF8; "
          "[Console]::Out.Write((New-Object -ComObject WScript.Shell).CreateShortcut($env:RAIDOU_LNK).TargetPath)")
    try:
        r = subprocess.run(['powershell', '-NoProfile', '-NonInteractive', '-Command', ps], capture_output=True,
                           env=dict(os.environ, RAIDOU_LNK=lnk), timeout=60)
        return r.stdout.decode('utf-8', 'replace').strip()
    except (OSError, subprocess.SubprocessError):
        return ''


def finish():
    if not os.path.isfile(LAUNCHER_EXE):
        return
    desk = desktop_dir()
    if desk is None:
        say('  desktop shortcut: not offered in a RAIDOU_ASSUME_YES run (RAIDOU_TEST_DESKTOP=<folder> for one)')
    else:
        lnk = os.path.join(desk, SHORTCUT_NAME)
        target = shortcut_target(lnk) if os.path.isfile(lnk) else ''
        if os.path.isfile(lnk) and target and \
                os.path.normcase(os.path.abspath(target)) != os.path.normcase(LAUNCHER_EXE):
            say(f'  desktop shortcut: {lnk} points at another folder ({target}): pointing it here')
            say(f'  {lnk}: updated' if make_shortcut(lnk) else '  the shortcut could not be updated (see logs\\setup.log)')
        elif os.path.isfile(lnk):
            say(f'  desktop shortcut: {lnk} is there already')
        elif yes('  Put a "Raidou Kuzunoha" shortcut to the launcher on the desktop?'):
            say(f'  {lnk}: made' if make_shortcut(lnk) else '  the shortcut could not be made (see logs\\setup.log)')
    if toolchain.assume_yes():
        say('  the launcher is not started in a RAIDOU_ASSUME_YES run')
        return
    if is_running(LAUNCHER_EXE):
        say('  The launcher is open: PLAY is ready there.')
        return
    if yes('  Start the launcher now?'):
        try:
            subprocess.Popen([LAUNCHER_EXE], cwd=ROOT, close_fds=True,
                             creationflags=getattr(subprocess, 'DETACHED_PROCESS', 0))
        except OSError as e:
            if not toolchain.blocked(e, LAUNCHER_EXE):
                say(f'  could not start it: {e}')


def summary(ctx):
    say()
    say('All done.')
    say(f'  Play:      {LAUNCHER_EXE}  (or PLAY_RAIDOU.bat with the default options)')
    say(f'  The game:  {GAME_EXE}')
    say(f'  Saves:     {os.path.join(ROOT, "saves", "mc0")}   Logs: {LOGS}')
    say(f'  Game files from your disc: {GAME}  (never share them, or anything built from them)')
    say('  Updating: git pull (or unzip a newer copy over this folder), then run SETUP.bat again. Finished steps')
    say('  are skipped, a changed patch is applied again and only the code that changed is rebuilt.')
    if ctx.times:
        say('  Time per step: ' + ', '.join(f'{n} {mmss(t)}' for n, t in ctx.times))


# =================================================================================================
# disk space, --check, main
# =================================================================================================

def space_needed():
    """GB the remaining steps need (the spec: about 12 with the compilers to download, about 6 without)."""
    need = 0.0
    if not game_state()[0]:
        need += 3.0
    if not os.path.isdir(os.path.join(PS2RECOMP, '.git')):
        need += 0.3
    if not os.path.isfile(RECOMP_EXE):
        need += 0.8
    if not generated_names():
        need += 0.4
    if not os.path.isfile(GAME_EXE):
        need += 1.5
    if need >= 1.0 and os.name == 'nt':
        llvm, xwin = toolchain.downloads_needed()
        need += (1.5 if llvm else 0) + (4.5 if xwin else 0)
    return need


def check_space():
    need = space_needed()
    if need <= 0:
        return
    have = free_gb(ROOT)
    if have >= need:
        say(f'  disk: {have:.0f} GB free, the setup needs about {need:.0f} GB')
        return
    say(f'  Only {have:.1f} GB are free on this drive; the remaining steps need about {need:.0f} GB')
    say('  (game files, the recompiled code, the build and any compiler downloads).')
    if ask('  Continue anyway? [y/N] ').lower() not in ('y', 'yes'):
        raise Stop(f'not enough free disk space: free about {max(need - have, 1):.0f} GB on this drive and run '
                   f'SETUP.bat again')


def check_report():
    """--check: each step's state and what a run would do. Changes, downloads and builds nothing."""
    say(f'{TITLE} - setup check (nothing is changed, downloaded or built)')
    say(f'  folder: {ROOT}')
    rows = []
    ok, why = game_state()
    rows.append(('Disc image / game files', ok, why))
    try:
        state, detail = ps2recomp_state() if os.path.isfile(PATCH) else (None, None)
    except (Stop, RuntimeError) as e:
        state, detail = 'error', str(e)
    if state is None:
        rows.append(('PS2Recomp + patch', False, f'{rel(PATCH)} is missing'))
    elif state == 'error':
        rows.append(('PS2Recomp + patch', False, f'cannot tell: {detail}'))
    else:
        rec = read_record()
        txt = {'missing': 'not downloaded: a run downloads it (shallow) and applies the patch',
               'current': f'at {PS2RECOMP_COMMIT[:7]}, patch applied (git apply --check -R passes)',
               'old-patch': 'has the previous version of the patch: a run takes it out and applies the new one',
               'unpatched': f'at {PS2RECOMP_COMMIT[:7]} without the patch: a run applies it',
               'old-commit': f'at our earlier pin {str(detail)[:7]}: a run moves it to {PS2RECOMP_COMMIT[:7]}',
               'other-commit': f'at {str(detail)[:7]} (clean): a run asks to move it to {PS2RECOMP_COMMIT[:7]}',
               'local-changes': 'has local changes that are not the patch: a run STOPS and touches nothing'}[state]
        if state == 'current':
            txt += '; record ' + ('OK' if rec and rec[0] == patch_sha() and os.path.isfile(PATCH_COPY)
                                  else 'missing: a run writes deps\\.raidou_patch_sha256')
            if detail:
                txt += f'; {len(detail)} other local change(s) kept: {", ".join(detail[:5])}'
        elif state == 'local-changes' and detail:
            txt += ': ' + ', '.join(detail[:6]) + (' ...' if len(detail) > 6 else '')
        rows.append(('PS2Recomp + patch', state == 'current', txt))
    ok, why = built_state(RECOMP_EXE, os.path.join(TOOLS_BUILD, '.raidou_built'), tools_inputs())
    kind = ' (your own build folder: built as it is)' if toolchain.foreign_cache(TOOLS_BUILD) else ''
    rows.append(('Recompiler (ps2_recomp)', ok, why + kind))
    if os.path.isfile(TOML) and os.path.isfile(PATCH):
        state, why = recomp_state()
        extra = []
        extra.append('runner links: ' + ('a run syncs them' if sync_needed() else 'OK'))
        dst = os.path.join(RUNNER, os.path.basename(OVERRIDE))
        extra.append('override: ' + ('OK' if same_bytes(OVERRIDE, dst) else 'a run copies it'))
        rows.append(('Recompiled code', state in ('done', 'unverified'), why + '; ' + '; '.join(extra)))
    else:
        rows.append(('Recompiled code', False, f'{rel(TOML)} or the patch is missing'))
    ents = vu1_entries()
    if not ents:
        rows.append(('VU1 code', False, 'no config\\vu1c_entries_<hash>.txt (the step is skipped)'))
    for code_hash, path in ents:
        state, why = vu1_state(code_hash, path)
        ok_e, why_e = built_state(EMIT_EXE, os.path.join(RUNTIME_BUILD, '.raidou_vu1emit_built'), runtime_inputs(),
                                  EMIT_SKIP)
        has_t = has_target(RUNTIME_BUILD, EMIT_TARGET) if os.path.isdir(RUNTIME_BUILD) else False
        why += f'; emitter: {why_e}' + ('' if has_t or not os.path.isdir(RUNTIME_BUILD)
                                        else f'; build\\runtime has no {EMIT_TARGET} target yet (a run re-configures)')
        rows.append(('VU1 code', state in ('done', 'unverified'), why))
    ok, why = built_state(GAME_EXE, os.path.join(RUNTIME_BUILD, '.raidou_built'), runtime_inputs(), RUNTIME_SKIP)
    stored = read_text(os.path.join(RUNTIME_BUILD, '.raidou_runner_set'))
    if stored and stored.strip() != runner_set():
        ok, why = False, why + '; the runner\'s file set changed: a run configures and builds'
    kind = ' (your own build folder: built as it is)' if toolchain.foreign_cache(RUNTIME_BUILD) else ''
    if not ok and os.path.isfile(GAME_EXE):
        newer = newer_than(GAME_EXE, runtime_inputs(), RUNTIME_SKIP)
        if newer:
            why += ' (' + ', '.join(newer[:4]) + (' ...' if len(newer) > 4 else '') + ')'
        why += ': a run builds; the build tool compiles only what changed'
    rows.append(('Game (ps2EntryRunner)', ok, why + kind))
    ok, why = launcher_state()
    rows.append(('Launcher', ok, why))
    desk = desktop_dir(create=False)
    lnk = os.path.join(desk, SHORTCUT_NAME) if desk else None
    rows.append(('Desktop shortcut', True, (f'{lnk} is there' if lnk and os.path.isfile(lnk) else
                                            'not offered in a RAIDOU_ASSUME_YES run' if not desk else
                                            'a run offers one [Y/n]')))
    w = max(len(r[0]) for r in rows)
    for i, (name, ok, why) in enumerate(rows, 1):
        say(f'  {name.ljust(w)}  {"done " if ok else "TODO "} {why}')
    say(f'  {"Compiler".ljust(w)}  {"info "} {toolchain.describe()}')
    need = space_needed()
    say(f'  {"Disk".ljust(w)}  {"info "} {free_gb(ROOT):.0f} GB free; the remaining steps need about {need:.1f} GB')
    say(f'  {"Jobs".ljust(w)}  {"info "} {toolchain.jobs()} parallel compile jobs (RAIDOU_JOBS overrides)')
    if toolchain.smart_app_control_on():
        say(f'  {"Windows".ljust(w)}  {"STOP "} Smart App Control is on: a run stops before it downloads anything')
    if onedrive_folder():
        say(f'  {"Windows".ljust(w)}  {"info "} this folder is synced by OneDrive ({onedrive_folder()}): a run asks '
            f'first')
    return 0


def newer_than(out, roots, skip=()):
    t = os.stat(out).st_mtime_ns
    found = []
    for r in roots:
        if os.path.isfile(r):
            if os.stat(r).st_mtime_ns > t:
                found.append(rel(r))
            continue
        for d, dirs, files in os.walk(r):
            dirs[:] = [x for x in dirs if x != '.git' and
                       not any(os.path.normcase(os.path.join(d, x)) == os.path.normcase(s) for s in skip)]
            for f in files:
                p = os.path.join(d, f)
                try:
                    if not f.startswith('.raidou_') and os.stat(p).st_mtime_ns > t:
                        found.append(rel(p))
                except OSError:
                    pass
    return sorted(found)


def open_log():
    os.makedirs(LOGS, exist_ok=True)
    p = os.path.join(LOGS, 'setup.log')
    if os.path.isfile(p):
        try:
            os.replace(p, os.path.join(LOGS, 'setup_prev.log'))
        except OSError:
            pass
    toolchain.LOG = open(p, 'w', encoding='utf-8', errors='replace')
    toolchain.log_write(f'{TITLE} setup, {time.strftime("%Y-%m-%d %H:%M:%S")}, {ROOT}\n'
                        f'python {sys.version.split()[0]} ({sys.executable}), args {sys.argv[1:]}\n'
                        f'switches: ' + ', '.join(f'{k}={v}' for k, v in sorted(os.environ.items())
                                                  if k.startswith('RAIDOU_')) + '\n')


LOCK = None   # logs/setup.lock, held for the whole run


def take_lock():
    """One setup at a time in this folder (a second SETUP.bat, or the launcher's button pressed twice)."""
    global LOCK
    if os.name != 'nt':
        return True
    import msvcrt
    os.makedirs(LOGS, exist_ok=True)
    fd = os.open(os.path.join(LOGS, 'setup.lock'), os.O_RDWR | os.O_CREAT)
    try:
        os.lseek(fd, 0, 0)
        msvcrt.locking(fd, msvcrt.LK_NBLCK, 1)
    except OSError:
        os.close(fd)
        return False
    LOCK = fd
    return True


def onedrive_folder():
    """The OneDrive folder this repo is in (Windows backs up Desktop and Documents there), or None."""
    r = os.path.normcase(os.path.abspath(ROOT))
    for k in ('OneDrive', 'OneDriveConsumer', 'OneDriveCommercial'):
        v = os.environ.get(k)
        if v:
            d = os.path.normcase(os.path.abspath(v)).rstrip('\\')
            if r == d or r.startswith(d + '\\'):
                return v
    return None


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    flags = {a for a in sys.argv[1:] if a.startswith('--')}
    if '--check' in flags:
        return check_report()
    bad = flags - {'--check'}
    if bad:
        print(f'unknown option {sorted(bad)[0]}\n' + __doc__.split('usage:')[1].split('Test switches')[0])
        return 2
    if not take_lock():
        print('SETUP.bat is already running in another window for this folder: wait for it to finish (or close it)')
        print('and run SETUP.bat again if needed.')
        return 3
    netcert.install()   # HTTPS on a fresh Windows: let Windows fetch missing root certificates
    toolchain.no_quickedit()
    open_log()
    say(f'{TITLE} - setup')
    say(f'  folder: {ROOT}')
    if len(ROOT) > 100:   # the deepest object file: about 140 characters below the folder; CMake's limit is 250
        say(f'  This folder\'s path is long ({len(ROOT)} characters); Windows limits paths to 260 and the build')
        say('  makes deep folders. A short path such as C:\\Games\\Raidou-PS2 is safer.')
        if ask('  Continue here anyway? [y/N] ').lower() not in ('y', 'yes'):
            return 1
    od = onedrive_folder()
    if od:
        say(f'  This folder is synced by OneDrive ({od}): the game files from your disc and the build (about 5 GB,')
        say('  15,000 files) would be uploaded to your OneDrive, and OneDrive can lock files while the setup works')
        say('  on them. A folder outside OneDrive, such as C:\\Games\\Raidou-PS2, is better: move this folder there')
        say('  and run SETUP.bat again.')
        if ask('  Continue here anyway? [y/N] ').lower() not in ('y', 'yes'):
            return 1
    if toolchain.smart_app_control_on():
        say('  Smart App Control is on, so Windows would block the tools the setup builds and the game itself.')
        toolchain.sac_help()
        say('  (Nothing was downloaded or changed.)')
        return 1
    ctx = Ctx()
    # SETUP.bat passes the first argument's full path too (it was relative to the folder SETUP.bat started in)
    iso_arg = os.environ.get('RAIDOU_ISO_ARG') or (args[0] if args else None)
    steps = [
        ('Your disc image -> the game files (game\\)', lambda: get_game(iso_arg)),
        ('PS2Recomp (recompiler + runtime, pinned version + this repo\'s patch)', lambda: get_ps2recomp(ctx)),
        ('The recompiler (ps2_recomp)', lambda: build_tools(ctx)),
        ('Recompiling the game\'s code from your disc (recompiled\\)', lambda: recompile(ctx)),
        ('The VU1 microcode -> C++ (60 fps in the field and in battles)', lambda: make_vu1(ctx)),
        ('The game (ps2EntryRunner.exe)', lambda: build_game(ctx)),
        ('The launcher (RaidouLauncher.exe)', lambda: build_launcher(ctx)),
        ('Finishing', finish),
    ]
    t_all = time.time()
    try:
        check_space()
        for n, (text, fn) in enumerate(steps, 1):
            step(n, text)
            t0 = time.time()
            fn()
            ctx.times.append((n, time.time() - t0))
            toolchain.log_write(f'  (step {n}: {mmss(time.time() - t0)})\n')
    except Stop as e:
        say()
        say(f'  {e}')
        return 1
    except (RuntimeError, OSError) as e:
        toolchain.log_write(traceback.format_exc())
        say()
        say(f'  {e}')
        if getattr(e, 'winerror', None) in (5, 32):
            say('  A file was in use or locked (OneDrive, an antivirus scan or an open program?): run SETUP.bat')
            say('  again; it continues where it stopped.')
        return 1
    except KeyboardInterrupt:
        say('\n  stopped (run SETUP.bat again to continue where it stopped)')
        return 1
    except Exception:   # a bug in the setup itself: the details go to the log
        toolchain.log_write(traceback.format_exc())
        say()
        say('  The setup ran into an unexpected error (details in logs\\setup.log; please report it):')
        say('  ' + traceback.format_exc().strip().splitlines()[-1])
        return 1
    summary(ctx)
    toolchain.log_write(f'total {mmss(time.time() - t_all)}\n')
    return 0


if __name__ == '__main__':
    sys.exit(main())
