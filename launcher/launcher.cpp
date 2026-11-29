// RaidouLauncher.exe -- the window that starts the Raidou Kuzunoha PS2 recomp.
//
// It starts build\runtime\ps2xRuntime\Release\ps2EntryRunner.exe the way PLAY_RAIDOU.bat does (working folder run\,
// the memory card in saves\mc0, the output in logs\play_out.txt and logs\play_err.txt), with the choices of its pages
// as PS2X_* environment variables, and keeps the choices in launcher.ini next to PLAY_RAIDOU.bat. The bats stay as
// they are: the launcher is another way in, not a replacement of what they do.
//
//   RaidouLauncher.exe                    the window
//   RaidouLauncher.exe --play             no window: start with the saved settings, report a crash, exit
//   --root <dir>                          the game folder (default: the exe's folder or one of its 4 parents that
//                                         holds PLAY_RAIDOU.bat, so it also runs from build\launcher\Release)
//   --test-profile                        settings in run\launcher_test.ini, saves in run\mc0_test, output in
//                                         logs\launcher_test_out.txt / _err.txt, always muted, "TEST PROFILE" in the
//                                         header; never touches saves\, launcher.ini or logs\play_*.txt
//   --quit-after <s> [--quit-code <n>]    (with --test-profile only) end the started game after s seconds, with exit
//                                         code n (default 0; e.g. 0xC0000005 shows the crash report)
//   --screenshot <dir> [--dpi <percent>]  draw every page into <dir>\page_*.png plus <dir>\layout_report.txt and exit
//                                         0; starts nothing (no process can be created in this mode), writes no ini
//
// Plain Win32 + GDI+, nothing to install (launcher/CMakeLists.txt). The controls are real Win32 controls (buttons,
// check boxes, dropdowns, a trackbar) drawn in the launcher's colours through custom draw, so Tab, Space, the arrow
// keys and screen readers work with them as anywhere in Windows.
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <objidl.h>
#include <shellapi.h>
#include <shlguid.h>
#include <shlobj.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cwchar>
#include <cwctype>
#include <string>
#include <vector>

namespace Gdiplus {
using std::max;
using std::min;
}  // namespace Gdiplus
#include <gdiplus.h>

using std::wstring;

// ---------------------------------------------------------------------------------------------
// Colours: Taisho-era Tokyo at night. Ink, panels, aged gold, crimson, paper.
// ---------------------------------------------------------------------------------------------
namespace col {
constexpr COLORREF INK = RGB(0x15, 0x13, 0x1A);
constexpr COLORREF PANEL = RGB(0x1E, 0x1B, 0x24);
constexpr COLORREF LINE = RGB(0x3A, 0x33, 0x42);        // hairlines
constexpr COLORREF GOLD = RGB(0xC8, 0xA1, 0x5A);
constexpr COLORREF GOLD_DIM = RGB(0x8C, 0x73, 0x40);
constexpr COLORREF RED = RGB(0xA3, 0x33, 0x3D);
constexpr COLORREF RED_HOT = RGB(0xBC, 0x3F, 0x49);
constexpr COLORREF RED_DOWN = RGB(0x85, 0x2A, 0x32);
constexpr COLORREF PAPER = RGB(0xE9, 0xE2, 0xD0);       // text
constexpr COLORREF DIM = RGB(0xA5, 0x9C, 0x8A);         // quieter text
constexpr COLORREF OFF = RGB(0x5E, 0x58, 0x66);         // disabled
constexpr COLORREF FIELD = RGB(0x1A, 0x17, 0x20);       // a dropdown's face
constexpr COLORREF FIELD_HOT = RGB(0x22, 0x1E, 0x29);
constexpr COLORREF TAB_ON = RGB(0x2A, 0x25, 0x32);      // the page that shows, in the list on the left
constexpr COLORREF TAB_HOT = RGB(0x25, 0x21, 0x2C);
}  // namespace col

// ---------------------------------------------------------------------------------------------
// Paths, small helpers
// ---------------------------------------------------------------------------------------------
static HINSTANCE g_inst;
static wstring g_root, g_ini;
static bool g_test;          // --test-profile
static bool g_shot;          // --screenshot
static bool g_no_spawn;      // --screenshot: set before anything else; spawn() and start_game() refuse
static int g_quit_after;     // --quit-after <seconds> (test profile)
static DWORD g_quit_code;    // --quit-code <n>
static int g_dpi = 96;

static int S(int v) { return MulDiv(v, g_dpi, 96); }
static wstring num(long long v) { return std::to_wstring(v); }
static wstring with_commas(long long v) {
    wstring s = num(v);
    for (int i = (int)s.size() - 3; i > 0; i -= 3) s.insert((size_t)i, L",");
    return s;
}

static bool is_file(const wstring& p) {
    const DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}
static bool is_dir(const wstring& p) {
    const DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}
static wstring at(const wchar_t* rel) { return g_root + L"\\" + rel; }
static wstring exe_path() { return at(L"build\\runtime\\ps2xRuntime\\Release\\ps2EntryRunner.exe"); }
static wstring elf_path() { return at(L"game\\SLUS_214.31"); }
static wstring run_dir() { return at(L"run"); }
static wstring logs_dir() { return at(L"logs"); }
static wstring saves_dir() { return g_test ? at(L"run\\mc0_test") : at(L"saves\\mc0"); }
static wstring out_log() { return g_test ? at(L"logs\\launcher_test_out.txt") : at(L"logs\\play_out.txt"); }
static wstring err_log() { return g_test ? at(L"logs\\launcher_test_err.txt") : at(L"logs\\play_err.txt"); }
static const wchar_t* GAME_EXE = L"ps2EntryRunner.exe";

static wstring module_path() {
    std::vector<wchar_t> b(MAX_PATH);
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, b.data(), (DWORD)b.size());
        if (!n) return L"";
        if (n < b.size()) return wstring(b.data(), n);
        b.resize(b.size() * 2);
    }
}
static wstring parent_of(const wstring& p) {
    const size_t s = p.find_last_of(L"\\/");
    return s == wstring::npos ? wstring() : p.substr(0, s);
}
static wstring full_path(const wstring& p) {
    const DWORD n = GetFullPathNameW(p.c_str(), 0, nullptr, nullptr);
    if (!n) return p;
    wstring r(n, L'\0');
    r.resize(GetFullPathNameW(p.c_str(), n, r.data(), nullptr));
    while (r.size() > 3 && (r.back() == L'\\' || r.back() == L'/')) r.pop_back();
    return r;
}
// The folder with PLAY_RAIDOU.bat: the exe's own folder or one of its 4 parents (build\launcher\Release -> root).
static bool find_root() {
    wstring d = parent_of(module_path());
    for (int up = 0; up <= 4 && !d.empty(); ++up) {
        if (is_file(d + L"\\PLAY_RAIDOU.bat")) {
            g_root = d;
            return true;
        }
        d = parent_of(d);
    }
    return false;
}

// ---------------------------------------------------------------------------------------------
// One window per game folder and profile
// ---------------------------------------------------------------------------------------------
static const wchar_t* const INSTANCE_PROP = L"RaidouLauncher.instance";   // on the window: instance_tag()
static unsigned instance_tag() {   // FNV-1a of the root (any case) and the profile; never 0 (GetProp's "none")
    wstring r = g_root;
    CharUpperBuffW(r.data(), (DWORD)r.size());
    unsigned h = 2166136261u;
    for (wchar_t c : r) {
        h ^= (unsigned)c;
        h *= 16777619u;
    }
    return (g_test ? h ^ 0x5EA51DE5u : h) | 1u;
}
static wstring instance_name() {
    wchar_t b[64];
    swprintf(b, 64, L"Local\\RaidouLauncher-%08X", instance_tag());
    return b;
}
static HWND find_instance_window() {
    struct Look { unsigned tag; HWND found; } look{instance_tag(), nullptr};
    EnumWindows(
        [](HWND h, LPARAM lp) -> BOOL {
            Look* l = (Look*)lp;
            wchar_t cls[32] = L"";
            GetClassNameW(h, cls, 32);
            if (wcscmp(cls, L"RaidouLauncher") || (ULONG_PTR)GetPropW(h, INSTANCE_PROP) != l->tag) return TRUE;
            l->found = h;
            return FALSE;
        },
        (LPARAM)&look);
    return look.found;
}

static wstring sys_message(DWORD e) {
    wchar_t* buf = nullptr;
    const DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                                   nullptr, e, 0, (LPWSTR)&buf, 0, nullptr);
    wstring s = n && buf ? wstring(buf, n) : L"error " + num(e);
    if (buf) LocalFree(buf);
    while (!s.empty() && (s.back() == L'\n' || s.back() == L'\r' || s.back() == L' ' || s.back() == L'.')) s.pop_back();
    return s;
}
static wstring widen(const std::string& s, UINT cp = CP_UTF8) {
    if (s.empty()) return wstring();
    const DWORD flags = cp == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0;
    const int n = MultiByteToWideChar(cp, flags, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return cp == CP_UTF8 ? widen(s, CP_ACP) : wstring();
    wstring w((size_t)n, L'\0');
    MultiByteToWideChar(cp, flags, s.data(), (int)s.size(), w.data(), n);
    return w;
}
// The last `count` non-empty lines of a text, each cut to 160 characters.
static wstring last_lines(const wstring& t, size_t count) {
    std::vector<wstring> v;
    for (size_t i = 0; i <= t.size();) {
        size_t e = t.find(L'\n', i);
        if (e == wstring::npos) e = t.size();
        wstring l = t.substr(i, e - i);
        while (!l.empty() && iswspace(l.back())) l.pop_back();
        if (!l.empty()) v.push_back(l.size() > 160 ? l.substr(0, 157) + L"..." : l);
        i = e + 1;
    }
    wstring r;
    for (size_t i = v.size() > count ? v.size() - count : 0; i < v.size(); ++i) r += (r.empty() ? L"" : L"\n") + v[i];
    return r;
}
static wstring log_tail(const wstring& path, size_t lines) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return wstring();
    LARGE_INTEGER size{};
    GetFileSizeEx(f, &size);
    const LONGLONG want = std::min<LONGLONG>(size.QuadPart, 6144);
    LARGE_INTEGER pos{};
    pos.QuadPart = size.QuadPart - want;
    SetFilePointerEx(f, pos, nullptr, FILE_BEGIN);
    std::string b((size_t)want, '\0');
    DWORD n = 0;
    if (!ReadFile(f, b.data(), (DWORD)want, &n, nullptr)) n = 0;
    CloseHandle(f);
    b.resize(n);
    return last_lines(widen(b), lines);
}

// ---------------------------------------------------------------------------------------------
// The main monitor (what the runtime looks at for PS2X_RES_SCALE=auto and smooth motion)
// ---------------------------------------------------------------------------------------------
struct MonitorInfo {
    int w = 1920, h = 1080, hz = 60;
    int work_w = 1920, work_h = 1040;
    int caption = 32;   // a game window's title bar there
};
static MonitorInfo g_mon;

static UINT monitor_dpi(HMONITOR m) {
    using Fn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
    static const Fn fn = [] {
        HMODULE h = LoadLibraryExW(L"shcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        return h ? (Fn)(void*)GetProcAddress(h, "GetDpiForMonitor") : nullptr;
    }();
    UINT x = 0, y = 0;
    if (fn && m && SUCCEEDED(fn(m, 0 /* MDT_EFFECTIVE_DPI */, &x, &y)) && y) return y;
    HDC dc = GetDC(nullptr);
    const int d = GetDeviceCaps(dc, LOGPIXELSY);
    ReleaseDC(nullptr, dc);
    return d > 0 ? (UINT)d : 96;
}
static UINT window_dpi(HWND w) {
    using Fn = UINT(WINAPI*)(HWND);
    static const Fn fn = (Fn)(void*)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
    const UINT d = fn ? fn(w) : 0;
    return d ? d : monitor_dpi(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST));
}

static void read_monitor() {
    MonitorInfo r;
    HMONITOR m = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof mi;
    if (m && GetMonitorInfoW(m, &mi)) {
        r.w = mi.rcMonitor.right - mi.rcMonitor.left;
        r.h = mi.rcMonitor.bottom - mi.rcMonitor.top;
        r.work_w = mi.rcWork.right - mi.rcWork.left;
        r.work_h = mi.rcWork.bottom - mi.rcWork.top;
        DEVMODEW dm{};
        dm.dmSize = sizeof dm;
        if (EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm)) {
            if (dm.dmPelsWidth && dm.dmPelsHeight) {
                r.w = (int)dm.dmPelsWidth;
                r.h = (int)dm.dmPelsHeight;
            }
            if (dm.dmDisplayFrequency > 1) r.hz = (int)dm.dmDisplayFrequency;
        }
        r.caption = MulDiv(32, (int)monitor_dpi(m), 96);
    }
    g_mon = r;
}
// As the runtime (gs_gl_backend.cpp): the smallest scale whose 448 lines reach the monitor's height, 1..6.
static int auto_scale() { return std::clamp((g_mon.h + 447) / 448, 1, 6); }

// ---------------------------------------------------------------------------------------------
// Settings (launcher.ini [launcher]; readable words, anything unknown = the default)
// ---------------------------------------------------------------------------------------------
struct Settings {   // the defaults are what PLAY_RAIDOU.bat does
    int picture = 0;           // 0 = 4:3, 1 = 16:9, 2 = 16:9 cropped to narrow paintings
    int scale = 0;             // render scale: 0 = auto, 1..6
    bool fullscreen = false;
    int win_w = 0, win_h = 0;  // the window size; 0 = the runtime's default
    bool smooth = true;        // smooth motion (frame interpolation)
    bool sharp = false;        // nearest-neighbour scaling
    int volume = 100;
    bool mute = false;
    bool cpu = false;          // the software GS renderer
    bool keep_open = false;    // after starting the game: keep the launcher open (else it hides and closes with it)
};
static Settings g_set;

struct WinSize { int w, h; };
static const WinSize SIZES_43[] = {{1280, 960}, {1600, 1200}, {1920, 1440}};
static const WinSize SIZES_169[] = {{1600, 900}, {1920, 1080}, {2560, 1440}};
static WinSize default_size(int picture) { return picture ? WinSize{1600, 900} : WinSize{1280, 960}; }   // ps2_runtime.cpp
// A window of that size, with its title bar, fits the main monitor's work area (the game opens there).
static bool fits(WinSize s) { return s.w <= g_mon.work_w && s.h + g_mon.caption <= g_mon.work_h; }
// The largest window of the picture's shape (4:3 or 16:9) that fits, for a screen too small for the runtime's default
// (a 1366x768 laptop: the default would open with its title bar above the screen and its bottom under the taskbar).
static WinSize fit_size(int picture) {
    const int aw = picture ? 16 : 4, ah = picture ? 9 : 3;
    int h = g_mon.work_h - g_mon.caption, w = h * aw / ah;
    if (w > g_mon.work_w) {
        w = g_mon.work_w;
        h = w * ah / aw;
    }
    return WinSize{std::max(320, w), std::max(200, h)};   // the smallest PS2X_WINDOW the runtime takes
}
// The "Default" entry: the runtime's own size where it fits, else the largest size that does.
static WinSize base_size(int picture) { return fits(default_size(picture)) ? default_size(picture) : fit_size(picture); }
// The sizes offered for a picture besides Default: those that fit, and not the default itself.
static std::vector<WinSize> window_sizes(int picture) {
    std::vector<WinSize> v;
    const WinSize d = default_size(picture);
    for (const WinSize& s : picture ? SIZES_169 : SIZES_43)
        if (!(s.w == d.w && s.h == d.h) && fits(s)) v.push_back(s);
    return v;
}
// The saved size when this picture and monitor offer it, else {0, 0}: the Default entry.
static WinSize chosen_window(const Settings& s) {
    for (const WinSize& o : window_sizes(s.picture))
        if (o.w == s.win_w && o.h == s.win_h) return o;
    return WinSize{0, 0};
}
// PS2X_WINDOW for these settings: the chosen size, the fitting size when the runtime's default does not fit, else
// {0, 0} (no PS2X_WINDOW: the runtime's default).
static WinSize launch_window(const Settings& s) {
    const WinSize c = chosen_window(s);
    if (c.w) return c;
    return fits(default_size(s.picture)) ? WinSize{0, 0} : fit_size(s.picture);
}
// The size the game's window will have (for the texts).
static WinSize shown_window(const Settings& s) {
    const WinSize c = chosen_window(s);
    return c.w ? c : base_size(s.picture);
}

static wstring ini_get(const wchar_t* key, const wchar_t* def) {
    wchar_t b[256];
    GetPrivateProfileStringW(L"launcher", key, def, b, 256, g_ini.c_str());
    return b;
}
static int parse_int(const wstring& v, int def) {
    if (v.empty()) return def;
    wchar_t* end = nullptr;
    const long r = wcstol(v.c_str(), &end, 10);
    return end && !*end ? (int)r : def;
}
static void load_settings() {
    Settings s;
    wstring v = ini_get(L"picture", L"4:3");
    s.picture = v == L"16:9" ? 1 : v == L"16:9-crop" ? 2 : 0;
    v = ini_get(L"resolution", L"auto");
    s.scale = v == L"auto" ? 0 : std::clamp(parse_int(v, 0), 0, 6);
    s.fullscreen = ini_get(L"fullscreen", L"0") == L"1";
    int w = 0, h = 0;
    if (swscanf_s(ini_get(L"window", L"default").c_str(), L"%dx%d", &w, &h) == 2 && w > 0 && h > 0) {
        s.win_w = w;
        s.win_h = h;
    }
    s.smooth = ini_get(L"smooth_motion", L"1") != L"0";
    s.sharp = ini_get(L"sharp_pixels", L"0") == L"1";
    s.volume = std::clamp(parse_int(ini_get(L"volume", L"100"), 100), 0, 100);
    s.mute = ini_get(L"mute", L"0") == L"1";
    s.cpu = ini_get(L"renderer", L"gpu") == L"cpu";
    s.keep_open = ini_get(L"after_start", L"close") == L"keep";
    g_set = s;
}
static void save_settings() {
    if (g_shot || g_no_spawn) return;   // a screenshot run (even a mis-typed one) writes no ini
    if (g_test) CreateDirectoryW(run_dir().c_str(), nullptr);
    const Settings& s = g_set;
    auto put = [](const wchar_t* k, const wstring& v) { WritePrivateProfileStringW(L"launcher", k, v.c_str(), g_ini.c_str()); };
    put(L"picture", s.picture == 1 ? L"16:9" : s.picture == 2 ? L"16:9-crop" : L"4:3");
    put(L"resolution", s.scale ? num(s.scale) : L"auto");
    put(L"fullscreen", s.fullscreen ? L"1" : L"0");
    put(L"window", s.win_w ? num(s.win_w) + L"x" + num(s.win_h) : L"default");
    put(L"smooth_motion", s.smooth ? L"1" : L"0");
    put(L"sharp_pixels", s.sharp ? L"1" : L"0");
    put(L"volume", num(s.volume));
    put(L"mute", s.mute ? L"1" : L"0");
    put(L"renderer", s.cpu ? L"cpu" : L"gpu");
    put(L"after_start", s.keep_open ? L"keep" : L"close");
}

