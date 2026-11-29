"""The C/C++ compiler for the recompiler, the game and the launcher (Windows).

Uses, in this order:
  - clang-cl + lld-link from an installed LLVM 20 or newer (LLVM_DIR, deps/llvm, C:\\Program Files\\LLVM,
    Visual Studio's own Clang component; never older than what the C++ library accepts, read from its
    yvals_core.h), else a portable LLVM downloaded into deps/llvm;
  - the Windows SDK and C++ libraries from Visual Studio 2022 / 2026 (or their Build Tools) when installed, else
    Microsoft's C runtime + Windows SDK fetched by xwin into deps/xwin (Microsoft's license applies; the setup
    names it and asks you to accept it).
Everything is linked with the static C runtime (no Visual C++ redistributable needed to play). CMake and Ninja come
from the Python environment SETUP.bat makes; the builds use Ninja Multi-Config, so the programs land in
<build folder>/<project>/Release/ as with Visual Studio.

A build folder that already has a CMakeCache.txt the setup did not make (a developer's Visual Studio build) is used
as it is: built with "cmake --build <dir> --config Release", never configured with another generator.

Test switches: RAIDOU_TEST_NO_VS=1 / RAIDOU_TEST_NO_LLVM=1 act as if Visual Studio / LLVM were not installed,
RAIDOU_ASSUME_YES=1 answers every [Y/n] question with its default (and accepts the xwin license: unattended tests
only), RAIDOU_BUILD_VERBOSE=1 shows the compilers' output, RAIDOU_JOBS=<n> sets the parallel compile jobs.
"""
import glob
import hashlib
import os
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import threading
import time
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE = '.exe' if os.name == 'nt' else ''
MIN_CLANG = 20   # VS 2026's C++ library (14.51) needs Clang 20; VS 2022 17.13+ needs 18 or 19
LLVM_VERSION = '23.1.4'
LLVM_URL = ('https://github.com/llvm/llvm-project/releases/download/llvmorg-{v}/'
            'clang+llvm-{v}-x86_64-pc-windows-msvc.tar.zst')
LLVM_SHA256 = '1a3f2f998e230b5791cc4e2bfe11a1f7c07fe42c96ff44f227c9db0bedfaf091'
LLVM_TOOLS = ('clang', 'clang-cl', 'lld-link', 'llvm-lib', 'llvm-rc', 'llvm-mt')
XWIN_DIR = os.path.join(ROOT, 'deps', 'xwin')
XWIN_DONE = os.path.join(XWIN_DIR, '.raidou_done')
XWIN_VERSION = '0.10.0'
XWIN_URL = 'https://github.com/Jake-Shadle/xwin/releases/download/{v}/xwin-{v}-x86_64-pc-windows-msvc.tar.gz'
XWIN_LICENSE = 'https://go.microsoft.com/fwlink/?LinkId=2086102'
VCREDIST_URL = 'https://aka.ms/vs/17/release/vc_redist.x64.exe'
BLOCKED_WINERRORS = (4551, 1260)   # application control policy (Smart App Control / WDAC), group policy

LOG = None   # the setup log (logs/setup.log), opened by setup.py: everything said and every tool's output


def log_write(text):
    if LOG:
        try:
            LOG.write(text)
            LOG.flush()
        except (OSError, ValueError):
            pass


def say(msg=''):
    print(msg, flush=True)
    log_write(msg + '\n')


def assume_yes():
    return os.environ.get('RAIDOU_ASSUME_YES') == '1'


def ask(prompt):
    if assume_yes() and ('[Y/n]' in prompt or '[y/N]' in prompt):
        say(prompt + '(default: RAIDOU_ASSUME_YES)')
        return ''
    try:
        a = input(prompt).strip()
    except EOFError:
        a = ''
    log_write(prompt + a + '\n')
    return a


def yes(prompt):
    """[Y/n]: anything but n / no is yes."""
    return ask(prompt + ' [Y/n] ').lower() not in ('n', 'no')


def fwd(p):
    return p.replace('\\', '/')


def git_longpaths(env):
    """env plus core.longpaths=true for every git started with it (git 2.31+ reads GIT_CONFIG_COUNT). The projects
    CMake fetches have deep files (toml11's doctest: 185 characters below build\\): without it a clone fails in
    any folder whose path is longer than about 70 characters ("Filename too long")."""
    env = dict(env)
    c = env.get('GIT_CONFIG_COUNT') or ''
    n = int(c) if c.isdigit() else 0
    env[f'GIT_CONFIG_KEY_{n}'] = 'core.longpaths'
    env[f'GIT_CONFIG_VALUE_{n}'] = 'true'
    # A repo folder owned by another account (an external / NTFS drive from another PC, a Windows Sandbox mapped
    # folder): git 2.35.2+ then refuses every repository in it ("not in a git directory", "dubious ownership").
    # Only for the git processes this setup starts; nothing is written to the person's git config.
    env[f'GIT_CONFIG_KEY_{n + 1}'] = 'safe.directory'
    env[f'GIT_CONFIG_VALUE_{n + 1}'] = '*'
    env['GIT_CONFIG_COUNT'] = str(n + 2)
    return env