// ---------------------------------------------------------------------------------------------
// Starting things
// ---------------------------------------------------------------------------------------------
// The environment a started program gets: the launcher's own, with some variables set or removed. Windows wants the
// block sorted by name (case-insensitive, ordinal), every "name=value" NUL-terminated, and one more NUL at the end.
class EnvBlock {
  public:
    EnvBlock() {
        wchar_t* e = GetEnvironmentStringsW();
        for (const wchar_t* p = e; p && *p; p += wcslen(p) + 1) {
            const wchar_t* eq = wcschr(p + 1, L'=');   // "=C:=C:\dir": a name may start with '='
            if (eq) vars_.push_back(Var{wstring(p, eq), wstring(eq + 1), false});
            else vars_.push_back(Var{wstring(p), wstring(), true});
        }
        if (e) FreeEnvironmentStringsW(e);
    }
    void set(const wchar_t* name, const wchar_t* value) {   // value null: remove the variable
        for (size_t i = 0; i < vars_.size(); ++i) {
            if (vars_[i].raw || CompareStringOrdinal(vars_[i].name.c_str(), (int)vars_[i].name.size(), name, -1, TRUE) != CSTR_EQUAL)
                continue;
            if (value) vars_[i] = Var{name, value, false};   // also the name's spelling: ps2x_window -> PS2X_WINDOW
            else vars_.erase(vars_.begin() + (std::ptrdiff_t)i);
            return;
        }
        if (value) vars_.push_back(Var{name, value, false});
    }
    void set(const wchar_t* name, const wstring& value) { set(name, value.c_str()); }
    wstring block() const {
        std::vector<Var> v = vars_;
        std::stable_sort(v.begin(), v.end(), [](const Var& a, const Var& b) {
            return CompareStringOrdinal(a.name.c_str(), (int)a.name.size(), b.name.c_str(), (int)b.name.size(), TRUE) ==
                   CSTR_LESS_THAN;
        });
        wstring b;
        for (const Var& x : v) {
            b += x.name;
            if (!x.raw) b += L'=' + x.value;
            b += L'\0';
        }
        if (b.empty()) b += L'\0';
        b += L'\0';
        return b;
    }

  private:
    struct Var {
        wstring name, value;
        bool raw;   // an entry without '=' (never seen in practice): kept as it is
    };
    std::vector<Var> vars_;
};

// The game's environment: every variable the launcher owns is set or removed, so the saved choice always wins over
// one left in this Windows session; all others (debug switches) pass through as they are.
static wstring game_env(const Settings& s, const wstring& mc_root) {
    EnvBlock e;
    const WinSize win = launch_window(s);
    e.set(L"PS2X_MC_ROOT", mc_root);
    e.set(L"PS2X_GS", s.cpu ? L"cpu" : L"gl");
    e.set(L"PS2X_RES_SCALE", s.scale ? num(s.scale) : wstring(L"auto"));
    e.set(L"PS2X_INTERP", s.smooth ? L"1" : L"0");
    e.set(L"PS2X_WIDESCREEN", s.picture ? L"1" : nullptr);
    e.set(L"PS2X_WIDESCREEN_FIT", s.picture == 2 ? L"1" : nullptr);
    e.set(L"PS2X_WINDOW", win.w ? (num(win.w) + L"x" + num(win.h)).c_str() : nullptr);
    e.set(L"PS2X_FULLSCREEN", s.fullscreen ? L"1" : nullptr);
    e.set(L"PS2X_FILTER", s.sharp ? L"nearest" : nullptr);
    e.set(L"PS2X_VOLUME", s.volume < 100 ? num(s.volume).c_str() : nullptr);
    e.set(L"PS2X_AUDIO_MUTE", s.mute || g_test ? L"1" : nullptr);
    return e.block();
}

// One argument for CreateProcess / CommandLineToArgvW: quoted, with backslashes doubled before a quote and at the end.
static wstring quote_arg(const wstring& a) {
    wstring r = L"\"";
    size_t bs = 0;
    for (wchar_t c : a) {
        if (c == L'\\') {
            ++bs;
            continue;
        }
        if (c == L'"') {
            r.append(bs * 2 + 1, L'\\');
            r += L'"';
        } else {
            r.append(bs, L'\\');
            r += c;
        }
        bs = 0;
    }
    r.append(bs * 2, L'\\');
    return r + L'"';
}

// The one place a process is created. Hidden (CREATE_NO_WINDOW: a console program gets no console window), with
// exactly the given standard handles inherited (PROC_THREAD_ATTRIBUTE_HANDLE_LIST: no other handle of the launcher
// leaks into it). job: put it in that job before it runs. Refuses in a --screenshot run.
static bool spawn(const wstring& app, const wstring& cmdline, const wstring* env, const wstring& cwd, HANDLE in, HANDLE out,
                  HANDLE err, HANDLE job, PROCESS_INFORMATION* pi, DWORD* why) {
    *why = 0;
    if (g_no_spawn) {
        *why = ERROR_ACCESS_DENIED;
        return false;
    }
    HANDLE list[3];
    size_t n = 0;
    for (HANDLE h : {in, out, err})
        if (h && h != INVALID_HANDLE_VALUE && std::find(list, list + n, h) == list + n) list[n++] = h;
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<unsigned char> buf(size);
    auto* attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buf.data());
    if (!InitializeProcThreadAttributeList(attrs, 1, 0, &size)) {
        *why = GetLastError();
        return false;
    }
    if (n && !UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, list, n * sizeof(HANDLE), nullptr, nullptr)) {
        *why = GetLastError();
        DeleteProcThreadAttributeList(attrs);
        return false;
    }
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof si;
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = in;
    si.StartupInfo.hStdOutput = out;
    si.StartupInfo.hStdError = err;
    si.lpAttributeList = attrs;
    wstring cmd = cmdline;   // CreateProcessW may write into it
    const DWORD flags = CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT | (job ? CREATE_SUSPENDED : 0);
    const BOOL ok = CreateProcessW(app.c_str(), cmd.data(), nullptr, nullptr, n ? TRUE : FALSE, flags,
                                   env ? (void*)env->c_str() : nullptr, cwd.c_str(), &si.StartupInfo, pi);
    *why = ok ? 0 : GetLastError();
    DeleteProcThreadAttributeList(attrs);
    if (!ok) return false;
    if (job) {
        AssignProcessToJobObject(job, pi->hProcess);
        ResumeThread(pi->hThread);
    }
    return true;
}

static bool process_running(const wchar_t* name) {
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (s == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof pe;
    bool found = false;
    for (BOOL ok = Process32FirstW(s, &pe); ok && !found; ok = Process32NextW(s, &pe)) found = _wcsicmp(pe.szExeFile, name) == 0;
    CloseHandle(s);
    return found;
}

// ps2EntryRunner reads its paths through the narrow C library (main's argv, getenv), which Windows converts to the
// ANSI code page: a character that code page has no place for arrives as '?' (or a look-alike) and the game cannot
// find its files. True when the text survives that conversion unchanged.
static bool ansi_safe(const wstring& s) {
    if (s.empty() || GetACP() == CP_UTF8) return true;   // Windows' "UTF-8 for worldwide language support": all fits
    BOOL lost = FALSE;
    const int n = WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, s.c_str(), (int)s.size(), nullptr, 0, nullptr, &lost);
    if (n <= 0 || lost) return false;
    std::string a((size_t)n, '\0');
    WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, s.c_str(), (int)s.size(), a.data(), n, nullptr, &lost);
    return !lost && widen(a, CP_ACP) == s;
}
// An existing folder or file as the game can read it: as it is when the code page holds it, else its short (8.3)
// form, which is plain letters where Windows made short names. Empty when neither works.
static wstring game_path(const wstring& p) {
    if (ansi_safe(p)) return p;
    const DWORD n = GetShortPathNameW(p.c_str(), nullptr, 0);
    if (!n) return wstring();
    wstring s(n, L'\0');
    s.resize(GetShortPathNameW(p.c_str(), s.data(), n));
    return !s.empty() && ansi_safe(s) ? s : wstring();
}

// Two starts at the same moment (a shortcut opened twice, a window and --play) must not both pass the "already
// running" check: the check and CreateProcess happen under one lock, shared by every launcher of this Windows session.
class StartLock {
  public:
    StartLock() : m_(CreateMutexW(nullptr, FALSE, L"Local\\RaidouLauncher-start")) {
        if (m_) owned_ = WaitForSingleObject(m_, 10000) != WAIT_TIMEOUT;   // WAIT_ABANDONED owns it too
    }
    ~StartLock() {
        if (m_ && owned_) ReleaseMutex(m_);
        if (m_) CloseHandle(m_);
    }
    StartLock(const StartLock&) = delete;
    StartLock& operator=(const StartLock&) = delete;

  private:
    HANDLE m_;
    bool owned_ = false;
};

// Starts the game as PLAY_RAIDOU.bat does. Returns its process handle, or null with the reason in *why.
static HANDLE start_game(const Settings& s, wstring* why) {
    if (g_no_spawn) {   // a --screenshot run never gets here; and if it did, it stops here
        *why = L"A --screenshot run starts nothing.";
        return nullptr;
    }
    SHCreateDirectoryExW(nullptr, run_dir().c_str(), nullptr);
    SHCreateDirectoryExW(nullptr, logs_dir().c_str(), nullptr);
    SHCreateDirectoryExW(nullptr, saves_dir().c_str(), nullptr);
    // The paths the game gets, in a form it can read (the folders exist now: short names need that).
    const wstring elf = game_path(elf_path()), mc = game_path(saves_dir()), cwd = game_path(run_dir());
    if (elf.empty() || mc.empty() || cwd.empty()) {
        *why = L"The game cannot read the path of the Raidou folder:\n" + g_root +
               L"\n\nIt takes its paths in this Windows' code page (" + num(GetACP()) +
               L"), which has no place for some of these characters, and Windows has no short name for the folder. "
               L"Move the folder to a path with plain letters only (for example C:\\Games\\Raidou-PS2) and start it "
               L"from there.";
        return nullptr;
    }
    const wstring exe_arg = game_path(exe_path());   // argv[0]: unused by the game, but no '?' in it either
    if (!g_test) {   // the previous run's output stays one more run (the test profile has its own files)
        if (is_file(out_log())) MoveFileExW(out_log().c_str(), at(L"logs\\play_out_prev.txt").c_str(), MOVEFILE_REPLACE_EXISTING);
        if (is_file(err_log())) MoveFileExW(err_log().c_str(), at(L"logs\\play_err_prev.txt").c_str(), MOVEFILE_REPLACE_EXISTING);
    }
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};   // inheritable: the game writes into them
    const DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    HANDLE in = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    HANDLE out = CreateFileW(out_log().c_str(), GENERIC_WRITE, share, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    const DWORD out_err = GetLastError();
    HANDLE err = CreateFileW(err_log().c_str(), GENERIC_WRITE, share, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    const DWORD err_err = GetLastError();
    auto close_all = [&] {
        for (HANDLE h : {in, out, err})
            if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    };
    if (out == INVALID_HANDLE_VALUE || err == INVALID_HANDLE_VALUE) {
        *why = L"Could not write " + (out == INVALID_HANDLE_VALUE ? out_log() : err_log()) + L": " +
               sys_message(out == INVALID_HANDLE_VALUE ? out_err : err_err) + L".";
        close_all();
        return nullptr;
    }
    const wstring env = game_env(s, mc);
    const wstring cmd = quote_arg(exe_arg.empty() ? exe_path() : exe_arg) + L" " + quote_arg(elf);
    PROCESS_INFORMATION pi{};
    DWORD e = 0;
    const bool ok = spawn(exe_path(), cmd, &env, cwd, in == INVALID_HANDLE_VALUE ? nullptr : in, out, err, nullptr, &pi, &e);
    close_all();
    if (!ok) {
        *why = L"Windows could not start ps2EntryRunner.exe: " + sys_message(e) + L".";
        return nullptr;
    }
    CloseHandle(pi.hThread);
    return pi.hProcess;
}

static void open_folder(const wstring& p) {
    if (g_no_spawn) return;
    SHCreateDirectoryExW(nullptr, p.c_str(), nullptr);
    ShellExecuteW(nullptr, L"open", p.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}
static void show_in_folder(const wstring& file) {   // the folder, with the file selected
    if (g_no_spawn) return;
    if (PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(file.c_str())) {
        const HRESULT hr = SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
        ILFree(pidl);
        if (SUCCEEDED(hr)) return;
    }
    open_folder(parent_of(file));
}

static wstring exit_code_text(DWORD c) {
    static const struct { DWORD code; const wchar_t* what; } KNOWN[] = {
        {0xC0000005u, L"access violation"},     {0xC00000FDu, L"stack overflow"},
        {0xC0000409u, L"fail-fast / stack buffer overrun"}, {0xC0000374u, L"heap corruption"},
        {0xC000001Du, L"illegal instruction"},  {0xC0000094u, L"integer division by zero"},
        {0x80000003u, L"breakpoint"},           {0xE06D7363u, L"C++ exception"},
        {0xC000013Au, L"stopped with Ctrl+C"}};
    wchar_t b[32];
    swprintf(b, 32, c >= 0x80000000u ? L"0x%08lX" : L"%lu", (unsigned long)c);
    wstring s = b;
    for (const auto& k : KNOWN)
        if (k.code == c) s += wstring(L", ") + k.what;
    return s;
}

// The game stopped with a non-zero exit code: say so, where its log is, and offer the folder.
static void show_crash(HWND owner, DWORD code) {
    const int ID_TD_LOGS = 1001;
    const wstring content = L"Exit code " + exit_code_text(code) + L".\n\nThe log of this run:\n" + err_log() +
                            L"\n\nPlease include it with a bug report.";
    const wstring tail = log_tail(err_log(), 10);
    const TASKDIALOG_BUTTON buttons[] = {{ID_TD_LOGS, L"Open logs folder"}, {IDOK, L"OK"}};
    TASKDIALOGCONFIG tc{};
    tc.cbSize = sizeof tc;
    tc.hwndParent = owner;
    tc.hInstance = g_inst;
    tc.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
    tc.pszWindowTitle = L"Raidou Kuzunoha";
    tc.pszMainIcon = TD_WARNING_ICON;
    tc.pszMainInstruction = L"The game stopped unexpectedly";
    tc.pszContent = content.c_str();
    tc.pButtons = buttons;
    tc.cButtons = 2;
    tc.nDefaultButton = IDOK;
    if (!tail.empty()) {
        tc.pszExpandedInformation = tail.c_str();
        tc.pszCollapsedControlText = L"Show the end of the log";
        tc.pszExpandedControlText = L"Hide the end of the log";
    }
    int pressed = 0;
    if (FAILED(TaskDialogIndirect(&tc, &pressed, nullptr, nullptr)))
        pressed = MessageBoxW(owner, (L"The game stopped unexpectedly.\n\n" + content + L"\n\nOpen the logs folder?").c_str(),
                              L"Raidou Kuzunoha", MB_ICONWARNING | MB_YESNO) == IDYES ? ID_TD_LOGS : IDOK;
    if (pressed == ID_TD_LOGS) show_in_folder(err_log());
}

// ---------------------------------------------------------------------------------------------
// The window: controls, fonts, layout
// ---------------------------------------------------------------------------------------------
enum Page { P_PLAY, P_DISPLAY, P_SOUND, P_CONTROLS, P_ADVANCED, P_COUNT, P_ALL = -1 };
static const wchar_t* const PAGE_NAMES[P_COUNT] = {L"Play", L"Display", L"Sound", L"Controls", L"Advanced"};
enum Kind { K_TEXT, K_PUSH, K_PLAY, K_CHECK, K_TAB, K_CAPTION, K_COMBO, K_TRACK, K_STATUS };
enum FontId { F_UI, F_SMALL, F_HEAD, F_TAB, F_PLAY, F_SUMMARY, F_CAPS, F_CAPS_SMALL, F_SUBTITLE, F_COUNT };

enum : int {
    ID_PLAY = IDOK,
    ID_MIN = 100, ID_CLOSE, ID_STATUS,
    ID_TAB = 110,   // + page
    ID_SUM1 = 200, ID_SUM2, ID_NOTICE_T, ID_NOTICE_B, ID_EXTRACT, ID_SAVES_L, ID_SAVES_P, ID_LOGS_L, ID_LOGS_P,
    ID_OPEN_SAVES, ID_OPEN_LOGS, ID_PLAY_HINT, ID_SETUP,
    ID_PICTURE_L = 300, ID_PICTURE, ID_RES_L, ID_RES, ID_RES_HINT, ID_WINDOW_L, ID_WINDOW, ID_FULLSCREEN, ID_SMOOTH,
    ID_SMOOTH_HINT, ID_SHARP,
    ID_VOLUME_L = 400, ID_VOLUME, ID_VOLUME_V, ID_MUTE, ID_SOUND_HINT,
    ID_KEYS = 500,   // the table: 3 header cells, then 3 cells a row
    ID_KEYS_OTHER = 590, ID_KEYS_NOTE,
    ID_RENDER_L = 600, ID_RENDER, ID_RENDER_HINT, ID_AFTER_L, ID_AFTER, ID_AFTER_HINT, ID_SHORTCUT, ID_RESET,
    ID_FOLDER_L, ID_FOLDER_P, ID_INI_L, ID_INI_P,
};
static const UINT WM_GAME_DONE = WM_APP + 1, WM_EXTRACT_PROGRESS = WM_APP + 2, WM_EXTRACT_DONE = WM_APP + 3;
enum { T_STATE = 1, T_FLASH = 2 };

// Layout, in logical pixels (96 dpi); S() scales them.
static const int WIN_W = 760, WIN_H = 500, HEAD_H = 110, NAV_W = 176, FOOT_Y = 420;
static const int PX = 204, PR = 736, CX = PX + 120, CW = 300;   // page left / right, the controls' column and width

struct Ctl {
    HWND h = nullptr;
    int id = 0, page = P_ALL;
    int x = 0, y = 0, w = 0, hh = 0;
    int drop = 0;   // a dropdown's list height
    Kind kind = K_TEXT;
    FontId font = F_UI;
    COLORREF fg = col::PAPER;
    bool on_panel = false;   // drawn on the panel colour (the Play card, every other table row)
};
static std::vector<Ctl> g_ctls;
static HWND g_wnd;
static HFONT g_font[F_COUNT];
static wstring g_serif = L"Palatino Linotype";
static int g_page = P_PLAY;
static bool g_loading;           // write_controls() is filling the controls: no change events
static HWND g_combo_hot;         // the dropdown under the mouse
static HWND g_last_focus;
static HICON g_emblem;
static HDC g_head_dc;            // the header's background (pattern, hairline), also behind the caption buttons
static HBITMAP g_head_bmp, g_head_old;

// --screenshot
static wstring g_shot_name;
static std::vector<wstring> g_clip;   // text that did not fit its place, controls that overlap
static int g_fake_focus;             // the control drawn as focused in a screenshot
static bool g_fake_running, g_fake_extract, g_fake_noexe, g_fake_nogame;

static Ctl* find_ctl(int id) {
    for (Ctl& c : g_ctls)
        if (c.id == id) return &c;
    return nullptr;
}
static Ctl* find_ctl(HWND h) {
    for (Ctl& c : g_ctls)
        if (c.h == h) return &c;
    return nullptr;
}
static HWND item(int id) { return GetDlgItem(g_wnd, id); }
static bool has_focus(HWND h) { return GetFocus() == h || (g_shot && g_fake_focus && GetDlgCtrlID(h) == g_fake_focus); }
static bool checked(int id) { return SendMessageW(item(id), BM_GETCHECK, 0, 0) == BST_CHECKED; }
static void check(int id, bool on) { SendMessageW(item(id), BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0); }
static int combo_sel(int id) { return (int)SendMessageW(item(id), CB_GETCURSEL, 0, 0); }
static wstring window_text(HWND h) {
    const int n = GetWindowTextLengthW(h);
    wstring t((size_t)n + 1, L'\0');
    t.resize((size_t)GetWindowTextW(h, t.data(), n + 1));
    return t;
}
static void set_text(int id, const wstring& t) {   // only when it changes (no flicker from the state timer)
    HWND h = item(id);
    if (h && window_text(h) != t) {
        SetWindowTextW(h, t.c_str());
        InvalidateRect(h, nullptr, FALSE);   // an owner-drawn static (the paths) draws it anew
    }
}
static void set_fg(int id, COLORREF c) {
    Ctl* x = find_ctl(id);
    if (x && x->fg != c) {
        x->fg = c;
        InvalidateRect(x->h, nullptr, TRUE);
    }
}
static wstring combo_text(HWND h, int i) {
    if (i < 0) return wstring();
    const LRESULT n = SendMessageW(h, CB_GETLBTEXTLEN, (WPARAM)i, 0);
    if (n == CB_ERR) return wstring();
    wstring t((size_t)n + 1, L'\0');
    const LRESULT got = SendMessageW(h, CB_GETLBTEXT, (WPARAM)i, (LPARAM)t.data());
    t.resize(got == CB_ERR ? 0 : (size_t)got);
    return t;
}

static HBRUSH brush(COLORREF c) {   // a few solid brushes, kept for the life of the process
    static std::vector<std::pair<COLORREF, HBRUSH>> cache;
    for (auto& b : cache)
        if (b.first == c) return b.second;
    cache.emplace_back(c, CreateSolidBrush(c));
    return cache.back().second;
}
static void fill(HDC dc, const RECT& r, COLORREF c) { FillRect(dc, &r, brush(c)); }
static void frame(HDC dc, const RECT& r, COLORREF c, int t = 1) {
    fill(dc, RECT{r.left, r.top, r.right, r.top + t}, c);
    fill(dc, RECT{r.left, r.bottom - t, r.right, r.bottom}, c);
    fill(dc, RECT{r.left, r.top + t, r.left + t, r.bottom - t}, c);
    fill(dc, RECT{r.right - t, r.top + t, r.right, r.bottom - t}, c);
}
static RECT inset(RECT r, int d) {
    InflateRect(&r, -d, -d);
    return r;
}
static RECT lrect(int x, int y, int w, int h) { return RECT{S(x), S(y), S(x + w), S(y + h)}; }   // logical -> pixels
static Gdiplus::Color gp(COLORREF c, BYTE a = 255) { return Gdiplus::Color(a, GetRValue(c), GetGValue(c), GetBValue(c)); }

// Draws text; in a --screenshot run also notes text that does not fit (who: what to call it in the report).
static void text_out(HDC dc, const wstring& t, RECT r, UINT flags, FontId f, COLORREF c, const wchar_t* who = nullptr) {
    HGDIOBJ old = SelectObject(dc, g_font[f]);
    SetTextColor(dc, c);
    SetBkMode(dc, TRANSPARENT);
    if (g_shot && !t.empty()) {
        RECT m = r;
        if (flags & DT_WORDBREAK) m.bottom = m.top + 100000;
        else m.right = m.left + 100000;
        DrawTextW(dc, t.c_str(), -1, &m, (flags | DT_CALCRECT | DT_NOPREFIX) & ~(UINT)(DT_END_ELLIPSIS | DT_PATH_ELLIPSIS));
        if (m.right - m.left > r.right - r.left || m.bottom - m.top > r.bottom - r.top)
            g_clip.push_back(g_shot_name + L": \"" + (who ? who : t.c_str()) + L"\" needs " + num(m.right - m.left) + L"x" +
                             num(m.bottom - m.top) + L" px, has " + num(r.right - r.left) + L"x" + num(r.bottom - r.top));
    }
    DrawTextW(dc, t.c_str(), -1, &r, flags | DT_NOPREFIX);
    SelectObject(dc, old);
}
static int text_width(HDC dc, const wstring& t, FontId f) {
    HGDIOBJ old = SelectObject(dc, g_font[f]);
    SIZE sz{};
    GetTextExtentPoint32W(dc, t.c_str(), (int)t.size(), &sz);
    SelectObject(dc, old);
    return sz.cx;
}

static int CALLBACK font_found(const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM found) {
    *(bool*)found = true;
    return 0;
}
static HFONT make_font(const wstring& face, int tenths_pt, int weight, bool italic) {
    LOGFONTW lf{};
    lf.lfHeight = -MulDiv(tenths_pt, g_dpi, 720);
    lf.lfWeight = weight;
    lf.lfItalic = italic ? TRUE : FALSE;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfOutPrecision = OUT_TT_PRECIS;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcsncpy_s(lf.lfFaceName, face.c_str(), _TRUNCATE);
    return CreateFontIndirectW(&lf);
}
static void make_fonts() {
    static bool looked = false;
    if (!looked) {   // Palatino Linotype comes with Windows; Georgia if it was removed
        looked = true;
        LOGFONTW lf{};
        lf.lfCharSet = DEFAULT_CHARSET;
        wcscpy_s(lf.lfFaceName, L"Palatino Linotype");
        bool found = false;
        HDC dc = GetDC(nullptr);
        EnumFontFamiliesExW(dc, &lf, font_found, (LPARAM)&found, 0);
        ReleaseDC(nullptr, dc);
        if (!found) g_serif = L"Georgia";
    }
    for (HFONT& f : g_font)
        if (f) DeleteObject(f), f = nullptr;
    g_font[F_UI] = make_font(L"Segoe UI", 100, FW_NORMAL, false);
    g_font[F_SMALL] = make_font(L"Segoe UI", 90, FW_NORMAL, false);
    g_font[F_HEAD] = make_font(g_serif, 105, FW_BOLD, false);
    g_font[F_TAB] = make_font(g_serif, 120, FW_NORMAL, false);
    g_font[F_PLAY] = make_font(g_serif, 160, FW_BOLD, false);
    g_font[F_SUMMARY] = make_font(g_serif, 130, FW_NORMAL, false);
    g_font[F_CAPS] = make_font(g_serif, 220, FW_NORMAL, false);
    g_font[F_CAPS_SMALL] = make_font(g_serif, 165, FW_NORMAL, false);
    g_font[F_SUBTITLE] = make_font(g_serif, 125, FW_NORMAL, true);
}

static void load_emblem() {
    if (g_emblem) DestroyIcon(g_emblem);
    g_emblem = nullptr;
    LoadIconWithScaleDown(g_inst, MAKEINTRESOURCEW(1), S(64), S(64), &g_emblem);
}

// A dropdown's closed height: the selection field's height plus the control's own edges.
static void set_combo_height(HWND h, int total) {
    SendMessageW(h, CB_SETITEMHEIGHT, (WPARAM)-1, std::max(8, total - 6));
    RECT r;
    GetWindowRect(h, &r);
    const int got = r.bottom - r.top;
    if (got != total) SendMessageW(h, CB_SETITEMHEIGHT, (WPARAM)-1, std::max(8, total - 6 + (total - got)));
    SendMessageW(h, CB_SETITEMHEIGHT, 0, S(26));
}

static void place(const Ctl& c) {
    // edges from S(x + w) - S(x): neighbours meet exactly at every scale (125%, 150%) instead of overlapping by a pixel
    int x = S(c.x), y = S(c.y), w = S(c.x + c.w) - x, h = S(c.y + c.hh + c.drop) - y;
    if (c.kind == K_CAPTION) {   // flush with the window's 1 px edge, top right
        w = S(46);
        h = S(32);
        x = S(WIN_W) - 1 - w * (c.id == ID_CLOSE ? 1 : 2);
        y = 1;
    }
    SetWindowPos(c.h, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    SendMessageW(c.h, WM_SETFONT, (WPARAM)g_font[c.font], FALSE);
    if (c.kind == K_COMBO) set_combo_height(c.h, S(c.hh));
    if (c.kind == K_TRACK) SendMessageW(c.h, TBM_SETTHUMBLENGTH, (WPARAM)S(20), 0);
}

static LRESULT CALLBACK combo_proc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);

static HWND make(const wchar_t* cls, const wchar_t* text, DWORD style, int id, int page, int x, int y, int w, int h,
                 Kind kind, FontId font, COLORREF fg = col::PAPER, bool on_panel = false, int drop = 0) {
    Ctl c;
    c.id = id;
    c.page = page;
    c.x = x;
    c.y = y;
    c.w = w;
    c.hh = h;
    c.drop = drop;
    c.kind = kind;
    c.font = font;
    c.fg = fg;
    c.on_panel = on_panel;
    c.h = CreateWindowExW(0, cls, text, WS_CHILD | style, 0, 0, 0, 0, g_wnd, (HMENU)(INT_PTR)id, g_inst, nullptr);
    if (kind == K_COMBO) SetWindowSubclass(c.h, combo_proc, 1, 0);
    if (kind == K_TRACK) {
        SendMessageW(c.h, TBM_SETRANGE, FALSE, MAKELPARAM(0, 100));
        SendMessageW(c.h, TBM_SETPAGESIZE, 0, 10);
        SendMessageW(c.h, TBM_SETLINESIZE, 0, 1);
    }
    g_ctls.push_back(c);
    place(c);
    return c.h;
}
static void add_text(int id, int page, const wchar_t* t, int x, int y, int w, int h, FontId f, COLORREF fg, DWORD style = 0,
                     bool panel = false) {
    // WS_GROUP: a static ends the dialog group before it, so the page list's radio group is the five pages only
    make(L"STATIC", t, SS_NOPREFIX | WS_GROUP | style, id, page, x, y, w, h, K_TEXT, f, fg, panel);
}
static void add_label(int id, int page, const wchar_t* t, int y, int h = 28) {   // left of a dropdown (its name for screen readers)
    add_text(id, page, t, PX, y, CX - PX - 8, h, F_UI, col::DIM, SS_CENTERIMAGE);
}
static void add_hint(int id, int page, int x, int y, int w, int h) { add_text(id, page, L"", x, y, w, h, F_SMALL, col::DIM); }
static void add_combo(int id, int page, int y, int items) {
    make(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_VSCROLL | WS_TABSTOP | WS_GROUP, id,
         page, CX, y, CW, 28, K_COMBO, F_UI, col::PAPER, false, items * 26 + 4);
}
static void add_check(int id, int page, const wchar_t* t, int x, int y, int w) {
    make(WC_BUTTONW, t, BS_AUTOCHECKBOX | WS_TABSTOP | WS_GROUP, id, page, x, y, w, 24, K_CHECK, F_UI);
}
static void add_push(int id, int page, const wchar_t* t, int x, int y, int w, int h = 32, bool panel = false) {
    make(WC_BUTTONW, t, BS_PUSHBUTTON | WS_TABSTOP | WS_GROUP, id, page, x, y, w, h, K_PUSH, F_UI, col::PAPER, panel);
}

// The Controls page: what ps2_pad.cpp (PSPadBackend::readState, the code that answers the game's pad reads) does.
enum Sym { SYM_NONE, SYM_DPAD, SYM_STICK, SYM_CROSS, SYM_CIRCLE, SYM_SQUARE, SYM_TRIANGLE };
struct KeyRow { Sym sym; const wchar_t *ps2, *keys, *pad; };
static const KeyRow KEYS[] = {
    {SYM_DPAD, L"D-pad", L"Arrow keys, or W A S D", L"D-pad"},
    {SYM_STICK, L"Left / right stick", L"\u2013", L"Left / right stick"},
    {SYM_CROSS, L"Cross", L"X or Space", L"A"},
    {SYM_CIRCLE, L"Circle", L"C or Esc", L"B"},
    {SYM_SQUARE, L"Square", L"Z or Numpad 0", L"X"},
    {SYM_TRIANGLE, L"Triangle", L"V or Numpad 1", L"Y"},
    {SYM_NONE, L"L1 / R1", L"Q / E", L"LB / RB"},
    {SYM_NONE, L"L2 / R2", L"Left Shift / Right Shift", L"LT / RT"},
    {SYM_NONE, L"L3 / R3", L"\u2013", L"Click left / right stick"},
    {SYM_NONE, L"Start", L"Enter", L"Menu (Start)"},
    {SYM_NONE, L"Select", L"Tab", L"View (Back)"},
};
static const int N_KEYS = (int)(sizeof KEYS / sizeof *KEYS);
static const int KEY_Y = 154, KEY_H = 19, KX0 = PX + 28, KX1 = PX + 182, KX2 = PX + 364;   // the table's rows and columns

static void create_controls() {
    // The window's own minimise / close (no tab stops: Esc closes, Alt+Space has the system menu).
    make(WC_BUTTONW, L"Minimise", BS_PUSHBUTTON, ID_MIN, P_ALL, 0, 0, 46, 32, K_CAPTION, F_UI);
    make(WC_BUTTONW, L"Close", BS_PUSHBUTTON, ID_CLOSE, P_ALL, 0, 0, 46, 32, K_CAPTION, F_UI);
    // The pages: a group of radio buttons (arrow keys move and pick; only the chosen one is a tab stop).
    for (int i = 0; i < P_COUNT; ++i)
        make(WC_BUTTONW, PAGE_NAMES[i], BS_AUTORADIOBUTTON | (i == 0 ? WS_GROUP : 0), ID_TAB + i, P_ALL, 0, HEAD_H + 16 + i * 42,
             NAV_W - 1, 40, K_TAB, F_TAB);

    // --- Play: a card with what PLAY will do (or what is missing), the saves and logs, two folder buttons
    add_text(ID_SUM1, P_PLAY, L"", PX + 20, 146, PR - PX - 40, 48, F_SUMMARY, col::PAPER, 0, true);
    add_text(ID_SUM2, P_PLAY, L"", PX + 20, 198, PR - PX - 40, 36, F_SMALL, col::DIM, 0, true);
    add_text(ID_NOTICE_T, P_PLAY, L"", PX + 20, 134, PR - PX - 40, 26, F_SUMMARY, col::PAPER, SS_CENTERIMAGE, true);
    add_text(ID_NOTICE_B, P_PLAY, L"", PX + 20, 160, PR - PX - 40, 52, F_SMALL, col::DIM, 0, true);
    // not built: SETUP.bat (it extracts the disc too); built but the game files are missing: extract them
    add_push(ID_SETUP, P_PLAY, L"Set up the game (SETUP.bat)\u2026", PX + 20, 214, 236, 30, true);
    add_push(ID_EXTRACT, P_PLAY, L"Extract from my disc image\u2026", PX + 20, 214, 236, 30, true);
    add_text(ID_SAVES_L, P_PLAY, L"Saves", PX, 266, 56, 20, F_HEAD, col::GOLD, SS_CENTERIMAGE);
    add_text(ID_SAVES_P, P_PLAY, L"", PX + 60, 266, PR - PX - 60, 20, F_UI, col::PAPER, SS_OWNERDRAW);   // draw_path
    add_text(ID_LOGS_L, P_PLAY, L"Logs", PX, 290, 56, 20, F_HEAD, col::GOLD, SS_CENTERIMAGE);
    add_text(ID_LOGS_P, P_PLAY, L"", PX + 60, 290, PR - PX - 60, 20, F_UI, col::PAPER, SS_CENTERIMAGE | SS_ENDELLIPSIS);
    add_push(ID_OPEN_SAVES, P_PLAY, L"Open saves folder", PX, 324, 170, 32);
    add_push(ID_OPEN_LOGS, P_PLAY, L"Open logs folder", PX + 182, 324, 170, 32);
    add_text(ID_PLAY_HINT, P_PLAY,
             L"In the game, F11 switches fullscreen / window, Esc goes back (Circle) and Alt+F4 or the window's close "
             L"button quits. Keys and pad buttons: the Controls page.",
             PX, 372, PR - PX, 34, F_SMALL, col::DIM);

    // --- Display
    add_label(ID_PICTURE_L, P_DISPLAY, L"Picture", 130);
    add_combo(ID_PICTURE, P_DISPLAY, 130, 3);
    add_label(ID_RES_L, P_DISPLAY, L"Resolution", 166);
    add_combo(ID_RES, P_DISPLAY, 166, 7);
    add_hint(ID_RES_HINT, P_DISPLAY, CX, 197, PR - CX, 18);
    add_label(ID_WINDOW_L, P_DISPLAY, L"Window size", 222);
    add_combo(ID_WINDOW, P_DISPLAY, 222, 4);
    add_check(ID_FULLSCREEN, P_DISPLAY, L"Start in fullscreen (F11 switches in the game)", CX, 258, PR - CX);
    add_check(ID_SMOOTH, P_DISPLAY, L"Smooth motion", CX, 288, PR - CX);
    add_hint(ID_SMOOTH_HINT, P_DISPLAY, CX + 26, 312, PR - CX - 26, 36);
    add_check(ID_SHARP, P_DISPLAY, L"Sharp pixels (nearest-neighbour scaling)", CX, 350, PR - CX);

    // --- Sound
    add_label(ID_VOLUME_L, P_SOUND, L"Volume", 130, 32);
    make(TRACKBAR_CLASSW, L"Volume", WS_TABSTOP | WS_GROUP | TBS_HORZ | TBS_NOTICKS | TBS_BOTH | TBS_FIXEDLENGTH, ID_VOLUME,
         P_SOUND, CX - 6, 130, CW, 32, K_TRACK, F_UI);
    add_text(ID_VOLUME_V, P_SOUND, L"", CX + CW + 2, 130, 60, 32, F_UI, col::PAPER, SS_CENTERIMAGE);
    add_check(ID_MUTE, P_SOUND, L"Mute (no sound at all)", CX, 174, PR - CX);
    add_hint(ID_SOUND_HINT, P_SOUND, CX, 206, PR - CX, 34);

    // --- Controls: a read-only table (static text, so a screen reader reads it cell by cell)
    add_text(ID_KEYS + 0, P_CONTROLS, L"PS2", KX0, 128, KX1 - KX0 - 8, 22, F_HEAD, col::GOLD, SS_CENTERIMAGE);
    add_text(ID_KEYS + 1, P_CONTROLS, L"Keyboard", KX1, 128, KX2 - KX1 - 8, 22, F_HEAD, col::GOLD, SS_CENTERIMAGE);
    add_text(ID_KEYS + 2, P_CONTROLS, L"Game pad (Xbox layout)", KX2, 128, PR - KX2, 22, F_HEAD, col::GOLD, SS_CENTERIMAGE);
    for (int r = 0; r < N_KEYS; ++r) {
        const int y = KEY_Y + r * KEY_H, id = ID_KEYS + 3 + r * 3;
        const bool stripe = r % 2 == 1;
        add_text(id, P_CONTROLS, KEYS[r].ps2, KX0, y, KX1 - KX0, KEY_H, F_UI, col::DIM, SS_CENTERIMAGE, stripe);
        add_text(id + 1, P_CONTROLS, KEYS[r].keys, KX1, y, KX2 - KX1, KEY_H, F_UI, col::PAPER, SS_CENTERIMAGE, stripe);
        add_text(id + 2, P_CONTROLS, KEYS[r].pad, KX2, y, PR - KX2, KEY_H, F_UI, col::PAPER, SS_CENTERIMAGE, stripe);
    }
    add_text(ID_KEYS_OTHER, P_CONTROLS,
             L"F11  fullscreen or window     \u00b7     Alt+F4  quits the game     \u00b7     F1  developer panel",
             PX, 372, PR - PX, 18, F_SMALL, col::PAPER, SS_CENTERIMAGE);
    // with a pad, ps2_pad.cpp reads no keys at all (Esc included); F11 (the run loop), F1 (the panel) and Alt+F4 (the
    // window) are not pad keys
    add_text(ID_KEYS_NOTE, P_CONTROLS,
             L"With a game pad connected only the pad is read (the first one); F11, F1 and Alt+F4 still work.", PX, 392,
             PR - PX, 18, F_SMALL, col::DIM, SS_CENTERIMAGE);

    // --- Advanced
    add_label(ID_RENDER_L, P_ADVANCED, L"Renderer", 130);
    add_combo(ID_RENDER, P_ADVANCED, 130, 2);
    add_hint(ID_RENDER_HINT, P_ADVANCED, CX, 161, PR - CX, 36);
    add_label(ID_AFTER_L, P_ADVANCED, L"After starting", 202);
    add_combo(ID_AFTER, P_ADVANCED, 202, 2);
    add_hint(ID_AFTER_HINT, P_ADVANCED, CX, 233, PR - CX, 36);
    add_push(ID_SHORTCUT, P_ADVANCED, L"Create a desktop shortcut", CX, 276, 198, 32);
    add_push(ID_RESET, P_ADVANCED, L"Reset settings to defaults", CX + 210, 276, 198, 32);
    add_text(ID_FOLDER_L, P_ADVANCED, L"Game folder", PX, 336, CX - PX - 8, 20, F_UI, col::DIM, SS_CENTERIMAGE);
    add_text(ID_FOLDER_P, P_ADVANCED, g_root.c_str(), CX, 336, PR - CX, 20, F_UI, col::PAPER, SS_OWNERDRAW);   // draw_path
    add_text(ID_INI_L, P_ADVANCED, L"Settings", PX, 360, CX - PX - 8, 20, F_UI, col::DIM, SS_CENTERIMAGE);
    add_text(ID_INI_P, P_ADVANCED, g_ini.c_str(), CX, 360, PR - CX, 20, F_UI, col::PAPER, SS_OWNERDRAW);   // draw_path

    // --- The footer: the status line and PLAY (Enter presses it; created last: the end of the tab order)
    make(L"STATIC", L"", SS_OWNERDRAW | SS_NOPREFIX | WS_GROUP, ID_STATUS, P_ALL, 24, 430, 512, 60, K_STATUS, F_UI);
    make(WC_BUTTONW, L"PLAY", BS_DEFPUSHBUTTON | WS_TABSTOP | WS_GROUP, ID_PLAY, P_ALL, PR - 180, 434, 180, 48, K_PLAY, F_PLAY);
}

// ---------------------------------------------------------------------------------------------
// State: what PLAY would do now
// ---------------------------------------------------------------------------------------------
enum Block { B_NONE, B_RUNNING, B_EXTRACTING, B_NOEXE, B_NOGAME };
static Block g_block = B_NONE;
static bool g_have_exe, g_have_game;
static HANDLE g_game;                // the game we started
static int g_status_kind;            // 0 ready (a gold mark), 1 something is missing (crimson), 2 busy (dim)
static wstring g_flash;              // a short message in the status line (shortcut made, ...)
static int g_flash_kind;             // its mark, as g_status_kind

struct Extraction {
    HANDLE proc = nullptr, job = nullptr, out = nullptr;
    wstring part, manual;   // part: the folder it extracts into (game\.extracting)
    std::string text;
    DWORD code = 0;
};
static Extraction* g_extract;        // tools\extract_iso.py running
static int g_extract_mb = -1, g_extract_total_mb;

static bool notice_shown() { return g_block == B_NOEXE || g_block == B_NOGAME || g_block == B_EXTRACTING; }

static bool ctl_wanted(const Ctl& c) {
    if (c.page != P_ALL && c.page != g_page) return false;
    switch (c.id) {
    case ID_SUM1:
    case ID_SUM2: return !notice_shown();
    case ID_NOTICE_T:
    case ID_NOTICE_B: return notice_shown();
    case ID_SETUP: return g_block == B_NOEXE;
    case ID_EXTRACT: return g_block == B_NOGAME;
    }
    return true;
}
static HWND tab_of_page() { return item(ID_TAB + g_page); }
static void apply_visibility() {
    HWND f = GetFocus();
    for (const Ctl& c : g_ctls) {
        const bool want = ctl_wanted(c), vis = (GetWindowLongW(c.h, GWL_STYLE) & WS_VISIBLE) != 0;
        if (want != vis) ShowWindow(c.h, want ? SW_SHOWNA : SW_HIDE);
    }
    if (f && IsChild(g_wnd, f) && (!IsWindowVisible(f) || !IsWindowEnabled(f))) SetFocus(tab_of_page());
}

static wstring size_text(WinSize s) { return num(s.w) + L"x" + num(s.h); }
static wstring hz_text() { return num(g_mon.hz) + L" Hz"; }
// Parts joined with " \u00b7 ", a line break instead where the next part would not fit the control (never inside a part).
static wstring join_parts(const std::vector<wstring>& parts, int id, FontId f) {
    RECT r{};
    GetClientRect(item(id), &r);
    HDC dc = CreateCompatibleDC(nullptr);
    HGDIOBJ old = SelectObject(dc, g_font[f]);
    wstring out, line;
    for (const wstring& p : parts) {
        const wstring tryline = line.empty() ? p : line + L" \u00b7 " + p;
        SIZE sz{};
        GetTextExtentPoint32W(dc, tryline.c_str(), (int)tryline.size(), &sz);
        if (!line.empty() && sz.cx > r.right) {
            out += line + L"\n";
            line = p;
        } else line = tryline;
    }
    SelectObject(dc, old);
    DeleteDC(dc);
    return out + line;
}
static std::vector<wstring> summary_parts1(const Settings& s) {
    std::vector<wstring> v{s.picture == 0 ? L"4:3" : s.picture == 1 ? L"16:9" : L"16:9, cropped to narrow paintings"};
    if (s.cpu) {
        v.push_back(L"CPU renderer at the PS2's own 512x448");
        return v;
    }
    const int n = s.scale ? s.scale : auto_scale();
    v.push_back(num(n) + L"x (" + num(512 * n) + L"x" + num(448 * n) +
                (s.scale ? wstring(L")") : L" on the main " + num(g_mon.w) + L"x" + num(g_mon.h) + L" monitor)"));
    v.push_back(!s.smooth ? wstring(L"smooth motion off")
                : g_mon.hz > 61 ? L"smooth motion on (" + hz_text() + L")"
                                : L"smooth motion on (no effect at " + hz_text() + L")");
    return v;
}
static std::vector<wstring> summary_parts2(const Settings& s) {
    const WinSize w = shown_window(s);
    const wchar_t* which = chosen_window(s).w ? L" window" : fits(default_size(s.picture)) ? L" window (the default)"
                                                                                           : L" window (fits the screen)";
    std::vector<wstring> v{s.fullscreen ? L"Fullscreen (F11: a " + size_text(w) + L" window)" : L"A " + size_text(w) + which};
    v.push_back(s.mute || g_test ? wstring(L"muted") : L"volume " + num(s.volume) + L"%");
    v.push_back(s.sharp ? L"sharp pixels" : L"smooth scaling");
    v.push_back(s.cpu ? L"software renderer" : L"GPU renderer");
    if (g_test) v.push_back(L"test profile");
    return v;
}

static void update_status() {
    wstring t;
    int kind = 0;
    switch (g_block) {
    case B_RUNNING:
        t = L"The game is running. PLAY is available again when it closes.";
        kind = 2;
        break;
    case B_EXTRACTING:
        t = g_extract_mb < 0 ? wstring(L"Extracting your disc image\u2026")
                             : L"Extracting your disc image\u2026 " + with_commas(g_extract_mb) + L" of " +
                                   with_commas(g_extract_total_mb) + L" MB";
        kind = 2;
        break;
    case B_NOEXE:
        t = L"Not built yet: run SETUP.bat (Play page) with your disc image.";
        kind = 1;
        break;
    case B_NOGAME:
        t = L"Game files missing: extract them from your disc image (Play page).";
        kind = 1;
        break;
    default: {
        const WinSize w = shown_window(g_set);
        t = g_set.fullscreen ? L"PLAY starts the game in fullscreen; F11 switches to a " + size_text(w) + L" window."
                             : L"PLAY starts the game in a " + size_text(w) + L" window; F11 switches to fullscreen.";
        if (g_test) t += L" Test profile: always muted, saves in run\\mc0_test.";
    }
    }
    if (!g_flash.empty()) {
        t = g_flash;
        kind = g_flash_kind;
    }
    HWND st = item(ID_STATUS);
    if (window_text(st) != t || g_status_kind != kind) {
        g_status_kind = kind;
        SetWindowTextW(st, t.c_str());
        InvalidateRect(st, nullptr, FALSE);
    }
}

static const int CARD_Y = 128, CARD_H = 124;   // the Play page's card (logical px)

// The summary's two texts as one block, centred in the card whether the first one takes one line or two.
static void centre_summary() {
    HWND a = item(ID_SUM1), b = item(ID_SUM2);
    RECT ra{}, rb{};
    GetClientRect(a, &ra);
    GetClientRect(b, &rb);
    HDC dc = CreateCompatibleDC(nullptr);
    auto height = [&](HWND h, FontId f, LONG w) {
        HGDIOBJ old = SelectObject(dc, g_font[f]);
        RECT m{0, 0, w, 100000};
        const wstring t = window_text(h);
        DrawTextW(dc, t.empty() ? L" " : t.c_str(), -1, &m, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
        SelectObject(dc, old);
        return (int)(m.bottom - m.top);
    };
    const int h1 = height(a, F_SUMMARY, ra.right), h2 = height(b, F_SMALL, rb.right);
    DeleteDC(dc);
    const int gap = S(6), top = S(CARD_Y) + (S(CARD_Y + CARD_H) - S(CARD_Y) - (h1 + gap + h2)) / 2;
    SetWindowPos(a, nullptr, S(PX + 20), top, ra.right, h1 + 1, SWP_NOZORDER | SWP_NOACTIVATE);
    SetWindowPos(b, nullptr, S(PX + 20), top + h1 + gap, rb.right, h2 + 1, SWP_NOZORDER | SWP_NOACTIVATE);
}

static void update_play_texts() {
    set_text(ID_SUM1, join_parts(summary_parts1(g_set), ID_SUM1, F_SUMMARY));
    set_text(ID_SUM2, join_parts(summary_parts2(g_set), ID_SUM2, F_SMALL));
    centre_summary();
    wstring title, body;
    if (g_block == B_EXTRACTING) {
        title = L"Extracting your disc image\u2026";
        // PLAY unlocks only when the runtime is built too (extracting is offered without it)
        body = g_extract_mb < 0 ? wstring(L"Starting tools\\extract_iso.py.")
                                : with_commas(g_extract_mb) + L" of " + with_commas(g_extract_total_mb) +
                                      L" MB written to the game folder. This takes a few minutes" +
                                      (g_have_exe ? L"; PLAY unlocks when it is done." : L".");
    } else if (g_block == B_NOEXE) {
        title = L"Not built yet";
        body = L"SETUP.bat builds the game from your own disc image (SLUS-21431): it extracts the game files, "
               L"recompiles the code and builds it, in about 15 to 40 minutes the first time.";
    } else if (g_block == B_NOGAME) {
        title = L"Game files missing";
        body = L"game\\SLUS_214.31 is not there. Extract your own disc image (SLUS-21431) into the game folder, or run "
               L"SETUP.bat with it (it extracts the game files too).";
    }
    set_text(ID_NOTICE_T, title);
    set_text(ID_NOTICE_B, body);
    set_text(ID_SAVES_P, saves_dir());
    set_text(ID_LOGS_P, g_test ? L"logs\\launcher_test_err.txt and _out.txt (test profile)"
                               : L"logs\\play_err.txt and play_out.txt: include them with bug reports");
}

static void refresh_state() {
    g_have_exe = !g_fake_noexe && is_file(exe_path());
    g_have_game = !g_fake_nogame && is_file(elf_path());
    const bool running = g_game || g_fake_running || process_running(GAME_EXE);
    const Block b = running ? B_RUNNING : (g_extract || g_fake_extract) ? B_EXTRACTING : !g_have_exe ? B_NOEXE
                  : !g_have_game ? B_NOGAME : B_NONE;
    const bool changed = b != g_block;
    g_block = b;
    HWND play = item(ID_PLAY);
    const bool enable = b == B_NONE;
    if (enable != (IsWindowEnabled(play) != FALSE)) {
        if (!enable && GetFocus() == play) SetFocus(tab_of_page());
        EnableWindow(play, enable);
    }
    update_play_texts();
    update_status();
    apply_visibility();
    if (changed && g_page == P_PLAY) InvalidateRect(g_wnd, nullptr, FALSE);   // the card's accent colour
}

static void flash(const wstring& t, int kind = 0) {   // kind: the mark, 0 gold (done), 1 crimson (still missing)
    g_flash = t;
    g_flash_kind = kind;
    update_status();
    if (!g_shot) SetTimer(g_wnd, T_FLASH, 5000, nullptr);
}

// ---------------------------------------------------------------------------------------------
// Controls <-> settings
// ---------------------------------------------------------------------------------------------
static void fill_combo(int id, const std::vector<wstring>& items, int sel) {
    HWND c = item(id);
    SendMessageW(c, CB_RESETCONTENT, 0, 0);
    for (const wstring& t : items) SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)t.c_str());
    SendMessageW(c, CB_SETCURSEL, (WPARAM)sel, 0);
}
static void fill_resolution(int sel) {
    std::vector<wstring> v{L"Auto (" + num(auto_scale()) + L"x on the main monitor)", L"1x (PS2, 512x448)"};
    for (int n = 2; n <= 6; ++n) v.push_back(num(n) + L"x (" + num(512 * n) + L"x" + num(448 * n) + L")");
    fill_combo(ID_RES, v, sel);
}
static void fill_windows(int picture, int w, int h) {
    HWND c = item(ID_WINDOW);
    SendMessageW(c, CB_RESETCONTENT, 0, 0);
    const wstring def = (fits(default_size(picture)) ? L"Default (" : L"Fit the screen (") + size_text(base_size(picture)) + L")";
    LRESULT i = SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)def.c_str());
    SendMessageW(c, CB_SETITEMDATA, (WPARAM)i, 0);
    LRESULT sel = 0;
    for (const WinSize& s : window_sizes(picture)) {
        i = SendMessageW(c, CB_ADDSTRING, 0, (LPARAM)size_text(s).c_str());
        SendMessageW(c, CB_SETITEMDATA, (WPARAM)i, MAKELPARAM(s.h, s.w));
        if (s.w == w && s.h == h) sel = i;
    }
    SendMessageW(c, CB_SETCURSEL, (WPARAM)sel, 0);
}