def no_quickedit():
    """With QuickEdit on (the Windows default) one stray click in the console pauses the setup until a key
    is pressed. Turn it off for this window only."""
    if os.name != 'nt':
        return
    try:
        import ctypes
        k = ctypes.windll.kernel32
        h = k.GetStdHandle(-10)
        mode = ctypes.c_uint32()
        if h and k.GetConsoleMode(h, ctypes.byref(mode)):
            k.SetConsoleMode(h, (mode.value & ~0x40) | 0x80)
    except (OSError, AttributeError, ValueError):
        pass


def sac_help():
    say('  Smart App Control (or another app control policy) does not let unsigned programs run, and this port is')
    say('  built on your PC, so its tools and the game are unsigned. Turn it off in Windows Security -> App &')
    say('  browser control -> Smart App Control, then run the setup again.')


def blocked(e, what):
    if getattr(e, 'winerror', None) not in BLOCKED_WINERRORS:
        return False
    say(f'  Windows blocked {what}.')
    sac_help()
    return True


def smart_app_control_on():
    """True when Smart App Control is on (enforcing): VerifiedAndReputablePolicyState = 1. 2 is its evaluation
    mode, which blocks nothing; 0 is off."""
    if os.name != 'nt':
        return False
    try:
        import winreg
        with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r'SYSTEM\CurrentControlSet\Control\CI\Policy') as k:
            return winreg.QueryValueEx(k, 'VerifiedAndReputablePolicyState')[0] == 1
    except (OSError, ImportError):
        return False


def ram_gb():
    try:
        import ctypes

        class MS(ctypes.Structure):
            _fields_ = [('len', ctypes.c_uint32), ('load', ctypes.c_uint32), ('total', ctypes.c_uint64),
                        ('avail', ctypes.c_uint64), ('tpf', ctypes.c_uint64), ('apf', ctypes.c_uint64),
                        ('tv', ctypes.c_uint64), ('av', ctypes.c_uint64), ('ave', ctypes.c_uint64)]
        m = MS()
        m.len = ctypes.sizeof(MS)
        if ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(m)):
            return m.total / 2 ** 30
    except (OSError, AttributeError, ValueError):
        pass
    return 8.0