static void update_dependent() {
    const Settings& s = g_set;
    EnableWindow(item(ID_RES), !s.cpu);
    EnableWindow(item(ID_SMOOTH), !s.cpu);
    set_fg(ID_RES_L, s.cpu ? col::OFF : col::DIM);
    const wchar_t* needs_gpu = L"Needs the GPU renderer (Advanced \u203a Renderer).";
    set_text(ID_RES_HINT, s.cpu ? needs_gpu : L"Higher costs GPU time; the 2D art (backgrounds, text) stays as on the PS2.");
    const wstring what = L"In-between pictures between the game's 60 frames, about 10 ms more delay. ";
    set_text(ID_SMOOTH_HINT, s.cpu ? wstring(needs_gpu)
                                   : what + (g_mon.hz > 61 ? L"Main monitor: " + hz_text() + L"."
                                                           : hz_text() + L" main monitor: no effect."));
    set_text(ID_VOLUME_V, num(s.volume) + L"%");
    set_text(ID_SOUND_HINT, g_test ? L"Test profile: the game always starts muted."
                                   : L"The volume scales all of the game's sound; 100% is the game's own level.");
    set_text(ID_RENDER_HINT, L"Higher resolutions and smooth motion need the GPU renderer. The CPU one is for when the "
                             L"GPU one shows problems.");
    set_text(ID_AFTER_HINT, s.keep_open ? L"The launcher stays open while you play."
                                        : L"The launcher hides while you play and closes with the game; it comes back "
                                          L"if the game stops with an error.");
    for (int id : {ID_RES, ID_PICTURE, ID_WINDOW, ID_RENDER, ID_AFTER}) InvalidateRect(item(id), nullptr, FALSE);
    InvalidateRect(item(ID_VOLUME), nullptr, FALSE);
    update_play_texts();
    update_status();
}

// window_picked: the Window size dropdown itself changed.
static void read_controls(bool window_picked = false) {
    if (g_loading) return;
    Settings& s = g_set;
    s.picture = std::clamp(combo_sel(ID_PICTURE), 0, 2);
    s.scale = std::clamp(combo_sel(ID_RES), 0, 6);
    const LRESULT wd = SendMessageW(item(ID_WINDOW), CB_GETITEMDATA, (WPARAM)combo_sel(ID_WINDOW), 0);
    const int pw = wd == CB_ERR ? 0 : HIWORD(wd), ph = wd == CB_ERR ? 0 : LOWORD(wd);
    // The dropdown also shows Default when the saved size is not offered here (a smaller monitor, the other picture):
    // the saved size stays then, for when it is offered again, unless Default itself was picked.
    if (pw || window_picked) {
        s.win_w = pw;
        s.win_h = ph;
    }
    s.fullscreen = checked(ID_FULLSCREEN);
    s.smooth = checked(ID_SMOOTH);
    s.sharp = checked(ID_SHARP);
    s.volume = std::clamp((int)SendMessageW(item(ID_VOLUME), TBM_GETPOS, 0, 0), 0, 100);
    s.mute = checked(ID_MUTE);
    s.cpu = combo_sel(ID_RENDER) == 1;
    s.keep_open = combo_sel(ID_AFTER) == 1;
}
static void write_controls() {
    g_loading = true;
    const Settings& s = g_set;
    // PS2X_WIDESCREEN_FIT crops the picture to a painting narrower than 16:9 (side bars); the painting stays whole
    fill_combo(ID_PICTURE, {L"4:3 (original)", L"16:9 widescreen", L"16:9, crop to narrow paintings"}, s.picture);
    fill_resolution(s.scale);
    fill_windows(s.picture, s.win_w, s.win_h);
    check(ID_FULLSCREEN, s.fullscreen);
    check(ID_SMOOTH, s.smooth);
    check(ID_SHARP, s.sharp);
    SendMessageW(item(ID_VOLUME), TBM_SETPOS, TRUE, s.volume);
    check(ID_MUTE, s.mute);
    fill_combo(ID_RENDER, {L"GPU (OpenGL 3.3)", L"CPU (software, slow)"}, s.cpu ? 1 : 0);
    fill_combo(ID_AFTER, {L"Close the launcher", L"Keep it open"}, s.keep_open ? 1 : 0);
    g_loading = false;
    update_dependent();
}
static void on_changed(int id) {
    if (g_loading) return;
    if (id == ID_PICTURE) fill_windows(std::clamp(combo_sel(ID_PICTURE), 0, 2), g_set.win_w, g_set.win_h);
    read_controls(id == ID_WINDOW);
    save_settings();   // every change is saved at once (closing the window saves nothing more)
    update_dependent();
}

// ---------------------------------------------------------------------------------------------
// Pages
// ---------------------------------------------------------------------------------------------
static void show_page(int p) {
    g_page = p;
    for (int i = 0; i < P_COUNT; ++i) {
        HWND t = item(ID_TAB + i);
        SendMessageW(t, BM_SETCHECK, i == p ? BST_CHECKED : BST_UNCHECKED, 0);
        LONG st = GetWindowLongW(t, GWL_STYLE);
        st = i == p ? (st | WS_TABSTOP) : (st & ~WS_TABSTOP);
        SetWindowLongW(t, GWL_STYLE, st);
    }
    apply_visibility();
    InvalidateRect(g_wnd, nullptr, FALSE);
}

// ---------------------------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------------------------
// The header's background: ink, a faint seigaiha (wave) pattern on the right fading out towards the title, a hairline.
static void build_header_cache() {
    if (g_head_dc) {
        SelectObject(g_head_dc, g_head_old);
        DeleteObject(g_head_bmp);
        DeleteDC(g_head_dc);
    }
    const int w = S(WIN_W), h = S(HEAD_H);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    g_head_bmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    g_head_dc = CreateCompatibleDC(nullptr);
    g_head_old = (HBITMAP)SelectObject(g_head_dc, g_head_bmp);
    fill(g_head_dc, RECT{0, 0, w, h}, col::INK);
    {
        Gdiplus::Graphics g(g_head_dc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        const float R = (float)S(17), x0 = (float)w * 0.5f, fw = (float)w, fh = (float)h;
        g.SetClip(Gdiplus::RectF(x0, 0.f, fw - x0, fh));
        Gdiplus::SolidBrush ink(gp(col::INK));
        Gdiplus::Pen pen(gp(col::GOLD, 40), std::max(1.f, (float)S(10) / 10.f));
        int row = 0;
        for (float y = -R; y < fh + R; y += R / 2, ++row)
            for (float x = x0 - 2 * R + ((row & 1) ? R : 0.f); x < fw + 2 * R; x += 2 * R) {
                g.FillEllipse(&ink, x - R, y - R, 2 * R, 2 * R);
                for (float k : {1.f, 0.75f, 0.5f, 0.25f}) g.DrawEllipse(&pen, x - k * R, y - k * R, 2 * k * R, 2 * k * R);
            }
        const float x1 = fw * 0.88f;
        Gdiplus::LinearGradientBrush fade(Gdiplus::PointF(x0 - 1, 0.f), Gdiplus::PointF(x1, 0.f), gp(col::INK, 255), gp(col::INK, 0));
        g.FillRectangle(&fade, x0 - 1, 0.f, x1 - x0 + 1, fh);
    }
    fill(g_head_dc, RECT{0, h - 1, w, h}, col::LINE);
}

// "Raidou Kuzunoha" in small capitals: the first letter of each word tall, the rest smaller, letter-spaced.
static int draw_caps(HDC dc, int x, int base, const wchar_t* text, FontId big, FontId little, int spacing, bool draw = true) {
    const UINT align = SetTextAlign(dc, TA_BASELINE | TA_LEFT | TA_NOUPDATECP);
    const int x0 = x;
    bool word_start = true;
    for (const wchar_t* p = text; *p; ++p) {
        SIZE sz{};
        if (*p == L' ') {
            SelectObject(dc, g_font[little]);
            GetTextExtentPoint32W(dc, L" ", 1, &sz);
            x += sz.cx + spacing;
            word_start = true;
            continue;
        }
        const wchar_t ch = (wchar_t)towupper(*p);
        SelectObject(dc, g_font[word_start ? big : little]);
        if (draw) TextOutW(dc, x, base, &ch, 1);
        GetTextExtentPoint32W(dc, &ch, 1, &sz);
        x += sz.cx + spacing;
        word_start = false;
    }
    SetTextAlign(dc, align);
    return x - spacing - x0;
}

static void draw_symbol(Gdiplus::Graphics& g, Sym sym, float cx, float cy) {
    const float r = (float)S(6), w = std::max(1.3f, (float)S(16) / 10.f);
    switch (sym) {
    case SYM_CROSS: {
        Gdiplus::Pen p(gp(RGB(0x8F, 0xB5, 0xE3)), w);
        g.DrawLine(&p, cx - r * .8f, cy - r * .8f, cx + r * .8f, cy + r * .8f);
        g.DrawLine(&p, cx - r * .8f, cy + r * .8f, cx + r * .8f, cy - r * .8f);
        break;
    }
    case SYM_CIRCLE: {
        Gdiplus::Pen p(gp(RGB(0xE3, 0x7D, 0x87)), w);
        g.DrawEllipse(&p, cx - r * .85f, cy - r * .85f, r * 1.7f, r * 1.7f);
        break;
    }
    case SYM_SQUARE: {
        Gdiplus::Pen p(gp(RGB(0xD9, 0x9B, 0xC9)), w);
        g.DrawRectangle(&p, cx - r * .75f, cy - r * .75f, r * 1.5f, r * 1.5f);
        break;
    }
    case SYM_TRIANGLE: {
        Gdiplus::Pen p(gp(RGB(0x7F, 0xC9, 0xA8)), w);
        p.SetLineJoin(Gdiplus::LineJoinRound);
        const Gdiplus::PointF pts[] = {{cx, cy - r * .9f}, {cx + r * .95f, cy + r * .75f}, {cx - r * .95f, cy + r * .75f}};
        g.DrawPolygon(&p, pts, 3);
        break;
    }
    case SYM_DPAD: {
        Gdiplus::SolidBrush b(gp(col::DIM));
        const float a = r * .95f, t = r * .36f;
        g.FillRectangle(&b, cx - t, cy - a, 2 * t, 2 * a);
        g.FillRectangle(&b, cx - a, cy - t, 2 * a, 2 * t);
        break;
    }
    case SYM_STICK: {
        Gdiplus::Pen p(gp(col::DIM), w);
        g.DrawEllipse(&p, cx - r * .85f, cy - r * .85f, r * 1.7f, r * 1.7f);
        Gdiplus::SolidBrush b(gp(col::DIM));
        g.FillEllipse(&b, cx - r * .35f, cy - r * .35f, r * .7f, r * .7f);
        break;
    }
    case SYM_NONE: break;
    }
}

static void paint_page(HDC dc) {
    switch (g_page) {
    case P_PLAY: {   // the card: gold accent when ready, crimson when something is missing
        const RECT card = lrect(PX, CARD_Y, PR - PX, CARD_H);
        fill(dc, card, col::PANEL);
        frame(dc, card, col::LINE);
        fill(dc, RECT{card.left, card.top, card.left + S(3), card.bottom}, notice_shown() && g_block != B_EXTRACTING ? col::RED : col::GOLD);
        if (g_block == B_EXTRACTING && g_extract_mb >= 0 && g_extract_total_mb > 0) {   // how far: a gold rule on a hairline
            const RECT bar = lrect(PX + 20, CARD_Y + CARD_H - 28, PR - PX - 40, 4);
            fill(dc, bar, col::LINE);
            const int done = (int)((long long)(bar.right - bar.left) * std::min(g_extract_mb, g_extract_total_mb) / g_extract_total_mb);
            fill(dc, RECT{bar.left, bar.top, bar.left + done, bar.bottom}, col::GOLD);
        }
        break;
    }
    case P_CONTROLS: {
        fill(dc, RECT{S(PX), S(KEY_Y) - 2, S(PR), S(KEY_Y) - 1}, col::GOLD_DIM);
        for (int r = 1; r < N_KEYS; r += 2) fill(dc, lrect(PX, KEY_Y + r * KEY_H, PR - PX, KEY_H), col::PANEL);
        fill(dc, RECT{S(PX), S(KEY_Y + N_KEYS * KEY_H) + 1, S(PR), S(KEY_Y + N_KEYS * KEY_H) + 2}, col::LINE);
        Gdiplus::Graphics g(dc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        for (int r = 0; r < N_KEYS; ++r)
            draw_symbol(g, KEYS[r].sym, (float)S(PX + 12), (float)S(KEY_Y + r * KEY_H) + (float)S(KEY_H) / 2.f);
        break;
    }
    case P_ADVANCED: fill(dc, RECT{S(PX), S(324), S(PR), S(324) + 1}, col::LINE); break;
    }
}

static void paint_window(HDC dc) {
    const int w = S(WIN_W), h = S(WIN_H);
    const RECT rc{0, 0, w, h};
    fill(dc, rc, col::INK);
    if (g_head_dc) BitBlt(dc, 0, 0, w, S(HEAD_H), g_head_dc, 0, 0, SRCCOPY);
    if (g_emblem) DrawIconEx(dc, S(26), S(23), g_emblem, S(64), S(64), 0, nullptr, DI_NORMAL);
    SetBkMode(dc, TRANSPARENT);
    HGDIOBJ old = SelectObject(dc, g_font[F_UI]);
    SetTextColor(dc, col::GOLD);
    const int tx = S(108);
    draw_caps(dc, tx, S(51), L"Raidou Kuzunoha", F_CAPS, F_CAPS_SMALL, S(2));
    const UINT align = SetTextAlign(dc, TA_BASELINE | TA_LEFT);
    SelectObject(dc, g_font[F_SUBTITLE]);
    SetTextColor(dc, col::PAPER);
    TextOutW(dc, tx + S(1), S(75), L"vs. the Soulless Army", 21);
    SelectObject(dc, g_font[F_SMALL]);
    SetTextColor(dc, col::DIM);
    const wchar_t* line3 = L"Devil Summoner \u00b7 PC port";
    TextOutW(dc, tx + S(1), S(96), line3, (int)wcslen(line3));
    SetTextAlign(dc, align);
    if (g_test) {   // TEST PROFILE, crimson, under the caption buttons
        const int tw = draw_caps(dc, 0, 0, L"Test profile", F_HEAD, F_HEAD, S(1), false);
        const RECT box{w - S(24) - tw - S(20), S(62), w - S(24), S(88)};
        fill(dc, box, col::RED);
        SetTextColor(dc, col::PAPER);
        draw_caps(dc, box.left + S(10), S(80), L"Test profile", F_HEAD, F_HEAD, S(1));
    }
    // the list of pages, the footer
    fill(dc, RECT{0, S(HEAD_H), S(NAV_W) - 1, S(FOOT_Y)}, col::PANEL);
    fill(dc, RECT{S(NAV_W) - 1, S(HEAD_H), S(NAV_W), S(FOOT_Y)}, col::LINE);
    fill(dc, RECT{0, S(FOOT_Y), w, S(FOOT_Y) + 1}, col::LINE);
    paint_page(dc);
    frame(dc, rc, col::LINE);   // the window's edge
    SelectObject(dc, old);
}

// Buttons, check boxes, the page list and the caption buttons, drawn through custom draw (NM_CUSTOMDRAW): the
// controls stay real BUTTON controls.
static void draw_button(const Ctl& c, const NMCUSTOMDRAW* cd) {
    HWND h = c.h;
    HDC dc = cd->hdc;
    RECT r;
    GetClientRect(h, &r);
    const bool off = !IsWindowEnabled(h);
    const bool hot = (cd->uItemState & CDIS_HOT) && !off;
    const bool down = (cd->uItemState & CDIS_SELECTED) && !off;
    const bool focus = has_focus(h);
    const bool on = SendMessageW(h, BM_GETCHECK, 0, 0) == BST_CHECKED;
    const wstring t = window_text(h);
    const int px1 = std::max(1, S(1));
    switch (c.kind) {
    case K_TAB: {
        fill(dc, r, on ? col::TAB_ON : hot ? col::TAB_HOT : col::PANEL);
        if (on) fill(dc, RECT{r.left, r.top, r.left + S(3), r.bottom}, col::GOLD);
        RECT tr = r;
        tr.left += S(28);
        text_out(dc, t, tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE, F_TAB, on ? col::GOLD : hot ? col::PAPER : col::DIM);
        if (focus) frame(dc, inset(r, S(3)), col::GOLD_DIM, px1);
        break;
    }
    case K_CHECK: {
        fill(dc, r, c.on_panel ? col::PANEL : col::INK);
        const int b = S(16);
        const RECT box{r.left + px1, (r.top + r.bottom - b) / 2, r.left + px1 + b, (r.top + r.bottom - b) / 2 + b};
        fill(dc, box, on ? (off ? col::OFF : col::GOLD) : col::FIELD);
        frame(dc, box, off ? col::OFF : (hot || focus) ? col::GOLD : col::GOLD_DIM, px1);
        if (on) {
            Gdiplus::Graphics g(dc);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            Gdiplus::Pen pen(gp(col::INK), std::max(1.5f, (float)b * 0.13f));
            pen.SetLineJoin(Gdiplus::LineJoinRound);
            const float x = (float)box.left, y = (float)box.top, fb = (float)b;
            const Gdiplus::PointF pts[] = {{x + fb * .24f, y + fb * .52f}, {x + fb * .43f, y + fb * .70f}, {x + fb * .77f, y + fb * .31f}};
            g.DrawLines(&pen, pts, 3);
        }
        RECT tr = r;
        tr.left = box.right + S(10);
        text_out(dc, t, tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE, F_UI, off ? col::OFF : col::PAPER);
        if (focus) {
            const int tw = text_width(dc, t, F_UI);
            frame(dc, RECT{r.left, r.top, std::min<LONG>(r.right, tr.left + tw + S(6)), r.bottom}, col::GOLD_DIM, px1);
        }
        break;
    }
    case K_PLAY: {
        fill(dc, r, off ? col::PANEL : down ? col::RED_DOWN : hot ? col::RED_HOT : col::RED);
        if (off) frame(dc, r, col::LINE, px1);
        if (focus && !off) frame(dc, inset(r, S(4)), col::PAPER, px1);
        // The word letter-spaced and centred by hand (DrawText's centring leaves the spacing out).
        HGDIOBJ old = SelectObject(dc, g_font[F_PLAY]);
        const int extra = S(6);
        SetTextCharacterExtra(dc, extra);
        SIZE sz{};
        GetTextExtentPoint32W(dc, t.c_str(), (int)t.size(), &sz);   // includes the spacing after the last letter
        TEXTMETRICW tm{};
        GetTextMetricsW(dc, &tm);
        const int word = sz.cx - extra, mid = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2;
        SetTextColor(dc, off ? col::OFF : col::PAPER);
        SetBkMode(dc, TRANSPARENT);
        const UINT align = SetTextAlign(dc, TA_LEFT | TA_TOP | TA_NOUPDATECP);
        // the capitals' middle on the button's middle (capitals ~0.7 em above the baseline)
        const int cap_mid = tm.tmAscent - (tm.tmHeight - tm.tmInternalLeading) * 35 / 100;
        TextOutW(dc, mid - word / 2, cy - cap_mid, t.c_str(), (int)t.size());
        SetTextAlign(dc, align);
        SetTextCharacterExtra(dc, 0);
        SelectObject(dc, old);
        if (g_shot && word > r.right - r.left - S(16)) g_clip.push_back(g_shot_name + L": PLAY does not fit its button");
        // two short rules beside the word
        const int half = word / 2, gap = S(14), len = S(16);
        const COLORREF rule = off ? col::LINE : RGB(0xD9, 0x9A, 0x9F);
        fill(dc, RECT{mid - half - gap - len, cy, mid - half - gap, cy + px1}, rule);
        fill(dc, RECT{mid + half + gap, cy, mid + half + gap + len, cy + px1}, rule);
        break;
    }
    case K_CAPTION: {
        RECT wr;
        GetWindowRect(h, &wr);
        MapWindowPoints(nullptr, g_wnd, (POINT*)&wr, 2);
        if (g_head_dc) BitBlt(dc, 0, 0, r.right, r.bottom, g_head_dc, wr.left, wr.top, SRCCOPY);
        else fill(dc, r, col::INK);
        const bool close = c.id == ID_CLOSE;
        if (down) fill(dc, r, close ? col::RED_DOWN : col::PANEL);
        else if (hot) fill(dc, r, close ? col::RED : col::TAB_HOT);
        if (focus) frame(dc, inset(r, S(2)), col::GOLD_DIM, px1);
        const COLORREF gl = hot || down ? col::PAPER : col::DIM;
        const int cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2, k = S(5);
        if (!close) fill(dc, RECT{cx - k, cy, cx + k + 1, cy + px1}, gl);
        else {
            Gdiplus::Graphics g(dc);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            Gdiplus::Pen pen(gp(gl), std::max(1.f, (float)S(11) / 10.f));
            const float fx = (float)cx + .5f, fy = (float)cy + .5f, fk = (float)k;
            g.DrawLine(&pen, fx - fk, fy - fk, fx + fk, fy + fk);
            g.DrawLine(&pen, fx - fk, fy + fk, fx + fk, fy - fk);
        }
        break;
    }
    default: {   // a push button: an outlined plate
        const COLORREF bg = c.on_panel ? col::PANEL : col::INK;
        fill(dc, r, down ? col::TAB_ON : hot ? col::TAB_HOT : bg);
        frame(dc, r, off ? col::LINE : (focus || hot) ? col::GOLD : col::GOLD_DIM, px1);
        if (focus && !off) frame(dc, inset(r, S(3)), col::GOLD_DIM, px1);
        text_out(dc, t, r, DT_CENTER | DT_VCENTER | DT_SINGLELINE, F_UI, off ? col::OFF : hot ? col::GOLD : col::PAPER);
    }
    }
}

// The volume trackbar: a thin rule (gold up to the value) and a round gold knob; a ring round it when focused.
static void draw_track(const Ctl& c, const NMCUSTOMDRAW* cd) {
    HDC dc = cd->hdc;
    RECT r;
    GetClientRect(c.h, &r);
    fill(dc, r, col::INK);
    RECT ch{}, th{};
    SendMessageW(c.h, TBM_GETCHANNELRECT, 0, (LPARAM)&ch);
    SendMessageW(c.h, TBM_GETTHUMBRECT, 0, (LPARAM)&th);
    const int cy = (th.top + th.bottom) / 2, cx = (th.left + th.right) / 2, lt = std::max(2, S(3));
    const bool off = !IsWindowEnabled(c.h), muted = g_set.mute || g_test;
    fill(dc, RECT{ch.left, cy - lt / 2, cx, cy - lt / 2 + lt}, off ? col::OFF : muted ? col::GOLD_DIM : col::GOLD);
    fill(dc, RECT{cx, cy - lt / 2, ch.right, cy - lt / 2 + lt}, col::LINE);
    Gdiplus::Graphics g(dc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    const float fx = (float)cx, fy = (float)cy, kr = (float)S(8);
    if (has_focus(c.h)) {
        Gdiplus::Pen ring(gp(col::GOLD_DIM), std::max(1.f, (float)S(10) / 10.f));
        const float rr = kr + (float)S(4);
        g.DrawEllipse(&ring, fx - rr, fy - rr, 2 * rr, 2 * rr);
    }
    Gdiplus::SolidBrush knob(gp(off ? col::OFF : GetCapture() == c.h ? col::PAPER : muted ? col::GOLD_DIM : col::GOLD));
    g.FillEllipse(&knob, fx - kr, fy - kr, 2 * kr, 2 * kr);
    Gdiplus::SolidBrush dot(gp(col::INK));
    const float dr = (float)S(2);
    g.FillEllipse(&dot, fx - dr, fy - dr, 2 * dr, 2 * dr);
}

// A dropdown, closed: a dark field, a hairline (gold when focused or open), the choice, a gold chevron.
static void paint_combo(HWND h, HDC dc) {
    RECT r;
    GetClientRect(h, &r);
    const bool off = !IsWindowEnabled(h);
    const bool open = SendMessageW(h, CB_GETDROPPEDSTATE, 0, 0) != 0;
    const bool focus = (has_focus(h) || open) && !off;
    const bool hot = g_combo_hot == h && !off;
    const int px1 = std::max(1, S(1));
    fill(dc, r, off ? col::INK : hot ? col::FIELD_HOT : col::FIELD);
    frame(dc, r, focus ? col::GOLD : hot ? col::GOLD_DIM : col::LINE, px1);
    if (focus) frame(dc, inset(r, px1), col::GOLD_DIM, px1);
    const RECT tr{r.left + S(10), r.top, r.right - S(30), r.bottom};
    const Ctl* c = find_ctl(h);
    const wstring t = combo_text(h, (int)SendMessageW(h, CB_GETCURSEL, 0, 0));
    text_out(dc, t, tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS, F_UI, off ? col::OFF : col::PAPER,
             c ? (L"dropdown " + num(c->id) + L": " + t).c_str() : nullptr);
    Gdiplus::Graphics g(dc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::Pen pen(gp(off ? col::OFF : col::GOLD), std::max(1.2f, (float)S(15) / 10.f));
    pen.SetLineJoin(Gdiplus::LineJoinRound);
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);
    const float cx = (float)(r.right - S(16)), cy = (float)(r.top + r.bottom) / 2.f, k = (float)S(4);
    const Gdiplus::PointF pts[] = {{cx - k, cy - k / 2}, {cx, cy + k / 2}, {cx + k, cy - k / 2}};
    g.DrawLines(&pen, pts, 3);
}
static LRESULT CALLBACK combo_proc(HWND h, UINT m, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    switch (m) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        paint_combo(h, dc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_PRINTCLIENT: paint_combo(h, (HDC)wp); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_MOUSEMOVE:
        if (g_combo_hot != h) {
            g_combo_hot = h;
            TRACKMOUSEEVENT tme{sizeof tme, TME_LEAVE, h, 0};
            TrackMouseEvent(&tme);
            InvalidateRect(h, nullptr, FALSE);
        }
        break;
    case WM_MOUSELEAVE:
        if (g_combo_hot == h) g_combo_hot = nullptr;
        InvalidateRect(h, nullptr, FALSE);
        break;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
    case WM_ENABLE: {
        const LRESULT res = DefSubclassProc(h, m, wp, lp);
        InvalidateRect(h, nullptr, FALSE);
        return res;
    }
    case WM_NCDESTROY: RemoveWindowSubclass(h, combo_proc, 1); break;
    }
    return DefSubclassProc(h, m, wp, lp);
}
static void draw_combo_item(const DRAWITEMSTRUCT* d) {
    if (d->itemState & ODS_COMBOBOXEDIT) {   // the closed field, when the dropdown paints it outside WM_PAINT
        const int sd = SaveDC(d->hDC);
        IntersectClipRect(d->hDC, d->rcItem.left, d->rcItem.top, d->rcItem.right, d->rcItem.bottom);
        paint_combo(d->hwndItem, d->hDC);
        RestoreDC(d->hDC, sd);
        return;
    }
    if (d->itemID == (UINT)-1) return;
    const bool sel = (d->itemState & ODS_SELECTED) != 0;
    fill(d->hDC, d->rcItem, sel ? col::RED_DOWN : col::PANEL);
    RECT tr = d->rcItem;
    tr.left += S(10);
    tr.right -= S(6);
    text_out(d->hDC, combo_text(d->hwndItem, (int)d->itemID), tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS, F_UI,
             col::PAPER);
}

// The status line: a mark (gold: ready, crimson: something is missing, dim: busy) and up to two lines, centred.
static void draw_status(const DRAWITEMSTRUCT* d) {
    HDC dc = d->hDC;
    const RECT r = d->rcItem;
    fill(dc, r, col::INK);
    const wstring t = window_text(d->hwndItem);
    RECT tr{r.left + S(18), r.top, r.right, r.bottom};
    RECT m = tr;
    HGDIOBJ old = SelectObject(dc, g_font[F_UI]);
    DrawTextW(dc, t.c_str(), -1, &m, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(dc, old);
    const int th = m.bottom - m.top;
    tr.top = r.top + std::max(0, (int)(r.bottom - r.top - th) / 2);
    tr.bottom = tr.top + th;
    text_out(dc, t, tr, DT_LEFT | DT_WORDBREAK, F_UI, g_status_kind == 2 ? col::DIM : col::PAPER, L"status line");
    TEXTMETRICW tm{};
    old = SelectObject(dc, g_font[F_UI]);
    GetTextMetricsW(dc, &tm);
    SelectObject(dc, old);
    Gdiplus::Graphics g(dc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::SolidBrush b(gp(g_status_kind == 1 ? col::RED_HOT : g_status_kind == 2 ? col::DIM : col::GOLD));
    const float d4 = (float)S(4), fx = (float)(r.left + S(4)), fy = (float)tr.top + (float)tm.tmHeight / 2.f;
    const Gdiplus::PointF diamond[] = {{fx, fy - d4}, {fx + d4, fy}, {fx, fy + d4}, {fx - d4, fy}};
    g.FillPolygon(&b, diamond, 4);
}

// A path shortened to `width` in the middle, whole folder names only: "C:\...\Raidou-PS2\launcher.ini". (A static's
// SS_PATHELLIPSIS, DrawText's DT_PATH_ELLIPSIS, leaves a path that is a few pixels too long as it is: it was cut off
// at the edge instead.)
static wstring fit_path(HDC dc, const wstring& p, int width, FontId f) {
    if (text_width(dc, p, f) <= width) return p;
    const wstring dots = L"\u2026";
    const size_t first = p.find(L'\\');
    if (first != wstring::npos) {
        const wstring head = p.substr(0, first + 1);   // "C:\"
        for (size_t i = p.find(L'\\', first + 1); i != wstring::npos; i = p.find(L'\\', i + 1)) {
            const wstring t = head + dots + p.substr(i);   // fewer folders each time
            if (text_width(dc, t, f) <= width) return t;
        }
    }
    const size_t last = p.find_last_of(L'\\');
    const wstring name = last == wstring::npos ? p : p.substr(last + 1);
    if (last != wstring::npos && text_width(dc, dots + L"\\" + name, f) <= width) return dots + L"\\" + name;
    wstring t = name;   // not even the name fits: its start
    while (!t.empty() && text_width(dc, t + dots, f) > width) t.pop_back();
    return t + dots;
}
// The saves, game folder and settings paths (SS_OWNERDRAW statics: the window text, which screen readers read, stays
// the whole path).
static void draw_path(const DRAWITEMSTRUCT* d) {
    const Ctl* c = find_ctl(d->hwndItem);
    const FontId f = c ? c->font : F_UI;
    fill(d->hDC, d->rcItem, c && c->on_panel ? col::PANEL : col::INK);
    const wstring shown = fit_path(d->hDC, window_text(d->hwndItem), d->rcItem.right - d->rcItem.left, f);
    text_out(d->hDC, shown, d->rcItem, DT_LEFT | DT_VCENTER | DT_SINGLELINE, f, c ? c->fg : col::PAPER);
}

// ---------------------------------------------------------------------------------------------
// Actions
// ---------------------------------------------------------------------------------------------
static DWORD WINAPI wait_game(void* p) {
    HANDLE h = (HANDLE)p;
    if (g_test && g_quit_after > 0 && WaitForSingleObject(h, (DWORD)g_quit_after * 1000) == WAIT_TIMEOUT)
        TerminateProcess(h, g_quit_code);   // --quit-after: the started game, by its own handle
    WaitForSingleObject(h, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(h, &code);
    PostMessageW(g_wnd, WM_GAME_DONE, code, 0);
    return 0;
}

static void on_play() {
    if (g_no_spawn || g_game) return;
    HANDLE h = nullptr;
    wstring why;
    {
        StartLock lock;   // the running check and the start, as one step
        refresh_state();
        if (g_block != B_NONE || !IsWindowEnabled(item(ID_PLAY))) return;
        read_controls();
        save_settings();
        h = start_game(g_set, &why);
    }
    if (!h) {
        MessageBoxW(g_wnd, (L"The game could not be started.\n\n" + why).c_str(), L"Raidou Kuzunoha", MB_ICONERROR);
        return;
    }
    g_game = h;
    if (HANDLE t = CreateThread(nullptr, 0, wait_game, h, 0, nullptr)) CloseHandle(t);
    refresh_state();
    if (!g_set.keep_open) ShowWindow(g_wnd, SW_HIDE);
}

static bool find_on_path(const wchar_t* exe, wstring* out) {   // only the PATH folders (not the current folder)
    const DWORD n = GetEnvironmentVariableW(L"PATH", nullptr, 0);
    if (!n) return false;
    wstring path(n, L'\0');
    path.resize(GetEnvironmentVariableW(L"PATH", path.data(), n));
    std::vector<wchar_t> b(32768);
    const DWORD got = SearchPathW(path.c_str(), exe, nullptr, (DWORD)b.size(), b.data(), nullptr);
    if (!got || got >= b.size()) return false;
    *out = b.data();
    return true;
}
// A folder's entries (not "." and ".."), read in full before anything in it is moved or removed.
struct DirEntry {
    wstring name;
    DWORD attrs;
};
static std::vector<DirEntry> dir_entries(const wstring& dir) {
    std::vector<DirEntry> v;
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileExW((dir + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (f == INVALID_HANDLE_VALUE) return v;
    do {
        if (wcscmp(fd.cFileName, L".") && wcscmp(fd.cFileName, L"..")) v.push_back(DirEntry{fd.cFileName, fd.dwFileAttributes});
    } while (FindNextFileW(f, &fd));
    FindClose(f);
    return v;
}
static bool is_real_dir(DWORD attrs) { return (attrs & FILE_ATTRIBUTE_DIRECTORY) && !(attrs & FILE_ATTRIBUTE_REPARSE_POINT); }

// The bytes in a folder. Each file's size from the file itself (GetFileAttributesEx): a folder listing can show the
// size a file had when it was last closed, so the one being written would stand still.
static unsigned long long folder_bytes(const wstring& dir, int depth = 0) {
    unsigned long long total = 0;
    for (const DirEntry& e : dir_entries(dir)) {
        const wstring p = dir + L"\\" + e.name;
        WIN32_FILE_ATTRIBUTE_DATA fa{};
        if (!(e.attrs & FILE_ATTRIBUTE_DIRECTORY)) {
            if (GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &fa))
                total += ((unsigned long long)fa.nFileSizeHigh << 32) | fa.nFileSizeLow;
        } else if (depth < 16 && is_real_dir(e.attrs))
            total += folder_bytes(p, depth + 1);
    }
    return total;
}

// The launcher extracts into game\.extracting and moves the files into game\ only when the extraction succeeded, with
// SLUS_214.31 last: game\ never holds half a disc that looks complete (after a stop, a failure, or while it runs).
static wstring part_dir() { return at(L"game\\.extracting"); }

// Empties and removes the launcher's own game\.extracting (what an earlier, stopped or failed extraction left), so a
// new one starts from nothing: honest progress, and no file of another disc image gets moved into game\. Refuses
// any other folder. A link inside is removed as a link (never what it points to).
static void remove_part_dir(const wstring& dir, int depth = 0) {
    if (depth == 0 && _wcsicmp(dir.c_str(), part_dir().c_str()) != 0) return;
    for (const DirEntry& e : dir_entries(dir)) {
        const wstring p = dir + L"\\" + e.name;
        if (e.attrs & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(p.c_str(), e.attrs & ~(DWORD)FILE_ATTRIBUTE_READONLY);
        if (is_real_dir(e.attrs)) {
            if (depth < 16) remove_part_dir(p, depth + 1);
        } else if (e.attrs & FILE_ATTRIBUTE_DIRECTORY) RemoveDirectoryW(p.c_str());   // a junction / folder link
        else DeleteFileW(p.c_str());
    }
    RemoveDirectoryW(dir.c_str());
}

// Moves everything in src into dst (the same drive: renames, no copying), folders merged, files replaced; what else
// dst holds stays (game\mc0, game\mc1). `last`, a file in src itself, moves after all the rest. src's emptied
// folders are removed. False with the reason in *err when something could not be moved.
static bool move_into(const wstring& src, const wstring& dst, const wchar_t* last, DWORD* err, int depth = 0) {
    if (!CreateDirectoryW(dst.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
        *err = GetLastError();
        return false;
    }
    bool ok = true, have_last = false;
    for (const DirEntry& e : dir_entries(src)) {
        const wstring s = src + L"\\" + e.name, d = dst + L"\\" + e.name;
        if (last && !_wcsicmp(e.name.c_str(), last)) {
            have_last = true;
        } else if (is_real_dir(e.attrs)) {
            if (!is_dir(d) && MoveFileExW(s.c_str(), d.c_str(), 0)) continue;   // a folder game\ does not have: one rename
            if (depth >= 16) *err = ERROR_FILENAME_EXCED_RANGE;
            if (depth >= 16 || !move_into(s, d, nullptr, err, depth + 1)) ok = false;
        } else if (!MoveFileExW(s.c_str(), d.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            *err = GetLastError();
            ok = false;
        }
    }
    if (ok && have_last && !MoveFileExW((src + L"\\" + last).c_str(), (dst + L"\\" + last).c_str(), MOVEFILE_REPLACE_EXISTING)) {
        *err = GetLastError();
        ok = false;
    }
    if (ok) RemoveDirectoryW(src.c_str());
    return ok;
}

static DWORD WINAPI extract_thread(void* p) {
    Extraction* x = (Extraction*)p;
    char buf[4096];
    auto drain = [&] {
        DWORD avail = 0, n = 0;
        while (PeekNamedPipe(x->out, nullptr, 0, nullptr, &avail, nullptr) && avail) {
            if (!ReadFile(x->out, buf, std::min<DWORD>(avail, (DWORD)sizeof buf), &n, nullptr) || !n) break;
            if (x->text.size() < 65536) x->text.append(buf, n);
        }
    };
    for (;;) {
        const DWORD w = WaitForSingleObject(x->proc, 500);
        drain();
        if (w != WAIT_TIMEOUT) break;
        PostMessageW(g_wnd, WM_EXTRACT_PROGRESS, 0, (LPARAM)(folder_bytes(x->part) >> 20));   // a fresh folder: this run's bytes
    }
    drain();
    GetExitCodeProcess(x->proc, &x->code);
    if (!PostMessageW(g_wnd, WM_EXTRACT_DONE, 0, (LPARAM)x)) {
        CloseHandle(x->proc);
        CloseHandle(x->out);
        if (x->job) CloseHandle(x->job);
        delete x;
    }
    return 0;
}

static void extract_failed(const wstring& why, const wstring& manual) {
    MessageBoxW(g_wnd,
                (why + L"\n\nTo extract it by hand, open a command prompt in\n" + g_root + L"\nand run:\n\n" + manual +
                 L"\n\n(Ctrl+C copies this message.)")
                    .c_str(),
                L"Extract from my disc image", MB_ICONWARNING);
}

static void start_extract(const wstring& iso);

// "Extract from my disc image...": the disc image, then start_extract.
static void on_extract() {
    if (g_no_spawn || g_extract || g_game) return;
    std::vector<wchar_t> file(32768, L'\0');
    OPENFILENAMEW of{};
    of.lStructSize = sizeof of;
    of.hwndOwner = g_wnd;
    of.lpstrFilter = L"Disc images (*.iso)\0*.iso\0All files (*.*)\0*.*\0";
    of.lpstrFile = file.data();
    of.nMaxFile = (DWORD)file.size();
    of.lpstrTitle = L"Your Raidou Kuzunoha disc image (SLUS-21431)";
    of.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_HIDEREADONLY | OFN_DONTADDTORECENT;
    if (GetOpenFileNameW(&of)) start_extract(file.data());
}
// tools\extract_iso.py <iso> <root>\game\.extracting with Python (the one SETUP.bat set up in .venv or deps\python,
// else py -3, else python on PATH), hidden, in a job (closing the
// launcher stops it); its output through a pipe (shown when it fails); progress = the size of that folder, from
// extract_thread; on_extract_done moves the files into game\.
static void start_extract(const wstring& iso) {
    if (g_no_spawn || g_extract || g_game) return;
    const wstring game = at(L"game"), part = part_dir(), script = at(L"tools\\extract_iso.py");
    // by hand: straight into game\, with the Python the launcher found ("py -3" also when it found none: the hint)
    const wstring by_hand = L"tools\\extract_iso.py " + quote_arg(iso) + L" " + quote_arg(game);
    wstring manual = L"py -3 " + by_hand;
    if (!is_file(script)) return extract_failed(L"tools\\extract_iso.py is missing.", manual);
    wstring py, pre;
    if (is_file(at(L".venv\\Scripts\\python.exe"))) py = at(L".venv\\Scripts\\python.exe");   // SETUP.bat's Python
    else if (is_file(at(L"deps\\python\\tools\\python.exe"))) py = at(L"deps\\python\\tools\\python.exe");
    if (!py.empty()) manual = quote_arg(py) + L" " + by_hand;
    else if (find_on_path(L"py.exe", &py)) pre = L" -3";
    else if (find_on_path(L"python.exe", &py)) manual = L"python " + by_hand;
    else return extract_failed(L"Python 3 was not found. Run SETUP.bat with your disc image instead: it extracts the game "
                               L"files (and gets a Python of its own). Or install Python from python.org (tick \"Add "
                               L"python.exe to PATH\").", manual);
    remove_part_dir(part);   // what a stopped or failed extraction left: start from nothing
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return extract_failed(L"Could not start the extraction: " + sys_message(GetLastError()) + L".", manual);
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim{};
        lim.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &lim, sizeof lim);
    }
    EnvBlock eb;
    eb.set(L"PYTHONIOENCODING", L"utf-8");
    eb.set(L"PYTHONUNBUFFERED", L"1");
    const wstring env = eb.block();
    const wstring cmd = quote_arg(py) + pre + L" " + quote_arg(script) + L" " + quote_arg(iso) + L" " + quote_arg(part);
    PROCESS_INFORMATION pi{};
    DWORD err = 0;
    const bool ok = spawn(py, cmd, &env, g_root, nul == INVALID_HANDLE_VALUE ? nullptr : nul, wr, wr, job, &pi, &err);
    CloseHandle(wr);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!ok) {
        CloseHandle(rd);
        if (job) CloseHandle(job);
        return extract_failed(L"Python could not be started (" + py + L"): " + sys_message(err) + L".", manual);
    }
    CloseHandle(pi.hThread);
    Extraction* x = new Extraction;
    x->proc = pi.hProcess;
    x->job = job;
    x->out = rd;
    x->part = part;
    x->manual = manual;
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    g_extract_total_mb = GetFileAttributesExW(iso.c_str(), GetFileExInfoStandard, &fa)
                             ? (int)((((unsigned long long)fa.nFileSizeHigh << 32) | fa.nFileSizeLow) >> 20) : 0;
    g_extract_mb = -1;
    HANDLE t = CreateThread(nullptr, 0, extract_thread, x, 0, nullptr);
    if (!t) {
        if (job) TerminateJobObject(job, 1);
        else TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hProcess);
        CloseHandle(rd);
        if (job) CloseHandle(job);
        delete x;
        return extract_failed(L"Could not start the extraction (no thread).", manual);
    }
    CloseHandle(t);
    g_extract = x;
    refresh_state();
}
static void on_extract_done(Extraction* x) {
    const DWORD code = x->code;
    const wstring said = last_lines(widen(x->text), 6), manual = x->manual, part = x->part;
    CloseHandle(x->proc);
    CloseHandle(x->out);
    if (x->job) CloseHandle(x->job);
    if (g_extract == x) g_extract = nullptr;
    delete x;
    if (code == 0 && is_file(part + L"\\SLUS_214.31")) {
        DWORD err = 0;
        const bool moved = move_into(part, at(L"game"), L"SLUS_214.31", &err);   // SLUS_214.31 last: complete or missing
        refresh_state();
        if (!moved)
            return extract_failed(L"The disc image was extracted into game\\.extracting, but the files could not be moved "
                                  L"into game\\: " + sys_message(err) + L".\n\nMove everything in game\\.extracting into "
                                  L"game\\ by hand (SLUS_214.31 last), or extract it again.", manual);
        if (g_have_exe) flash(L"The game files are extracted: ready to play.");
        else flash(L"The game files are extracted. Run SETUP.bat next: it builds the game.", 1);   // PLAY stays locked
        if (IsWindowEnabled(item(ID_PLAY))) SetFocus(item(ID_PLAY));
        return;
    }
    refresh_state();
    wstring why = code == 9009 ? L"Python is not installed (Windows only has a shortcut to the Store)."
                : code == 0    ? L"The image was extracted, but game\\SLUS_214.31 is not in it. Is it the US disc of Raidou "
                                 L"Kuzunoha (SLUS-21431)?"
                               : L"The extraction stopped (exit code " + exit_code_text(code) + L").";
    if (!said.empty()) why += L"\n\nIt said:\n" + said;
    extract_failed(why, manual);
}

// "Set up the game (SETUP.bat)...": SETUP.bat in a console window of its own, as a double-click on it opens it (the
// window closes when it is done). It asks for the disc image, extracts it, recompiles and builds; the state timer
// unlocks PLAY when ps2EntryRunner.exe appears.
static HANDLE g_setup_proc;   // the SETUP.bat window this launcher started, while it runs
static void on_setup() {
    if (g_no_spawn || g_game) return;
    if (g_setup_proc) {
        if (WaitForSingleObject(g_setup_proc, 0) == WAIT_TIMEOUT) {   // a second click: one setup at a time
            flash(L"SETUP.bat is already running in its own window (it may be behind this one).", 2);
            return;
        }
        CloseHandle(g_setup_proc);
        g_setup_proc = nullptr;
    }
    const wstring bat = at(L"SETUP.bat");
    if (!is_file(bat)) {
        MessageBoxW(g_wnd, (L"SETUP.bat is not in\n" + g_root + L"\n\nDownload the whole folder again.").c_str(),
                    L"Raidou Kuzunoha", MB_ICONWARNING);
        return;
    }
    SHELLEXECUTEINFOW ei{};
    ei.cbSize = sizeof ei;
    ei.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI | SEE_MASK_NOCLOSEPROCESS;
    ei.hwnd = g_wnd;
    ei.lpVerb = L"open";
    ei.lpFile = bat.c_str();
    ei.lpDirectory = g_root.c_str();
    ei.nShow = SW_SHOWNORMAL;
    if (ShellExecuteExW(&ei)) {
        g_setup_proc = ei.hProcess;   // may be null (no process handle given): then clicks are not held back
        flash(L"SETUP.bat is running in its own window: PLAY unlocks when it has built the game.", 2);
    } else
        MessageBoxW(g_wnd, (L"SETUP.bat could not be started (" + sys_message(GetLastError()) + L").\n\nDouble-click "
                            L"it in\n" + g_root + L"\ninstead.").c_str(), L"Raidou Kuzunoha", MB_ICONWARNING);
}

static void on_shortcut() {
    if (g_no_spawn) return;
    wstring target = at(L"RaidouLauncher.exe");
    if (!is_file(target)) target = module_path();
    wstring args = L"--play", dir;
    if (g_test) args = L"--root " + quote_arg(g_root) + L" --test-profile --play";
    else if (_wcsicmp(parent_of(target).c_str(), g_root.c_str()) != 0) args = L"--root " + quote_arg(g_root) + L" --play";
    if (g_test) {   // a test never puts anything on the desktop
        dir = run_dir();
        CreateDirectoryW(dir.c_str(), nullptr);
    } else {
        PWSTR desk = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &desk))) dir = desk;
        CoTaskMemFree(desk);
    }
    const wstring lnk = dir + (g_test ? L"\\Raidou Kuzunoha (test profile).lnk" : L"\\Raidou Kuzunoha.lnk");
    IShellLinkW* sl = nullptr;
    IPersistFile* pf = nullptr;
    HRESULT hr = dir.empty() ? E_FAIL : CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&sl));
    if (SUCCEEDED(hr)) {
        sl->SetPath(target.c_str());
        sl->SetArguments(args.c_str());
        sl->SetWorkingDirectory(g_root.c_str());
        sl->SetIconLocation(target.c_str(), 0);
        sl->SetDescription(L"Raidou Kuzunoha vs. the Soulless Army (PC port), with the launcher's settings");
        hr = sl->QueryInterface(IID_PPV_ARGS(&pf));
    }
    if (SUCCEEDED(hr)) hr = pf->Save(lnk.c_str(), TRUE);
    if (pf) pf->Release();
    if (sl) sl->Release();
    if (SUCCEEDED(hr))
        flash(g_test ? L"Test shortcut made in the run folder." : L"Desktop shortcut \"Raidou Kuzunoha\" made: it plays with these settings.");
    else
        MessageBoxW(g_wnd, (L"The shortcut could not be made (" + sys_message((DWORD)hr) + L").").c_str(), L"Raidou Kuzunoha",
                    MB_ICONWARNING);
}

static void on_reset() {
    g_set = Settings{};
    write_controls();
    save_settings();
    flash(L"Settings are back to the defaults (as PLAY_RAIDOU.bat).");
}

static void focus_default() {
    HWND play = item(ID_PLAY);
    SetFocus(IsWindowEnabled(play) ? play : tab_of_page());
}

// ---------------------------------------------------------------------------------------------
// The window procedure
// ---------------------------------------------------------------------------------------------
static void apply_dpi(int dpi) {
    g_dpi = dpi;
    make_fonts();
    for (const Ctl& c : g_ctls) place(c);
    build_header_cache();
    load_emblem();
    update_play_texts();   // the summary's line breaks and its place in the card
}

static LRESULT CALLBACK wndproc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_CREATE:
        g_wnd = w;
        build_header_cache();
        load_emblem();
        create_controls();
        write_controls();
        show_page(P_PLAY);
        refresh_state();
        return 0;
    case WM_COMMAND: {
        const int id = LOWORD(wp), code = HIWORD(wp);
        if (id >= ID_TAB && id < ID_TAB + P_COUNT) {
            if (code == BN_CLICKED && g_page != id - ID_TAB) show_page(id - ID_TAB);
            return 0;
        }
        switch (id) {
        case ID_PLAY: on_play(); return 0;
        case IDCANCEL:   // Esc
        case ID_CLOSE: PostMessageW(w, WM_CLOSE, 0, 0); return 0;
        case ID_MIN: ShowWindow(w, SW_MINIMIZE); return 0;
        case ID_EXTRACT: on_extract(); return 0;
        case ID_SETUP: on_setup(); return 0;
        case ID_OPEN_SAVES: open_folder(saves_dir()); return 0;
        case ID_OPEN_LOGS: open_folder(logs_dir()); return 0;
        case ID_SHORTCUT: on_shortcut(); return 0;
        case ID_RESET: on_reset(); return 0;
        case ID_PICTURE:
        case ID_RES:
        case ID_WINDOW:
        case ID_RENDER:
        case ID_AFTER:
            if (code == CBN_SELCHANGE) on_changed(id);
            if (code == CBN_SELCHANGE || code == CBN_DROPDOWN || code == CBN_CLOSEUP) InvalidateRect((HWND)lp, nullptr, FALSE);
            return 0;
        case ID_FULLSCREEN:
        case ID_SMOOTH:
        case ID_SHARP:
        case ID_MUTE:
            if (code == BN_CLICKED) on_changed(id);
            return 0;
        }
        break;
    }
    case WM_HSCROLL:
        if ((HWND)lp == item(ID_VOLUME)) on_changed(ID_VOLUME);
        return 0;
    case WM_NOTIFY: {
        const NMHDR* nh = (const NMHDR*)lp;
        if (nh->code != NM_CUSTOMDRAW) break;
        const Ctl* c = find_ctl(nh->hwndFrom);
        if (!c) break;
        const NMCUSTOMDRAW* cd = (const NMCUSTOMDRAW*)lp;
        if (c->kind == K_PUSH || c->kind == K_PLAY || c->kind == K_CHECK || c->kind == K_TAB || c->kind == K_CAPTION) {
            if (cd->dwDrawStage != CDDS_PREPAINT) return CDRF_DODEFAULT;
            draw_button(*c, cd);
            return CDRF_SKIPDEFAULT;
        }
        if (c->kind == K_TRACK) {
            if (cd->dwDrawStage != CDDS_PREPAINT) return CDRF_DODEFAULT;
            draw_track(*c, cd);
            return CDRF_SKIPDEFAULT;
        }
        break;
    }
    case WM_MEASUREITEM: {
        MEASUREITEMSTRUCT* mi = (MEASUREITEMSTRUCT*)lp;
        if (mi->CtlType != ODT_COMBOBOX) break;
        mi->itemHeight = (UINT)(mi->itemID == (UINT)-1 ? S(22) : S(26));
        return TRUE;
    }
    case WM_DRAWITEM: {
        const DRAWITEMSTRUCT* d = (const DRAWITEMSTRUCT*)lp;
        if (d->CtlType == ODT_COMBOBOX) draw_combo_item(d);
        else if (d->CtlType == ODT_STATIC && d->CtlID == ID_STATUS) draw_status(d);
        else if (d->CtlType == ODT_STATIC && (d->CtlID == ID_SAVES_P || d->CtlID == ID_FOLDER_P || d->CtlID == ID_INI_P))
            draw_path(d);
        else break;
        return TRUE;
    }
    case WM_CTLCOLORSTATIC: {
        HDC dc = (HDC)wp;
        const Ctl* c = find_ctl((HWND)lp);
        const COLORREF bg = c && (c->on_panel || c->kind == K_TAB) ? col::PANEL : col::INK;
        SetTextColor(dc, c ? c->fg : col::PAPER);
        SetBkColor(dc, bg);
        return (LRESULT)brush(bg);
    }
    case WM_CTLCOLORBTN: {
        const Ctl* c = find_ctl((HWND)lp);
        return (LRESULT)brush(c && (c->on_panel || c->kind == K_TAB) ? col::PANEL : col::INK);
    }
    case WM_CTLCOLORLISTBOX: {   // an open dropdown's list
        HDC dc = (HDC)wp;
        SetTextColor(dc, col::PAPER);
        SetBkColor(dc, col::PANEL);
        return (LRESULT)brush(col::PANEL);
    }
    case DM_GETDEFID: return MAKELRESULT(ID_PLAY, DC_HASDEFID);   // Enter (IsDialogMessage) = PLAY, when it is enabled
    case WM_TIMER:
        if (wp == T_FLASH) {
            KillTimer(w, T_FLASH);
            g_flash.clear();
            update_status();
        } else if (wp == T_STATE) refresh_state();
        return 0;
    case WM_GAME_DONE: {
        if (g_game) CloseHandle(g_game);
        g_game = nullptr;
        const DWORD code = (DWORD)wp;
        refresh_state();
        if (code == 0 && !g_set.keep_open) {   // played and closed normally: done
            DestroyWindow(w);
            return 0;
        }
        ShowWindow(w, IsIconic(w) ? SW_RESTORE : SW_SHOW);
        SetForegroundWindow(w);
        if (code != 0) show_crash(w, code);
        return 0;
    }
    case WM_EXTRACT_PROGRESS:
        g_extract_mb = (int)lp;
        update_play_texts();
        update_status();
        if (g_page == P_PLAY) {
            const RECT card = lrect(PX, CARD_Y, PR - PX, CARD_H);
            InvalidateRect(w, &card, FALSE);
        }
        return 0;
    case WM_EXTRACT_DONE: on_extract_done((Extraction*)lp); return 0;
    case WM_DISPLAYCHANGE:   // another resolution or refresh rate: the Auto and window choices follow
        read_monitor();
        g_loading = true;
        fill_resolution(g_set.scale);
        fill_windows(g_set.picture, g_set.win_w, g_set.win_h);
        g_loading = false;
        update_dependent();
        return 0;
    case WM_DPICHANGED: {
        if (g_shot) return 0;
        const RECT* r = (const RECT*)lp;
        apply_dpi(HIWORD(wp));
        SetWindowPos(w, nullptr, r->left, r->top, S(WIN_W), S(WIN_H), SWP_NOZORDER | SWP_NOACTIVATE);
        RedrawWindow(w, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);   // the controls too (new fonts)
        return 0;
    }
    case WM_NCCALCSIZE:   // no Windows frame or title bar: the header is the title bar
        if (wp) return 0;
        break;
    case WM_NCACTIVATE: return DefWindowProcW(w, m, wp, -1);   // nothing to repaint in a frame that is not there
    case WM_NCHITTEST: {
        const LRESULT h = DefWindowProcW(w, m, wp, lp);
        if (h != HTCLIENT) return h;
        POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(w, &p);
        return p.y < S(HEAD_H) ? HTCAPTION : HTCLIENT;   // drag the window by its header
    }
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) {
            HWND f = GetFocus();
            if (f && IsChild(w, f)) g_last_focus = f;
        } else if (!HIWORD(wp)) {
            if (g_last_focus && IsWindow(g_last_focus) && IsWindowVisible(g_last_focus) && IsWindowEnabled(g_last_focus))
                SetFocus(g_last_focus);
            else focus_default();
        }
        return 0;
    case WM_SETFOCUS: focus_default(); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PRINTCLIENT: paint_window((HDC)wp); return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(w, &ps);
        RECT rc;
        GetClientRect(w, &rc);
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
        HGDIOBJ old = SelectObject(mem, bmp);
        paint_window(mem);
        BitBlt(dc, ps.rcPaint.left, ps.rcPaint.top, ps.rcPaint.right - ps.rcPaint.left, ps.rcPaint.bottom - ps.rcPaint.top, mem,
               ps.rcPaint.left, ps.rcPaint.top, SRCCOPY);
        SelectObject(mem, old);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(w, &ps);
        return 0;
    }
    case WM_CLOSE:
        if (g_extract) {
            if (MessageBoxW(w, L"Your disc image is still being extracted. Stop it and close the launcher?\n\n(Extract it again "
                               L"later: it starts over.)",
                            L"Raidou Kuzunoha", MB_ICONQUESTION | MB_YESNO | MB_DEFBUTTON2) != IDYES)
                return 0;
            // The question box runs its own message loop: the extraction may have ended meanwhile (WM_EXTRACT_DONE
            // deleted it), so look again rather than keep the pointer across the box.
            if (g_extract) {
                if (g_extract->job) TerminateJobObject(g_extract->job, 1);
                else TerminateProcess(g_extract->proc, 1);
            }
        }
        DestroyWindow(w);   // nothing to save: every change was saved when it was made
        return 0;
    case WM_DESTROY:
        RemovePropW(w, INSTANCE_PROP);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