def jobs():
    """Parallel compile jobs: at most 12, one per CPU thread, one per 2 GB of RAM (RAIDOU_JOBS overrides)."""
    v = os.environ.get('RAIDOU_JOBS', '')
    if v.isdigit() and int(v) > 0:
        return int(v)
    return max(1, min(12, os.cpu_count() or 1, int(ram_gb() // 2)))


# --- finding things ------------------------------------------------------------------------------

def find_vs():
    if os.environ.get('RAIDOU_TEST_NO_VS') == '1':
        return None, None
    pf86 = os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)')
    vswhere = os.path.join(pf86, 'Microsoft Visual Studio', 'Installer', 'vswhere.exe')
    if os.path.isfile(vswhere):
        try:
            r = subprocess.run([vswhere, '-latest', '-products', '*', '-requires',
                                'Microsoft.VisualStudio.Component.VC.Tools.x86.x64', '-property', 'installationPath'],
                               capture_output=True, text=True)
        except OSError:
            return None, None
        for line in r.stdout.splitlines():
            bat = os.path.join(line.strip(), 'VC', 'Auxiliary', 'Build', 'vcvars64.bat')
            if os.path.isfile(bat):
                return line.strip(), bat
    return None, None


def clang_version(bindir):
    try:
        out = subprocess.run([os.path.join(bindir, 'clang-cl' + EXE), '--version'], capture_output=True,
                             text=True).stdout
    except OSError as e:
        if blocked(e, os.path.join(bindir, 'clang-cl' + EXE)):
            sys.exit(1)
        return 0, ''
    m = re.search(r'version (\d+)\.', out)
    return (int(m.group(1)) if m else 0), (out.splitlines()[0] if out else '')


def stl_min_clang(vc_include):
    """The oldest Clang the Microsoft C++ library in vc_include accepts (its "#if __clang_major__ < N" before the
    STL1000 error in yvals_core.h), at least MIN_CLANG."""
    t = ''
    try:
        with open(os.path.join(vc_include, 'yvals_core.h'), errors='replace') as f:
            t = f.read()
    except OSError:
        pass
    return max([MIN_CLANG] + [int(n) for n in re.findall(r'__clang_major__\s*<\s*(\d+)', t)])


def vs_stl_include(vs_path):
    """Visual Studio's default MSVC include folder (the one vcvars64.bat picks), or None."""
    if not vs_path:
        return None
    base = os.path.join(vs_path, 'VC', 'Tools', 'MSVC')
    ver = None
    try:
        with open(os.path.join(vs_path, 'VC', 'Auxiliary', 'Build', 'Microsoft.VCToolsVersion.default.txt')) as f:
            ver = f.read().strip()
    except OSError:
        pass
    if not ver or not os.path.isdir(os.path.join(base, ver)):
        found = sorted(glob.glob(os.path.join(base, '*')),
                       key=lambda p: [int(x) for x in re.findall(r'\d+', os.path.basename(p))])
        ver = os.path.basename(found[-1]) if found else None
    return os.path.join(base, ver, 'include') if ver else None


def clang_needed(vs_path, vcvars):
    """The oldest Clang the C++ library of the build accepts (Visual Studio's, else xwin's once it is fetched)."""
    if vcvars:
        inc = vs_stl_include(vs_path)
        if inc:
            return stl_min_clang(inc)
    if os.path.isfile(XWIN_DONE):
        return stl_min_clang(xwin_paths(XWIN_DIR)[0][0])
    return MIN_CLANG


TOO_OLD = []   # [(version, bin folder)]: the newest LLVM the last find_llvm skipped as too old


def find_llvm(vs_path, need=MIN_CLANG):
    cands = glob.glob(os.path.join(ROOT, 'deps', 'llvm', '*', 'bin'))
    if os.environ.get('RAIDOU_TEST_NO_LLVM') != '1':
        if os.environ.get('LLVM_DIR'):
            cands += [os.environ['LLVM_DIR'], os.path.join(os.environ['LLVM_DIR'], 'bin')]
        cands.append(os.path.join(os.environ.get('ProgramFiles', r'C:\Program Files'), 'LLVM', 'bin'))
        if vs_path:
            cands.append(os.path.join(vs_path, 'VC', 'Tools', 'Llvm', 'x64', 'bin'))
        w = shutil.which('clang-cl')
        if w:
            cands.append(os.path.dirname(w))
    best = None
    TOO_OLD[:] = []
    for c in cands:
        if all(os.path.isfile(os.path.join(c, t + EXE)) for t in ('clang', 'clang-cl', 'lld-link', 'llvm-lib')):
            v, text = clang_version(c)
            if v >= need and (best is None or v > best[0]):
                best = (v, c, text)
            elif 0 < v < need and (not TOO_OLD or v > TOO_OLD[0][0]):
                TOO_OLD[:] = [(v, c)]
    return best


def pip_tool(name):
    try:
        if name == 'cmake':
            import cmake
            p = os.path.join(cmake.CMAKE_BIN_DIR, 'cmake' + EXE)
        else:
            import ninja
            p = os.path.join(ninja.BIN_DIR, 'ninja' + EXE)
        if os.path.isfile(p):
            return p
    except (ImportError, AttributeError):
        pass
    return shutil.which(name, path=os.path.dirname(sys.executable)) or shutil.which(name)


def downloads_needed():
    """What the compiler step would download (for the disk space estimate): (llvm, xwin)."""
    vs_path, vcvars = find_vs()
    return (find_llvm(vs_path, clang_needed(vs_path, vcvars)) is None,
            vcvars is None and not os.path.isfile(XWIN_DONE))


# --- downloads -----------------------------------------------------------------------------------

def download_llvm():
    """LLVM's own Windows release (.tar.zst, pinned sha256); only the tools the build uses and clang's
    headers are unpacked (~250 MB), into deps/llvm/<release folder>."""
    try:
        import zstandard
    except ImportError:
        say('  the zstandard package is missing: run SETUP.bat (it installs it).')
        return False
    url = LLVM_URL.format(v=LLVM_VERSION)
    say(f'  downloading LLVM {LLVM_VERSION} (open source, 280 MB): {url}')
    os.makedirs(os.path.join(ROOT, 'deps'), exist_ok=True)
    part = os.path.join(ROOT, 'deps', 'llvm.tar.zst.part')
    for attempt in range(1, 4):
        h = hashlib.sha256()
        try:
            with urllib.request.urlopen(url, timeout=120) as r, open(part, 'wb') as f:
                for b in iter(lambda: r.read(1 << 20), b''):
                    h.update(b)
                    f.write(b)
            break
        except OSError as e:
            say(f'  download failed: {e}')
            if attempt == 3:
                if os.path.isfile(part):
                    os.remove(part)
                return False
            say(f'  trying again in {15 * attempt} s ...')
            time.sleep(15 * attempt)
    if h.hexdigest() != LLVM_SHA256:
        os.remove(part)
        say('  the LLVM download does not match its checksum; not using it')
        return False
    say('  unpacking clang, clang-cl, lld-link, llvm-lib, llvm-rc, llvm-mt and clang\'s headers ...')
    final = os.path.join(ROOT, 'deps', 'llvm')
    dest = final + '.part'
    shutil.rmtree(dest, ignore_errors=True)
    want = {f'bin/{t}.exe' for t in LLVM_TOOLS}
    try:
        with open(part, 'rb') as f:
            rd = zstandard.ZstdDecompressor(max_window_size=2 ** 31).stream_reader(f)
            with tarfile.open(fileobj=rd, mode='r|') as t:
                for m in t:
                    parts = m.name.replace('\\', '/').split('/')
                    if len(parts) < 2 or '..' in parts or m.name.startswith(('/', '\\')):
                        continue
                    rel = '/'.join(parts[1:])
                    if not (rel in want or rel.startswith('lib/clang/') or rel == 'LICENSE.TXT'):
                        continue
                    if '/finclude/' in rel:
                        continue
                    out = os.path.join(dest, *parts)
                    if m.isdir():
                        os.makedirs(out, exist_ok=True)
                    elif m.isfile():
                        os.makedirs(os.path.dirname(out), exist_ok=True)
                        with t.extractfile(m) as src, open(out, 'wb') as dst:
                            shutil.copyfileobj(src, dst, 1 << 20)
    except (OSError, tarfile.TarError, zstandard.ZstdError) as e:
        say(f'  unpacking LLVM failed: {e}')
        if isinstance(e, FileNotFoundError) and len(ROOT) > 90:
            say(f'  The folder path is long ({len(ROOT)} characters) and Windows limits paths to 260: move the')
            say('  folder somewhere short, such as C:\\Games\\Raidou-PS2, and run the setup again.')
        return False
    finally:
        if os.path.isfile(part):
            os.remove(part)
    shutil.rmtree(final, ignore_errors=True)
    os.replace(dest, final)
    return True


def vc_runtime_ok():
    """xwin.exe needs Microsoft's Visual C++ runtime, which most PCs have (the game itself does not)."""
    sysdir = os.path.join(os.environ.get('SystemRoot', r'C:\Windows'), 'System32')
    if all(os.path.isfile(os.path.join(sysdir, d)) for d in ('vcruntime140.dll', 'vcruntime140_1.dll', 'msvcp140.dll')):
        return True
    say('  The Microsoft Visual C++ runtime is not installed on this PC (xwin needs it).')
    if ask('  Install it now (Microsoft\'s own installer, about 25 MB; Windows asks for permission)? [Y/n] ').lower() \
            in ('n', 'no'):
        say(f'  Install it from {VCREDIST_URL} and run the setup again.')
        return False
    try:
        if shutil.which('winget') and subprocess.run(
                ['winget', 'install', '-e', '--id', 'Microsoft.VCRedist.2015+.x64', '--accept-package-agreements',
                 '--accept-source-agreements']).returncode == 0:
            return True
    except OSError:
        pass
    exe = os.path.join(tempfile.gettempdir(), 'vc_redist.x64.exe')
    try:
        with urllib.request.urlopen(VCREDIST_URL, timeout=300) as r, open(exe, 'wb') as f:
            shutil.copyfileobj(r, f, 1 << 20)
    except OSError as e:
        say(f'  download failed ({e}); install it from {VCREDIST_URL} and run the setup again.')
        return False
    # only run it when Microsoft signed it
    sig = subprocess.run(['powershell', '-NoProfile', '-Command',
                          "$s = Get-AuthenticodeSignature -LiteralPath $env:RAIDOU_REDIST; "
                          "if ($s.Status -eq 'Valid' -and $s.SignerCertificate.Subject -like '*O=Microsoft Corporation*') "
                          "{ exit 0 } else { exit 1 }"], env=dict(os.environ, RAIDOU_REDIST=exe))
    if sig.returncode:
        say(f'  the download is not signed by Microsoft; install it from {VCREDIST_URL} by hand.')
        return False
    try:
        rc = subprocess.run([exe, '/install', '/passive', '/norestart']).returncode
    except OSError as e:
        rc = getattr(e, 'winerror', None) or -1
    if rc in (0, 1638, 3010):
        return True
    say(f'  The Visual C++ runtime installer did not finish (code {rc}: cancelled, or it needs an administrator).')
    say(f'  Install {VCREDIST_URL} as an administrator and run the setup again, or install Visual Studio 2022 /')
    say('  2026 Build Tools (the "Desktop development with C++" workload): the setup then uses those instead.')
    return False


def xwin_sdk():
    """Microsoft's C runtime + Windows SDK in deps/xwin, fetched once by xwin (~1 GB download)."""
    if os.path.isfile(XWIN_DONE):
        return XWIN_DIR
    say('  Visual Studio is not installed, so the game is built against Microsoft\'s C runtime and Windows SDK')
    say('  fetched on their own. They are not part of this repo: xwin (an open-source tool) downloads them from')
    say(f'  Microsoft to this PC, once. Microsoft allows that under its license: {XWIN_LICENSE}')
    if os.environ.get('XWIN_ACCEPT_LICENSE') != 'true' and \
            not yes('  Do you accept Microsoft\'s license (the link above)?'):
        say('  Without it the setup needs Visual Studio 2022 / 2026 Build Tools (free; the "Desktop development with')
        say('  C++" workload): install them and run SETUP.bat again, it then uses them automatically.')
        return None
    if not vc_runtime_ok():
        return None
    xwin = os.path.join(ROOT, 'deps', 'xwin-bin', 'xwin' + EXE)
    if not os.path.isfile(xwin):
        url = XWIN_URL.format(v=XWIN_VERSION)
        say(f'  downloading xwin {XWIN_VERSION} (open source, ~3 MB): {url}')
        data = want = None
        for attempt in range(1, 4):
            try:
                data = urllib.request.urlopen(url, timeout=120).read()
                want = urllib.request.urlopen(url + '.sha256', timeout=60).read().decode().split()[0].lower()
                break
            except OSError as e:
                say(f'  download failed: {e}')
                if attempt == 3:
                    return None
                time.sleep(15 * attempt)
        if hashlib.sha256(data).hexdigest() != want:
            say('  xwin download does not match its sha256; not using it')
            return None
        os.makedirs(os.path.dirname(xwin), exist_ok=True)
        fd, tgz = tempfile.mkstemp(suffix='.tar.gz')
        with os.fdopen(fd, 'wb') as f:
            f.write(data)
        try:
            with tarfile.open(tgz) as t:
                m = next(m for m in t.getmembers() if m.isfile() and os.path.basename(m.name) == 'xwin' + EXE)
                with t.extractfile(m) as src, open(xwin, 'wb') as dst:
                    shutil.copyfileobj(src, dst)
        finally:
            os.remove(tgz)
    cache = os.path.join(ROOT, 'deps', 'xwin-cache')
    cmd = [xwin, '--cache-dir', cache, '--arch', 'x86_64', '--variant', 'desktop', '--http-retry', '3',
           '--accept-license']   # accepted above
    cmd += ['splat', '--output', XWIN_DIR, '--use-winsysroot-style', '--preserve-ms-arch-notation',
            '--disable-symlinks']
    shutil.rmtree(XWIN_DIR, ignore_errors=True)
    say('  > xwin splat (downloading the Microsoft CRT + SDK, a few minutes)')
    try:
        rc = subprocess.run(cmd).returncode
    except OSError as e:
        if not blocked(e, xwin):
            say(f'  could not run {xwin}: {e}')
        return None
    if rc:
        say('  xwin failed (see above); run the setup again to retry. Installing Visual Studio 2022 / 2026 Build Tools')
        say('  (the "Desktop development with C++" workload) is the other way: the setup then uses those instead.')
        return None
    shutil.rmtree(cache, ignore_errors=True)
    inc, lib, _ = xwin_paths(XWIN_DIR)
    missing = [p for p in inc + lib if not os.path.isdir(p)]
    if missing:
        say('  xwin output is missing ' + ', '.join(missing))
        return None
    with open(XWIN_DONE, 'w') as f:
        f.write(f'xwin {XWIN_VERSION}\n')
    return XWIN_DIR


def xwin_paths(sdk):
    def newest(pattern):
        found = sorted(glob.glob(os.path.join(sdk, *pattern)),
                       key=lambda p: [int(x) for x in re.findall(r'\d+', os.path.basename(p))])
        return found[-1] if found else os.path.join(sdk, *pattern).replace('*', '?')
    vc = newest(('VC', 'Tools', 'MSVC', '*'))
    inc_kit = newest(('Windows Kits', '10', 'Include', '*'))
    lib_kit = newest(('Windows Kits', '10', 'Lib', '*'))
    inc = [os.path.join(vc, 'include')] + [os.path.join(inc_kit, d) for d in ('ucrt', 'um', 'shared', 'winrt')]
    lib = [os.path.join(vc, 'lib', 'x64')] + [os.path.join(lib_kit, d, 'x64') for d in ('um', 'ucrt')]
    m = re.match(r'14\.(\d+)', os.path.basename(vc))
    return inc, lib, f'19.{m.group(1)}' if m else '19.40'


def vcvars_env(vcvars):
    """The environment vcvars64.bat sets up (INCLUDE, LIB, PATH to the Windows SDK tools)."""
    # cmd /u: "set" writes UTF-16, so a user name with an accent or umlaut comes through as it is (otherwise cmd
    # writes the console's OEM code page, which Python would decode as the ANSI one)
    try:
        r = subprocess.run(f'cmd /u /c ""{vcvars}" >nul && set"', capture_output=True, stdin=subprocess.DEVNULL)
    except OSError:
        return None
    env = {}
    for line in (r.stdout or b'').decode('utf-16-le', 'replace').splitlines():
        k, sep, v = line.partition('=')
        if sep:
            env[k] = v
    return env if 'INCLUDE' in env else None


# --- building ------------------------------------------------------------------------------------

def run_quiet(cmd, env=None, what='compiling', cwd=None):
    """One progress line (from Ninja's [n/N] lines) instead of the compilers' (harmless) warnings; errors are
    shown in full. Everything goes to the setup log. Returns the exit code."""
    log_write(f'\n> {" ".join(cmd)}\n')
    if os.environ.get('RAIDOU_BUILD_VERBOSE') == '1' and not LOG:
        return subprocess.run(cmd, env=env, cwd=cwd).returncode
    verbose = os.environ.get('RAIDOU_BUILD_VERBOSE') == '1'
    t0 = time.time()
    state = {'line': f'  {what} ...', 'shown': False}
    lock = threading.Lock()

    def show(final=False):
        el = int(time.time() - t0)
        text = f"{state['line']}  -  {el // 60}:{el % 60:02d}"
        sys.stdout.write('\r' + text.ljust(78) + ('\n' if final else ''))
        sys.stdout.flush()
        state['shown'] = not final

    def above(text):
        with lock:
            if state['shown']:
                sys.stdout.write('\r' + ' ' * 79 + '\r')
            sys.stdout.write(text.rstrip('\n') + '\n')
            show()

    done = threading.Event()

    def tick():
        while not done.wait(1.0):
            with lock:
                show()

    try:
        p = subprocess.Popen(cmd, env=env, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                             stdin=subprocess.DEVNULL)
    except OSError as e:
        if not blocked(e, cmd[0]):
            say(f'  could not run {cmd[0]}: {e}')
        return 1
    th = threading.Thread(target=tick, daemon=True)
    th.start()
    errors = 0
    loud = False
    sac = False
    tail = []
    for b in p.stdout:
        line = b.decode('utf-8', 'replace').rstrip('\r\n')
        log_write(line + '\n')
        if re.search(r'Application Control policy has blocked|WinError (?:4551|1260)', line, re.I):
            sac = True
        tail = (tail + [line])[-40:]
        m = re.match(r'\[(\d+)/(\d+)\]', line)
        if m:
            loud = False
            n, total = int(m.group(1)), int(m.group(2))
            with lock:
                state['line'] = f'  {what} {n}/{total} ({100 * n // max(total, 1)}%)'
                show()
            if verbose:
                above('  ' + line)
            continue
        if line.startswith(('FAILED:', 'ninja: error', 'CMake Error')):
            loud = True
        if verbose or loud or re.search(r'(?:^|[\s:)])(?:fatal )?error(?: [A-Z]+\d+)?:', line):
            errors += 1
            above('  ' + line)
    rc = p.wait()
    done.set()
    th.join()
    with lock:
        show(final=True)
    if rc and not errors:
        for l in tail[-25:]:
            say('  ' + l)
    if rc and sac:
        say('  Windows blocked a program the build started.')
        sac_help()
    if rc:
        say('  the full output is in logs\\setup.log')
    return rc


def cache_value(bdir, key):
    """A CMakeCache.txt entry (KEY:TYPE=value), or None."""
    p = os.path.join(bdir, 'CMakeCache.txt')
    try:
        with open(p, errors='replace') as f:
            for line in f:
                k, sep, v = line.rstrip('\r\n').partition('=')
                if sep and k.split(':')[0] == key:
                    return v
    except OSError:
        pass
    return None


def foreign_cache(bdir):
    """True when bdir has a CMakeCache.txt that the setup did not make (a developer's build folder)."""
    return os.path.isfile(os.path.join(bdir, 'CMakeCache.txt')) and cache_value(bdir, 'RAIDOU_TOOLCHAIN') is None


def same_dir(a, b):
    return os.path.normcase(os.path.abspath(fwd(a).rstrip('/'))) == os.path.normcase(os.path.abspath(fwd(b).rstrip('/')))


def moved_cache(bdir, src=None):
    """True when bdir's CMakeCache.txt was written for another build or source folder (the repo was moved)."""
    d = cache_value(bdir, 'CMAKE_CACHEFILE_DIR')
    if d and not same_dir(d, bdir):
        return True
    h = cache_value(bdir, 'CMAKE_HOME_DIRECTORY')
    return bool(src and h and not same_dir(h, src))


CONFIGURING = '.raidou_configuring'   # in a build folder while the setup's configure has not finished


def needs_configure(bdir):
    """A setup-made build folder that was never configured to the end (a configure that failed or was stopped
    leaves a CMakeCache.txt but no build.ninja), or none at all. A developer's own folder never does."""
    if not os.path.isfile(os.path.join(bdir, 'CMakeCache.txt')):
        return True
    if foreign_cache(bdir):
        return False
    return os.path.isfile(os.path.join(bdir, CONFIGURING)) or not os.path.isfile(os.path.join(bdir, 'build.ninja'))


def foreign_cmake(bdir, fallback):
    """The cmake that made a developer's build folder (so a re-configure stays with its own version)."""
    c = cache_value(bdir, 'CMAKE_COMMAND')
    return c if c and os.path.isfile(c) else fallback


class Toolchain:
    def __init__(self, llvm_bin, cmake, ninja, env, xwin_msc=None, text=''):
        self.llvm_bin, self.cmake, self.ninja, self.xwin_msc, self.text = llvm_bin, cmake, ninja, xwin_msc, text
        self.env = {k: v for k, v in env.items() if k.upper() != 'PATH'}   # vcvars spells it "Path"
        old = next((v for k, v in env.items() if k.upper() == 'PATH'), os.environ.get('PATH', ''))
        self.env['PATH'] = llvm_bin + os.pathsep + old
        self.env = git_longpaths(self.env)   # FetchContent's git clones
        self.mode = 'xwin' if xwin_msc else 'vs'

    def configure_args(self):
        b = fwd(self.llvm_bin)
        args = ['-G', 'Ninja Multi-Config', f'-DCMAKE_MAKE_PROGRAM={fwd(self.ninja)}',
                '-DCMAKE_CONFIGURATION_TYPES=Release', '-DCMAKE_DEFAULT_BUILD_TYPE=Release',
                # the static C runtime everywhere, also in fetched projects with an older cmake_minimum_required
                '-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded', '-DCMAKE_POLICY_DEFAULT_CMP0091=NEW',
                '-DCMAKE_POLICY_VERSION_MINIMUM=3.5', f'-DRAIDOU_TOOLCHAIN:STRING={self.mode}']
        if self.xwin_msc:
            args += [f'-DCMAKE_TOOLCHAIN_FILE={fwd(os.path.join(ROOT, "setup", "clang-cl-xwin.cmake"))}',
                     f'-DRAIDOU_LLVM_BIN={b}', f'-DRAIDOU_MSVC_COMPAT={self.xwin_msc}']
        else:
            args += [f'-DCMAKE_C_COMPILER={b}/clang-cl.exe', f'-DCMAKE_CXX_COMPILER={b}/clang-cl.exe',
                     f'-DCMAKE_LINKER={b}/lld-link.exe', f'-DCMAKE_RC_COMPILER={b}/llvm-rc.exe']
        return args

    def stale_cache(self, bdir, src=None):
        """A build folder the setup configured before with another compiler setup (or one that is gone), or at
        another path (the repo folder was moved)."""
        return self.stale_why(bdir, src) is not None

    def stale_why(self, bdir, src=None):
        mode = cache_value(bdir, 'RAIDOU_TOOLCHAIN')
        if mode is None:
            return None
        if moved_cache(bdir, src):
            return 'moved'
        if mode != self.mode:
            return 'compiler'
        cxx = cache_value(bdir, 'CMAKE_CXX_COMPILER')
        return 'compiler' if cxx and not os.path.isfile(cxx) else None

    def configure(self, src, bdir, defs):
        why = self.stale_why(bdir, src)
        if why == 'moved':
            # every path in it is the old folder's (also in the fetched projects' sub-builds): start it afresh
            say(f'  {bdir} was configured in another folder (the repo was moved): configuring it afresh')
            shutil.rmtree(bdir, ignore_errors=True)
        elif why:
            say(f'  {bdir} was configured with another compiler setup: configuring it again')
            for f in ('CMakeCache.txt', 'build.ninja', 'build-Release.ninja'):
                if os.path.isfile(os.path.join(bdir, f)):
                    os.remove(os.path.join(bdir, f))
            shutil.rmtree(os.path.join(bdir, 'CMakeFiles'), ignore_errors=True)
        os.makedirs(bdir, exist_ok=True)
        with open(os.path.join(bdir, CONFIGURING), 'w') as f:   # removed by setup.py when the configure succeeds
            f.write('a configure was started and has not finished\n')
        cfg = [self.cmake, '-S', fwd(src), '-B', fwd(bdir), *self.configure_args(), *defs,
               f'-DPython3_EXECUTABLE={fwd(sys.executable)}']
        return run_quiet(cfg, env=self.env, what='configuring (downloads what it fetches)')

    def build(self, bdir, targets, what='compiling'):
        cmd = [self.cmake, '--build', fwd(bdir), '--config', 'Release', '-j', str(jobs())]
        for t in targets:
            cmd += ['--target', t]
        return run_quiet(cmd, env=self.env, what=what)


def build_foreign(cmake, bdir, targets, what='compiling'):
    """A developer's own build folder (e.g. Visual Studio's generator): built as it is."""
    cmd = [foreign_cmake(bdir, cmake), '--build', fwd(bdir), '--config', 'Release', '-j', str(jobs())]
    for t in targets:
        cmd += ['--target', t]
    return run_quiet(cmd, env=git_longpaths(os.environ), what=what)


def configure_foreign(cmake, src, bdir):
    """Re-run a developer build folder's configure step with its own cache (same generator, same options)."""
    return run_quiet([foreign_cmake(bdir, cmake), '-S', fwd(src), '-B', fwd(bdir)], env=git_longpaths(os.environ),
                     what='configuring')


def describe():
    """What find() would use, without downloading anything (setup.py --check)."""
    vs_path, vcvars = find_vs()
    need = clang_needed(vs_path, vcvars)
    llvm = find_llvm(vs_path, need)
    parts = []
    if llvm:
        parts.append(f'{llvm[2]} ({llvm[1]})')
    else:
        old = f' (LLVM {TOO_OLD[0][0]} is too old for the C++ library)' if TOO_OLD else ''
        parts.append(f'no LLVM {need}+ installed{old}: a run downloads a portable LLVM {LLVM_VERSION} into deps\\llvm')
    if vcvars:
        parts.append(f'Windows SDK + C++ libraries from Visual Studio ({vs_path})')
    elif os.path.isfile(XWIN_DONE):
        parts.append(f'Microsoft CRT/SDK from xwin ({XWIN_DIR})')
    else:
        parts.append('no Visual Studio: a run fetches the Microsoft CRT/SDK with xwin into deps\\xwin (license prompt)')
    return '; '.join(parts)


def get_llvm(vs_path, need):
    """An installed LLVM that is new enough for the C++ library, else the portable one (downloaded once)."""
    llvm = find_llvm(vs_path, need)
    if llvm:
        return llvm
    if TOO_OLD:
        say(f'  LLVM {TOO_OLD[0][0]} is installed ({TOO_OLD[0][1]}), but the C++ library of this build needs Clang')
        say(f'  {need} or newer: using a portable LLVM {LLVM_VERSION} instead (nothing is installed).')
    else:
        say(f'  No LLVM {need} or newer is installed: using a portable one (nothing is installed).')
    if not download_llvm():
        say('  Run the setup again to retry the download, or install LLVM (winget install LLVM.LLVM).')
        return None
    llvm = find_llvm(vs_path, need)
    if not llvm:
        say('  the portable LLVM does not work on this PC.')
    return llvm


def find():
    """The toolchain to build with, or None (after saying what is missing)."""
    if os.name != 'nt':
        say('  The PC build needs Windows.')
        return None
    cmake, ninja = pip_tool('cmake'), pip_tool('ninja')
    if not cmake or not ninja:
        say('  CMake / Ninja missing: run SETUP.bat (it installs them into .venv).')
        return None
    vs_path, vcvars = find_vs()
    llvm = get_llvm(vs_path, clang_needed(vs_path, vcvars))
    if not llvm:
        return None
    ver, bindir, text = llvm
    env = dict(os.environ)
    if vcvars:
        vs_env = vcvars_env(vcvars)
        if vs_env:
            say(f'  compiler: {text} ({bindir}); Windows SDK from Visual Studio ({vs_path})')
            return Toolchain(bindir, cmake, ninja, vs_env, text=text)
        say('  Visual Studio\'s vcvars64.bat did not work: using the portable SDK instead.')
    sdk = xwin_sdk()
    if not sdk:
        return None
    inc, lib, msc = xwin_paths(sdk)
    if ver < stl_min_clang(inc[0]):   # the C++ library xwin fetched wants a newer Clang than the one found
        llvm = get_llvm(vs_path, stl_min_clang(inc[0]))
        if not llvm:
            return None
        ver, bindir, text = llvm
    env.update(INCLUDE=';'.join(inc), LIB=';'.join(lib))
    env.pop('EXTERNAL_INCLUDE', None)
    say(f'  compiler: {text} ({bindir}); Microsoft CRT/SDK from xwin ({sdk})')
    return Toolchain(bindir, cmake, ninja, env, xwin_msc=msc, text=text)