// ---------------------------------------------------------------------------------------------
// --screenshot
// ---------------------------------------------------------------------------------------------
static bool png_encoder(CLSID* out) {
    UINT n = 0, size = 0;
    if (Gdiplus::GetImageEncodersSize(&n, &size) != Gdiplus::Ok || !size) return false;
    std::vector<unsigned char> buf(size);
    auto* enc = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buf.data());
    if (Gdiplus::GetImageEncoders(n, size, enc) != Gdiplus::Ok) return false;
    for (UINT i = 0; i < n; ++i)
        if (!wcscmp(enc[i].MimeType, L"image/png")) {
            *out = enc[i].Clsid;
            return true;
        }
    return false;
}

// The window as it would show, drawn into a bitmap: the window itself (WM_PRINTCLIENT), then each visible control
// (WM_PRINT) at its place. Works on the hidden window.
static HBITMAP render_window() {
    const int w = S(WIN_W), h = S(WIN_H);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HDC dc = CreateCompatibleDC(nullptr);
    HGDIOBJ old = SelectObject(dc, bmp);
    SendMessageW(g_wnd, WM_PRINTCLIENT, (WPARAM)dc, PRF_CLIENT | PRF_ERASEBKGND);
    std::vector<HWND> kids;
    for (HWND c = GetWindow(g_wnd, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) kids.push_back(c);
    for (auto it = kids.rbegin(); it != kids.rend(); ++it) {   // bottom of the z-order first
        if (!(GetWindowLongW(*it, GWL_STYLE) & WS_VISIBLE)) continue;
        RECT r;
        GetWindowRect(*it, &r);
        MapWindowPoints(nullptr, g_wnd, (POINT*)&r, 2);
        const int sd = SaveDC(dc);
        SetViewportOrgEx(dc, r.left, r.top, nullptr);
        IntersectClipRect(dc, 0, 0, r.right - r.left, r.bottom - r.top);
        SendMessageW(*it, WM_PRINT, (WPARAM)dc, PRF_CLIENT | PRF_NONCLIENT | PRF_ERASEBKGND | PRF_CHILDREN);
        RestoreDC(dc, sd);
    }
    SelectObject(dc, old);
    DeleteDC(dc);
    return bmp;
}

// Overlapping controls, controls outside their area, static text that does not fit (custom-drawn text is checked as
// it is drawn, in text_out).
static void check_layout() {
    std::vector<std::pair<const Ctl*, RECT>> vis;
    for (const Ctl& c : g_ctls) {
        if (!(GetWindowLongW(c.h, GWL_STYLE) & WS_VISIBLE)) continue;
        RECT r;
        GetWindowRect(c.h, &r);
        MapWindowPoints(nullptr, g_wnd, (POINT*)&r, 2);
        vis.emplace_back(&c, r);
    }
    auto name = [](const Ctl* c) {
        wstring t = c->kind == K_COMBO ? combo_text(c->h, (int)SendMessageW(c->h, CB_GETCURSEL, 0, 0)) : window_text(c->h);
        if (t.size() > 40) t = t.substr(0, 37) + L"...";
        return L"#" + num(c->id) + L" \"" + t + L"\"";
    };
    const RECT client{0, 0, S(WIN_W), S(WIN_H)};
    for (size_t i = 0; i < vis.size(); ++i) {
        const Ctl* a = vis[i].first;
        const RECT ra = vis[i].second;
        RECT tmp;
        if (!(ra.left >= client.left && ra.top >= client.top && ra.right <= client.right && ra.bottom <= client.bottom))
            g_clip.push_back(g_shot_name + L": " + name(a) + L" sticks out of the window");
        if (a->kind != K_CAPTION && a->kind != K_TAB && ra.top < S(HEAD_H)) g_clip.push_back(g_shot_name + L": " + name(a) + L" is in the header");
        if (a->page != P_ALL && ra.bottom > S(FOOT_Y)) g_clip.push_back(g_shot_name + L": " + name(a) + L" reaches into the footer");
        for (size_t j = i + 1; j < vis.size(); ++j)
            if (IntersectRect(&tmp, &ra, &vis[j].second))
                g_clip.push_back(g_shot_name + L": " + name(a) + L" overlaps " + name(vis[j].first));
        if (a->kind != K_TEXT) continue;
        const LONG st = GetWindowLongW(a->h, GWL_STYLE);
        if ((st & SS_TYPEMASK) == SS_OWNERDRAW) continue;   // the paths: draw_path's text_out checks what it draws
        const wstring t = window_text(a->h);
        if (t.empty()) continue;
        HDC dc = CreateCompatibleDC(nullptr);
        HGDIOBJ old = SelectObject(dc, g_font[a->font]);
        RECT m{0, 0, ra.right - ra.left, 100000};
        const bool single = (st & SS_CENTERIMAGE) != 0;
        if (single) m.right = 100000;
        DrawTextW(dc, t.c_str(), -1, &m, DT_CALCRECT | DT_NOPREFIX | DT_EXPANDTABS | (single ? DT_SINGLELINE : DT_WORDBREAK));
        SelectObject(dc, old);
        DeleteDC(dc);
        if (m.right > ra.right - ra.left || m.bottom > ra.bottom - ra.top)
            g_clip.push_back(g_shot_name + L": " + name(a) + L" needs " + num(m.right) + L"x" + num(m.bottom) + L" px, has " +
                             num(ra.right - ra.left) + L"x" + num(ra.bottom - ra.top));
    }
}

static int run_screenshots(const wstring& dir) {
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);   // the output folder: the one thing a screenshot run writes to
    CLSID png{};
    if (!png_encoder(&png)) return 3;
    struct Shot { const wchar_t* name; int page, variant; };
    const Shot shots[] = {
        {L"play", P_PLAY, 0},          {L"display", P_DISPLAY, 0},  {L"sound", P_SOUND, 0},
        {L"controls", P_CONTROLS, 0},  {L"advanced", P_ADVANCED, 0}, {L"play_running", P_PLAY, 1},
        {L"play_extracting", P_PLAY, 2}, {L"display_cpu", P_DISPLAY, 3}, {L"display_wide", P_DISPLAY, 4},
        {L"sound_muted", P_SOUND, 5},  {L"advanced_keep", P_ADVANCED, 6},
        {L"display_small_screen", P_DISPLAY, 7}, {L"play_small_screen", P_PLAY, 7},   // a 1366x768 laptop
        {L"play_not_built", P_PLAY, 8},  {L"play_no_game", P_PLAY, 9},   // what a fresh folder shows
    };
    const Settings saved = g_set;
    const MonitorInfo saved_mon = g_mon;
    int failed = 0;
    for (const Shot& s : shots) {
        g_set = saved;   // in memory only: save_settings() never writes in a screenshot run
        g_mon = saved_mon;
        if (s.variant == 7) {   // too small for the runtime's 1280x960: "Fit the screen"
            g_mon.w = 1366;
            g_mon.h = 768;
            g_mon.hz = 60;
            g_mon.work_w = 1366;
            g_mon.work_h = 728;
            g_mon.caption = 32;
            g_set.picture = 0;
            g_set.win_w = g_set.win_h = 0;
        }
        g_fake_running = s.variant == 1;
        g_fake_extract = s.variant == 2;
        g_fake_noexe = s.variant == 8;
        g_fake_nogame = s.variant == 9;
        g_extract_mb = s.variant == 2 ? 1234 : -1;
        g_extract_total_mb = 4301;
        g_flash.clear();
        if (s.variant == 3) g_set.cpu = true;
        if (s.variant == 4) {
            g_set.picture = 2;
            g_set.fullscreen = true;
            g_set.sharp = true;
            g_set.smooth = false;
        }
        if (s.variant == 5) {
            g_set.mute = true;
            g_set.volume = 35;
        }
        if (s.variant == 6) g_set.keep_open = true;
        write_controls();
        show_page(s.page);
        refresh_state();
        // the control drawn focused: PLAY on the Play page (when it can be pressed), else the page in the list; the
        // variants show the other kinds of focus
        g_fake_focus = s.page == P_PLAY && IsWindowEnabled(item(ID_PLAY)) ? ID_PLAY : ID_TAB + s.page;
        if (s.variant == 3) g_fake_focus = ID_FULLSCREEN;
        if (s.variant == 4) g_fake_focus = ID_PICTURE;
        if (s.variant == 5) g_fake_focus = ID_VOLUME;
        if (s.variant == 6) g_fake_focus = ID_SHORTCUT;
        if (s.variant == 7 && s.page == P_DISPLAY) g_fake_focus = ID_WINDOW;
        g_shot_name = s.name;
        HBITMAP bmp = render_window();
        check_layout();
        {
            Gdiplus::Bitmap b(bmp, nullptr);
            if (b.Save((dir + L"\\page_" + s.name + L".png").c_str(), &png, nullptr) != Gdiplus::Ok) ++failed;
        }
        DeleteObject(bmp);
    }
    g_set = saved;
    g_mon = saved_mon;
    g_fake_noexe = g_fake_nogame = false;
    std::string rep = "RaidouLauncher --screenshot at " + std::to_string(g_dpi * 100 / 96) + "% (" + std::to_string(g_dpi) +
                      " dpi), root ";
    {
        const int n = WideCharToMultiByte(CP_UTF8, 0, g_root.c_str(), (int)g_root.size(), nullptr, 0, nullptr, nullptr);
        std::string r8((size_t)n, '\0');
        WideCharToMultiByte(CP_UTF8, 0, g_root.c_str(), (int)g_root.size(), r8.data(), n, nullptr, nullptr);
        rep += r8 + "\r\n";
    }
    if (g_clip.empty()) rep += "No clipped text, overlapping or misplaced controls found.\r\n";
    for (const wstring& l : g_clip) {
        const int n = WideCharToMultiByte(CP_UTF8, 0, l.c_str(), (int)l.size(), nullptr, 0, nullptr, nullptr);
        std::string s8((size_t)n, '\0');
        WideCharToMultiByte(CP_UTF8, 0, l.c_str(), (int)l.size(), s8.data(), n, nullptr, nullptr);
        rep += s8 + "\r\n";
    }
    HANDLE f = CreateFileW((dir + L"\\layout_report.txt").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        DWORD n = 0;
        WriteFile(f, rep.data(), (DWORD)rep.size(), &n, nullptr);
        CloseHandle(f);
    }
    return failed ? 4 : 0;
}

// ---------------------------------------------------------------------------------------------
// --play: no window
// ---------------------------------------------------------------------------------------------
static int play_now() {
    const wchar_t* title = L"Raidou Kuzunoha";
    wstring why, problem;
    UINT icon = MB_ICONWARNING;
    HANDLE h = nullptr;
    {
        StartLock lock;   // the running check and the start, as one step (a shortcut opened twice starts one game)
        if (process_running(GAME_EXE)) {
            problem = L"The game is already running.";
            icon = MB_ICONINFORMATION;
        } else if (!is_file(exe_path())) {
            problem = L"The game is not built yet. Run SETUP.bat in " + g_root + L" (drag your disc image onto it, or "
                      L"double-click it): it extracts your disc, recompiles the game and builds it.\n\nMissing: " +
                      exe_path();
        } else if (!is_file(elf_path())) {
            problem = L"The game files are missing (game\\SLUS_214.31). Run SETUP.bat with your disc image (it extracts "
                      L"the game files), or open RaidouLauncher.exe and use \"Extract from my disc image\" on the Play "
                      L"page.";
        } else if (!(h = start_game(g_set, &why))) {
            problem = L"The game could not be started.\n\n" + why;
            icon = MB_ICONERROR;
        }
    }
    if (!h) {   // the message after the lock: a box left open must not hold up another start
        MessageBoxW(nullptr, problem.c_str(), title, icon);
        return 1;
    }
    if (g_test && g_quit_after > 0 && WaitForSingleObject(h, (DWORD)g_quit_after * 1000) == WAIT_TIMEOUT) TerminateProcess(h, g_quit_code);
    WaitForSingleObject(h, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(h, &code);
    CloseHandle(h);
    if (code) show_crash(nullptr, code);
    return (int)code;
}

static const wchar_t* USAGE =
    L"RaidouLauncher.exe [--play] [--root <folder>] [--test-profile [--quit-after <seconds> [--quit-code <n>]]]\n"
    L"                   [--screenshot <folder> [--dpi <percent>]]";

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    g_inst = inst;
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    // --screenshot first of all: from here on no process can be started in this run.
    for (int i = 1; argv && i < argc; ++i)
        if (!_wcsicmp(argv[i], L"--screenshot")) g_no_spawn = true;
    wstring shot_dir, root_arg, bad;
    bool play = false;
    int dpi_pct = 0;
    for (int i = 1; argv && i < argc; ++i) {
        const wchar_t* a = argv[i];
        const wchar_t* v = i + 1 < argc ? argv[i + 1] : nullptr;
        // an empty value ("" from an unset variable in a script) is a missing one
        auto take = [&]() { return v && *v ? (++i, v) : (bad = wstring(a) + L" needs a value", nullptr); };
        if (!_wcsicmp(a, L"--play")) play = true;
        else if (!_wcsicmp(a, L"--test-profile")) g_test = true;
        else if (!_wcsicmp(a, L"--screenshot")) { if (const wchar_t* x = take()) shot_dir = x; }
        else if (!_wcsicmp(a, L"--root")) { if (const wchar_t* x = take()) root_arg = x; }
        else if (!_wcsicmp(a, L"--dpi")) { if (const wchar_t* x = take()) dpi_pct = _wtoi(x); }
        else if (!_wcsicmp(a, L"--quit-after")) { if (const wchar_t* x = take()) g_quit_after = _wtoi(x); }
        else if (!_wcsicmp(a, L"--quit-code")) { if (const wchar_t* x = take()) g_quit_code = wcstoul(x, nullptr, 0); }
        else bad = L"unknown option " + wstring(a);
    }
    if (argv) LocalFree(argv);
    g_shot = !shot_dir.empty();
    if (bad.empty() && (g_quit_after || g_quit_code) && !g_test) bad = L"--quit-after / --quit-code go with --test-profile only";
    if (bad.empty() && dpi_pct && !g_shot) bad = L"--dpi goes with --screenshot only";
    if (bad.empty() && dpi_pct && (dpi_pct < 50 || dpi_pct > 400)) bad = L"--dpi is a percentage from 50 to 400";
    if (bad.empty() && g_shot && g_no_spawn == false) bad = L"internal: --screenshot without the no-start guard";
    // Headless whenever --screenshot was given at all (g_no_spawn), also when its value is missing: no message box
    // waits for a click, the run just ends with code 2.
    if (!bad.empty()) {
        if (!g_no_spawn) MessageBoxW(nullptr, (bad + L"\n\n" + USAGE).c_str(), L"Raidou Kuzunoha", MB_ICONWARNING);
        return 2;
    }

    if (!root_arg.empty()) {
        g_root = full_path(root_arg);
        if (!is_dir(g_root)) {
            if (!g_no_spawn) MessageBoxW(nullptr, (L"--root: no such folder:\n" + g_root).c_str(), L"Raidou Kuzunoha", MB_ICONWARNING);
            return 2;
        }
    } else if (!find_root()) {
        if (!g_no_spawn)
            MessageBoxW(nullptr, L"Put RaidouLauncher.exe in the Raidou folder, next to PLAY_RAIDOU.bat (or start it with "
                                 L"--root <folder>).", L"Raidou Kuzunoha", MB_ICONWARNING);
        return 2;
    }
    g_ini = g_test ? at(L"run\\launcher_test.ini") : at(L"launcher.ini");
    load_settings();
    read_monitor();

    const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    INITCOMMONCONTROLSEX icc{sizeof icc, ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES | ICC_BAR_CLASSES};
    InitCommonControlsEx(&icc);
    if (play && !g_no_spawn) {
        const int r = play_now();
        if (SUCCEEDED(co)) CoUninitialize();
        return r;
    }
    // One window per game folder and profile: a second start brings the open one forward and ends. (Two windows would
    // each write their own settings over the other's, and one could start the game while the other extracts.) The
    // mutex lives as long as this process.
    if (!g_shot) {
        HANDLE single = CreateMutexW(nullptr, FALSE, instance_name().c_str());
        if (single && GetLastError() == ERROR_ALREADY_EXISTS) {
            if (HWND other = find_instance_window()) {
                ShowWindow(other, IsIconic(other) ? SW_RESTORE : SW_SHOW);
                SetForegroundWindow(other);
            }   // none yet: the other one is still opening its window
            CloseHandle(single);
            if (SUCCEEDED(co)) CoUninitialize();
            return 0;
        }
    }
    ULONG_PTR gdip = 0;
    Gdiplus::GdiplusStartupInput gsi;
    Gdiplus::GdiplusStartup(&gdip, &gsi, nullptr);

    // The monitor the mouse is on: its DPI sizes the window, which opens in the middle of its work area.
    POINT cur{};
    GetCursorPos(&cur);
    HMONITOR mon = MonitorFromPoint(cur, MONITOR_DEFAULTTOPRIMARY);
    g_dpi = g_shot ? (dpi_pct ? MulDiv(96, dpi_pct, 100) : 96) : (int)monitor_dpi(mon);
    make_fonts();
    MONITORINFO mi{};
    mi.cbSize = sizeof mi;
    GetMonitorInfoW(mon, &mi);
    const int ww = S(WIN_W), wh = S(WIN_H);
    const int x = g_shot ? 0 : mi.rcWork.left + std::max(0, (int)(mi.rcWork.right - mi.rcWork.left - ww) / 2);
    const int y = g_shot ? 0 : mi.rcWork.top + std::max(0, (int)(mi.rcWork.bottom - mi.rcWork.top - wh) / 2);

    WNDCLASSEXW wc{sizeof wc};
    wc.lpfnWndProc = wndproc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = brush(col::INK);
    wc.lpszClassName = L"RaidouLauncher";
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    RegisterClassExW(&wc);
    // WS_CAPTION / WS_SYSMENU / WS_MINIMIZEBOX keep what a window does (taskbar minimise, Alt+F4, Alt+Space, the
    // shadow); WM_NCCALCSIZE takes the frame away, so the window is exactly its client area.
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    const wstring title = g_test ? L"Raidou Kuzunoha - launcher (test profile)" : L"Raidou Kuzunoha - launcher";
    HWND w = CreateWindowExW(g_shot ? WS_EX_TOOLWINDOW : 0, wc.lpszClassName, title.c_str(), style, x, y, ww, wh, nullptr,
                             nullptr, inst, nullptr);
    if (!w) return 1;
    SetWindowPos(w, nullptr, x, y, ww, wh, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    int ret = 0;
    if (g_shot) {
        ret = run_screenshots(full_path(shot_dir));
        DestroyWindow(w);
    } else {
        SetPropW(w, INSTANCE_PROP, (HANDLE)(ULONG_PTR)instance_tag());   // find_instance_window() of a second start
        if ((int)window_dpi(w) != g_dpi) {   // Windows put it on a monitor with another DPI after all
            apply_dpi((int)window_dpi(w));
            SetWindowPos(w, nullptr, 0, 0, S(WIN_W), S(WIN_H), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        HICON big = nullptr, small_icon = nullptr;
        LoadIconWithScaleDown(inst, MAKEINTRESOURCEW(1), S(32), S(32), &big);
        LoadIconWithScaleDown(inst, MAKEINTRESOURCEW(1), S(16), S(16), &small_icon);
        SendMessageW(w, WM_SETICON, ICON_BIG, (LPARAM)big);
        SendMessageW(w, WM_SETICON, ICON_SMALL, (LPARAM)small_icon);
        const BOOL dark = TRUE;   // Windows 10 / 11: a dark frame, round corners, a hairline border
        DwmSetWindowAttribute(w, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark);
        const int round = 2;   // DWMWCP_ROUND
        DwmSetWindowAttribute(w, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &round, sizeof round);
        const COLORREF edge = col::LINE;
        DwmSetWindowAttribute(w, 34 /* DWMWA_BORDER_COLOR */, &edge, sizeof edge);
        ShowWindow(w, show == SW_HIDE ? SW_SHOWNORMAL : show);
        UpdateWindow(w);
        focus_default();
        SetTimer(w, T_STATE, 1500, nullptr);   // the game started or closed elsewhere, files appearing
        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (msg.message == WM_KEYDOWN && (msg.hwnd == w || IsChild(w, msg.hwnd))) {
                const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                if (msg.wParam == VK_TAB && ctrl) {   // Ctrl+Tab / Ctrl+Shift+Tab: the next / previous page
                    const int step = (GetKeyState(VK_SHIFT) & 0x8000) ? P_COUNT - 1 : 1;
                    show_page((g_page + step) % P_COUNT);
                    SetFocus(tab_of_page());
                    continue;
                }
                if (msg.wParam == VK_RETURN) {   // Enter on a focused push button presses that button, not PLAY
                    const Ctl* c = find_ctl(GetFocus());
                    if (c && (c->kind == K_PUSH || c->kind == K_CAPTION)) {
                        SendMessageW(c->h, BM_CLICK, 0, 0);
                        continue;
                    }
                }
            }
            if (IsDialogMessageW(w, &msg)) continue;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        ret = (int)msg.wParam;
    }
    Gdiplus::GdiplusShutdown(gdip);
    if (SUCCEEDED(co)) CoUninitialize();
    return ret;
}
