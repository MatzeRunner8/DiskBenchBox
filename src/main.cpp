// DiskBenchBox - Oberflaeche (Win32, ein Fenster)
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <memory>
#include <string>
#include <vector>
#include <objidl.h>
namespace Gdiplus { using std::min; using std::max; }
#include <gdiplus.h>
#include "engine.h"
#include "theme.h"
#include "version.h"

using namespace gui;

namespace {

enum { CID_TARGET = 101, CID_SIZE, CID_COUNT, CID_UNIT, CID_ALL = 110, CID_ROW0 = 111, CID_STATUS = 120 };
enum {
    IDM_COPY = 200, IDM_SAVE, IDM_EXIT, IDM_ABOUT, IDM_SAVEIMG,
    IDM_PROFILE0 = 210, IDM_SEC0 = 220, IDM_INT0 = 240, IDM_DATA_RANDOM = 260, IDM_DATA_ZERO,
    IDM_LANG0 = 270, IDM_THEME0 = 280
};
enum { WM_APP_STATUS = WM_APP + 1, WM_APP_RESULT, WM_APP_ACTIVE, WM_APP_DONE };

struct Row { bool random; uint32_t blockKB; int q, t; };
constexpr int kRows = 4, kProfileCount = 2;
const Row kProfiles[kProfileCount][kRows] = {
    { { false, 1024, 8, 1 }, { false, 1024, 1, 1 }, { true, 4, 32, 1 }, { true, 4, 1, 1 } },      // Standard
    { { false, 1024, 8, 1 }, { false, 128, 32, 1 }, { true, 4, 32, 16 }, { true, 4, 1, 1 } },     // NVMe
};
const int kSizes[] = { 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384, 32768, 65536 };    // MiB
const int kSeconds[] = { 1, 3, 5, 10, 20, 30, 60 };
const int kIntervals[] = { 0, 1, 3, 5, 10, 30, 60 };
enum { UnitMB = 0, UnitGB, UnitIops, UnitUs, UnitCount };

struct Settings {
    std::wstring target = L"C:\\";
    int sizeMiB = 1024, count = 3, seconds = 5, interval = 5, unit = UnitMB, profile = 0;
    bool zero = false;
    std::wstring lang = L"auto";
    ThemeMode theme = ThemeMode::System;
    int x = INT_MIN, y = INT_MIN;
} g_set;

struct Target { std::wstring path, label; bool browse = false; };
struct Cell { bool has = false; bench::TestResult r; };
struct RunInfo { bool valid = false; std::wstring target; int sizeMiB = 0, count = 0, seconds = 0, interval = 0; bool zero = false; SYSTEMTIME when{}; };
struct Cols { COLORREF bg, cell, border, text, dim, acc[2]; } g_col;

HINSTANCE g_inst;
HWND g_wnd, g_target, g_size, g_count, g_unit, g_all, g_rowBtn[kRows], g_status;
HFONT g_fUi, g_fBold, g_fBig, g_fSmall;
HACCEL g_accel;
UINT g_dpi = 96;
bool g_de = true;
std::vector<Target> g_targets;
Cell g_cell[kRows][2];
RunInfo g_run;
int g_active = -1;              // Zeile*2 + Spalte des laufenden Tests
std::atomic<bool> g_cancel{ false };
HANDLE g_thread = nullptr;
bool g_running = false, g_closing = false;
int g_statusH = 0;

#define TR(de, en) (g_de ? L##de : L##en)

int S(int v) { return MulDiv(v, (int)g_dpi, 96); }

std::wstring Fmt(const wchar_t* f, ...)
{
    wchar_t b[1024];
    va_list a;
    va_start(a, f);
    _vsnwprintf_s(b, _TRUNCATE, f, a);
    va_end(a);
    return b;
}

std::wstring Num(double v, int dec)
{
    std::wstring s = Fmt(L"%.*f", dec, v);
    if (g_de) std::replace(s.begin(), s.end(), L'.', L',');
    return s;
}

std::wstring SizeLabel(int mib) { return mib >= 1024 ? Fmt(L"%d GiB", mib / 1024) : Fmt(L"%d MiB", mib); }

std::wstring RowName(const Row& r)
{
    return Fmt(L"%s%d%s", r.random ? L"RND" : L"SEQ", r.blockKB >= 1024 ? r.blockKB / 1024 : r.blockKB, r.blockKB >= 1024 ? L"M" : L"K");
}
std::wstring RowQt(const Row& r) { return Fmt(L"Q%dT%d", r.q, r.t); }

const wchar_t* UnitName(int u)
{
    switch (u) {
    case UnitGB: return L"GB/s";
    case UnitIops: return L"IOPS";
    case UnitUs: return L"\u00B5s";
    default: return L"MB/s";
    }
}

std::wstring ErrorText(DWORD e)
{
    wchar_t* m = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, e, 0, (LPWSTR)&m, 0, nullptr);
    std::wstring s = m ? m : L"";
    if (m) LocalFree(m);
    while (!s.empty() && (s.back() == L'\r' || s.back() == L'\n' || s.back() == L' ')) s.pop_back();
    return Fmt(L"%s (%lu)", s.c_str(), e);
}

int MsgBox(const std::wstring& text, UINT flags)
{
    return DarkMessageBox(g_wnd, text, APP_NAME, flags, TR("&Ja", "&Yes"), TR("&Nein", "&No"), L"OK", TR("Abbrechen", "Cancel"));
}

// ----------------------------------------------------------------------- Einstellungen (INI neben der EXE)

std::wstring IniPath()
{
    wchar_t p[1024];
    GetModuleFileNameW(nullptr, p, _countof(p));
    PathRemoveFileSpecW(p);
    return std::wstring(p) + L"\\DiskBenchBox.ini";
}

std::wstring IniStr(const wchar_t* key, const wchar_t* def)
{
    wchar_t b[1024];
    GetPrivateProfileStringW(L"Settings", key, def, b, _countof(b), IniPath().c_str());
    return b;
}
int IniInt(const wchar_t* key, int def) { return _wtoi(IniStr(key, std::to_wstring(def).c_str()).c_str()); }
void IniSet(const wchar_t* key, const std::wstring& v) { WritePrivateProfileStringW(L"Settings", key, v.c_str(), IniPath().c_str()); }

template <size_t N> int Nearest(const int (&list)[N], int v)
{
    int best = list[0];
    for (int x : list)
        if (std::abs(x - v) < std::abs(best - v)) best = x;
    return best;
}

void LoadSettings()
{
    g_set.target = IniStr(L"Target", L"C:\\");
    g_set.sizeMiB = Nearest(kSizes, IniInt(L"SizeMiB", 1024));
    g_set.count = std::clamp(IniInt(L"Count", 3), 1, 9);
    g_set.seconds = Nearest(kSeconds, IniInt(L"Seconds", 5));
    g_set.interval = Nearest(kIntervals, IniInt(L"Interval", 5));
    g_set.unit = std::clamp(IniInt(L"Unit", 0), 0, UnitCount - 1);
    g_set.profile = std::clamp(IniInt(L"Profile", 0), 0, kProfileCount - 1);
    g_set.zero = IniInt(L"ZeroData", 0) != 0;
    g_set.lang = IniStr(L"Language", L"auto");
    g_set.theme = ParseThemeMode(IniStr(L"Theme", L"system"));
    g_set.x = IniInt(L"X", INT_MIN);
    g_set.y = IniInt(L"Y", INT_MIN);
}

void SaveSettings()
{
    IniSet(L"Target", g_set.target);
    IniSet(L"SizeMiB", std::to_wstring(g_set.sizeMiB));
    IniSet(L"Count", std::to_wstring(g_set.count));
    IniSet(L"Seconds", std::to_wstring(g_set.seconds));
    IniSet(L"Interval", std::to_wstring(g_set.interval));
    IniSet(L"Unit", std::to_wstring(g_set.unit));
    IniSet(L"Profile", std::to_wstring(g_set.profile));
    IniSet(L"ZeroData", g_set.zero ? L"1" : L"0");
    IniSet(L"Language", g_set.lang);
    IniSet(L"Theme", ThemeModeName(g_set.theme));
    if (g_set.x != INT_MIN) {
        IniSet(L"X", std::to_wstring(g_set.x));
        IniSet(L"Y", std::to_wstring(g_set.y));
    }
}

void ResolveLanguage()
{
    std::wstring l = g_set.lang;
    wchar_t env[16];
    if (GetEnvironmentVariableW(L"DBB_LANG", env, _countof(env))) l = env;     // nur fuer Tests
    if (_wcsicmp(l.c_str(), L"de") == 0) g_de = true;
    else if (_wcsicmp(l.c_str(), L"en") == 0) g_de = false;
    else g_de = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_GERMAN;
}

void UpdateColors()
{
    if (IsDark()) {
        const Palette& p = Colors();
        g_col = { p.bg, p.listBg, p.border, p.text, p.textDim, { RGB(96, 170, 255), RGB(255, 168, 76) } };
    } else {
        g_col = { GetSysColor(COLOR_BTNFACE), GetSysColor(COLOR_WINDOW), RGB(200, 200, 200), GetSysColor(COLOR_WINDOWTEXT), RGB(96, 96, 96),
                  { RGB(0, 103, 192), RGB(196, 98, 0) } };
    }
}

// ----------------------------------------------------------------------- Ziele (Laufwerke, Ordner)

bool IsDir(const std::wstring& p)
{
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

void FillTargets()
{
    g_targets.clear();
    wchar_t drives[512] = {};
    GetLogicalDriveStringsW(_countof(drives) - 1, drives);
    for (const wchar_t* d = drives; *d; d += wcslen(d) + 1) {
        UINT type = GetDriveTypeW(d);
        if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE && type != DRIVE_REMOTE && type != DRIVE_RAMDISK) continue;
        ULARGE_INTEGER avail{}, total{}, free{};
        if (!GetDiskFreeSpaceExW(d, &avail, &total, &free) || total.QuadPart == 0) continue;
        double gib = 1024.0 * 1024.0 * 1024.0, t = (double)total.QuadPart / gib, u = (double)(total.QuadPart - free.QuadPart) / gib;
        int dec = t < 10 ? 1 : 0;
        Target tg;
        tg.path = d;
        tg.label = Fmt(L"%c:  %s %%  (%s / %s GiB)", d[0], Num(u / t * 100, 0).c_str(), Num(u, dec).c_str(), Num(t, dec).c_str());
        g_targets.push_back(tg);
    }
    if (g_set.target.size() > 3 && IsDir(g_set.target)) {     // eigener Ordner: Anzeige in der Mitte kuerzen
        wchar_t shortPath[64];
        std::wstring label = PathCompactPathExW(shortPath, g_set.target.c_str(), 36, 0) ? shortPath : g_set.target;
        g_targets.push_back({ g_set.target, label, false });
    }
    size_t sel = SIZE_MAX;
    for (size_t i = 0; i < g_targets.size(); i++)
        if (_wcsicmp(g_targets[i].path.c_str(), g_set.target.c_str()) == 0) sel = i;
    g_targets.push_back({ L"", TR("Ordner wählen …", "Choose folder …"), true });
    if (sel == SIZE_MAX) {
        sel = 0;
        g_set.target = g_targets[0].browse ? L"" : g_targets[0].path;
    }
    SendMessageW(g_target, CB_RESETCONTENT, 0, 0);
    for (auto& t : g_targets) SendMessageW(g_target, CB_ADDSTRING, 0, (LPARAM)t.label.c_str());
    SendMessageW(g_target, CB_SETCURSEL, (g_targets[sel].browse ? (WPARAM)-1 : sel), 0);
}

bool PickFolder(std::wstring& out)
{
    IFileOpenDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) return false;
    bool ok = false;
    DWORD opt = 0;
    dlg->GetOptions(&opt);
    dlg->SetOptions(opt | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    dlg->SetTitle(TR("Ordner für die Testdatei wählen", "Choose the folder for the test file"));
    if (SUCCEEDED(dlg->Show(g_wnd))) {
        IShellItem* it = nullptr;
        if (SUCCEEDED(dlg->GetResult(&it))) {
            PWSTR p = nullptr;
            if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &p)) && p) {
                out = p;
                CoTaskMemFree(p);
                ok = true;
            }
            it->Release();
        }
    }
    dlg->Release();
    return ok;
}

// ----------------------------------------------------------------------- Menue, Texte

HMENU BuildMenu()
{
    HMENU bar = CreateMenu();
    HMENU file = CreatePopupMenu();
    AppendMenuW(file, MF_STRING, IDM_COPY, TR("Ergebnis &kopieren\tStrg+C", "&Copy result\tCtrl+C"));
    AppendMenuW(file, MF_STRING, IDM_SAVE, TR("Ergebnis als &Text speichern …\tStrg+S", "&Save result as text …\tCtrl+S"));
    AppendMenuW(file, MF_STRING, IDM_SAVEIMG, TR("Ergebnis als &Bild speichern …\tStrg+B", "Save result as &image …\tCtrl+B"));
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(file, MF_STRING, IDM_EXIT, TR("&Beenden", "E&xit"));
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)file, TR("&Datei", "&File"));

    HMENU set = CreatePopupMenu();
    HMENU prof = CreatePopupMenu();
    AppendMenuW(prof, MF_STRING, IDM_PROFILE0, TR("&Standard (SATA, Festplatten, USB)", "&Default (SATA, hard disks, USB)"));
    AppendMenuW(prof, MF_STRING, IDM_PROFILE0 + 1, L"&NVMe-SSD");
    CheckMenuRadioItem(prof, IDM_PROFILE0, IDM_PROFILE0 + kProfileCount - 1, IDM_PROFILE0 + g_set.profile, MF_BYCOMMAND);
    AppendMenuW(set, MF_POPUP, (UINT_PTR)prof, TR("&Profil", "&Profile"));

    HMENU sec = CreatePopupMenu();
    for (int i = 0; i < (int)_countof(kSeconds); i++) {
        AppendMenuW(sec, MF_STRING, IDM_SEC0 + i, Fmt(L"%d s", kSeconds[i]).c_str());
        if (kSeconds[i] == g_set.seconds) CheckMenuRadioItem(sec, IDM_SEC0, IDM_SEC0 + (int)_countof(kSeconds) - 1, IDM_SEC0 + i, MF_BYCOMMAND);
    }
    AppendMenuW(set, MF_POPUP, (UINT_PTR)sec, TR("&Messdauer je Durchlauf", "&Measuring time per run"));

    HMENU itv = CreatePopupMenu();
    for (int i = 0; i < (int)_countof(kIntervals); i++) {
        AppendMenuW(itv, MF_STRING, IDM_INT0 + i, Fmt(L"%d s", kIntervals[i]).c_str());
        if (kIntervals[i] == g_set.interval) CheckMenuRadioItem(itv, IDM_INT0, IDM_INT0 + (int)_countof(kIntervals) - 1, IDM_INT0 + i, MF_BYCOMMAND);
    }
    AppendMenuW(set, MF_POPUP, (UINT_PTR)itv, TR("P&ause zwischen den Tests", "P&ause between tests"));

    HMENU data = CreatePopupMenu();
    AppendMenuW(data, MF_STRING, IDM_DATA_RANDOM, TR("&Zufallsdaten (empfohlen)", "&Random data (recommended)"));
    AppendMenuW(data, MF_STRING, IDM_DATA_ZERO, TR("&Nullen (komprimierbar)", "&Zeros (compressible)"));
    CheckMenuRadioItem(data, IDM_DATA_RANDOM, IDM_DATA_ZERO, g_set.zero ? IDM_DATA_ZERO : IDM_DATA_RANDOM, MF_BYCOMMAND);
    AppendMenuW(set, MF_POPUP, (UINT_PTR)data, TR("&Testdaten", "&Test data"));
    AppendMenuW(set, MF_SEPARATOR, 0, nullptr);

    HMENU lang = CreatePopupMenu();
    AppendMenuW(lang, MF_STRING, IDM_LANG0, TR("&Automatisch (Windows)", "&Automatic (Windows)"));
    AppendMenuW(lang, MF_STRING, IDM_LANG0 + 1, L"&Deutsch");
    AppendMenuW(lang, MF_STRING, IDM_LANG0 + 2, L"&English");
    int li = _wcsicmp(g_set.lang.c_str(), L"de") == 0 ? 1 : _wcsicmp(g_set.lang.c_str(), L"en") == 0 ? 2 : 0;
    CheckMenuRadioItem(lang, IDM_LANG0, IDM_LANG0 + 2, IDM_LANG0 + li, MF_BYCOMMAND);
    AppendMenuW(set, MF_POPUP, (UINT_PTR)lang, TR("&Sprache", "&Language"));

    HMENU th = CreatePopupMenu();
    AppendMenuW(th, MF_STRING, IDM_THEME0, TR("Wie &Windows", "Like &Windows"));
    AppendMenuW(th, MF_STRING, IDM_THEME0 + 1, TR("&Hell", "&Light"));
    AppendMenuW(th, MF_STRING, IDM_THEME0 + 2, TR("&Dunkel", "&Dark"));
    CheckMenuRadioItem(th, IDM_THEME0, IDM_THEME0 + 2, IDM_THEME0 + (int)g_set.theme, MF_BYCOMMAND);
    AppendMenuW(set, MF_POPUP, (UINT_PTR)th, TR("&Darstellung", "&Appearance"));
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)set, TR("&Einstellungen", "&Settings"));

    HMENU help = CreatePopupMenu();
    AppendMenuW(help, MF_STRING, IDM_ABOUT, TR("&Info …", "&About …"));
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)help, TR("&Hilfe", "&Help"));
    return bar;
}

void RebuildMenu()
{
    HMENU old = GetMenu(g_wnd);
    SetMenu(g_wnd, BuildMenu());
    if (old) DestroyMenu(old);
    if (g_running) EnableMenuItem(GetMenu(g_wnd), 1, MF_BYPOSITION | MF_GRAYED);
    DrawMenuBar(g_wnd);
}

void SetStatus(const std::wstring& s) { SendMessageW(g_status, SB_SETTEXTW, 0, (LPARAM)s.c_str()); }

void FillCombos()
{
    SendMessageW(g_size, CB_RESETCONTENT, 0, 0);
    for (int i = 0; i < (int)_countof(kSizes); i++) {
        SendMessageW(g_size, CB_ADDSTRING, 0, (LPARAM)SizeLabel(kSizes[i]).c_str());
        if (kSizes[i] == g_set.sizeMiB) SendMessageW(g_size, CB_SETCURSEL, i, 0);
    }
    SendMessageW(g_count, CB_RESETCONTENT, 0, 0);
    for (int i = 1; i <= 9; i++) SendMessageW(g_count, CB_ADDSTRING, 0, (LPARAM)Fmt(L"%d \u00D7", i).c_str());
    SendMessageW(g_count, CB_SETCURSEL, g_set.count - 1, 0);
    SendMessageW(g_unit, CB_RESETCONTENT, 0, 0);
    for (int i = 0; i < UnitCount; i++) SendMessageW(g_unit, CB_ADDSTRING, 0, (LPARAM)UnitName(i));
    SendMessageW(g_unit, CB_SETCURSEL, g_set.unit, 0);
}

void UpdateTexts()
{
    SetWindowTextW(g_all, g_running ? TR("Stopp", "Stop") : TR("Alle Tests", "All tests"));
    for (int i = 0; i < kRows; i++) {
        const Row& r = kProfiles[g_set.profile][i];
        SetWindowTextW(g_rowBtn[i], (RowName(r) + L"\r\n" + RowQt(r)).c_str());
    }
    FillTargets();
    if (!g_running) SetStatus(TR("Bereit", "Ready"));
    InvalidateRect(g_wnd, nullptr, FALSE);
}

// ----------------------------------------------------------------------- Anordnung, Zeichnen

RECT CellRect(int row, int col)
{
    int x = S(col == 0 ? 140 : 348), y = S(80 + row * 68);
    return { x, y, x + S(200), y + S(62) };
}

void CreateFonts()
{
    for (HFONT* f : { &g_fUi, &g_fBold, &g_fBig, &g_fSmall })
        if (*f) DeleteObject(*f);
    auto mk = [](int pt, int weight) {
        return CreateFontW(-MulDiv(pt, (int)g_dpi, 72), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    };
    g_fUi = mk(9, FW_NORMAL);
    g_fBold = mk(9, FW_SEMIBOLD);
    g_fBig = mk(18, FW_SEMIBOLD);
    g_fSmall = mk(8, FW_NORMAL);
}

void Layout()
{
    for (HWND h : { g_target, g_size, g_count, g_unit, g_status }) SendMessageW(h, WM_SETFONT, (WPARAM)g_fUi, TRUE);
    SendMessageW(g_all, WM_SETFONT, (WPARAM)g_fBold, TRUE);
    for (HWND h : g_rowBtn) SendMessageW(h, WM_SETFONT, (WPARAM)g_fBold, TRUE);

    MoveWindow(g_target, S(12), S(12), S(250), S(400), TRUE);
    MoveWindow(g_size, S(270), S(12), S(90), S(400), TRUE);
    MoveWindow(g_count, S(368), S(12), S(62), S(400), TRUE);
    MoveWindow(g_unit, S(438), S(12), S(110), S(400), TRUE);
    MoveWindow(g_all, S(12), S(45), S(120), S(29), TRUE);
    for (int i = 0; i < kRows; i++) MoveWindow(g_rowBtn[i], S(12), S(80 + i * 68), S(120), S(62), TRUE);

    SendMessageW(g_status, WM_SIZE, 0, 0);
    RECT sr;
    GetWindowRect(g_status, &sr);
    g_statusH = sr.bottom - sr.top;
    RECT wr{ 0, 0, S(560), S(80 + kRows * 68 - 6 + 12) + g_statusH };
    AdjustWindowRectExForDpi(&wr, (DWORD)GetWindowLongW(g_wnd, GWL_STYLE), TRUE, (DWORD)GetWindowLongW(g_wnd, GWL_EXSTYLE), g_dpi);
    SetWindowPos(g_wnd, nullptr, 0, 0, wr.right - wr.left, wr.bottom - wr.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    SendMessageW(g_status, WM_SIZE, 0, 0);
    InvalidateRect(g_wnd, nullptr, TRUE);
}

COLORREF Blend(COLORREF a, COLORREF b, double t)
{
    auto m = [t](int x, int y) { return (int)std::lround(x + (y - x) * t); };
    return RGB(m(GetRValue(a), GetRValue(b)), m(GetGValue(a), GetGValue(b)), m(GetBValue(a), GetBValue(b)));
}

void DrawCell(HDC dc, int row, int col)
{
    RECT r = CellRect(row, col);
    const Cell& c = g_cell[row][col];
    bool active = g_active == row * 2 + col;
    int rad = S(8);

    HRGN rgn = CreateRoundRectRgn(r.left, r.top, r.right + 1, r.bottom + 1, rad, rad);
    HBRUSH bCell = CreateSolidBrush(g_col.cell);
    FillRgn(dc, rgn, bCell);
    DeleteObject(bCell);
    if (c.has) {    // Balken: logarithmisch, 100.000 MB/s = volle Breite
        double f = std::clamp(std::log10(c.r.mbps + 1.0) / 5.0, 0.0, 1.0);
        RECT bar = r;
        bar.right = r.left + (LONG)std::lround((r.right - r.left) * f);
        SelectClipRgn(dc, rgn);
        HBRUSH bBar = CreateSolidBrush(Blend(g_col.cell, g_col.acc[col], IsDark() ? 0.30 : 0.18));
        FillRect(dc, &bar, bBar);
        DeleteObject(bBar);
        SelectClipRgn(dc, nullptr);
    }
    DeleteObject(rgn);
    HPEN pen = CreatePen(PS_SOLID, active ? S(2) : 1, active ? g_col.acc[col] : g_col.border);
    HGDIOBJ op = SelectObject(dc, pen), ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
    RoundRect(dc, r.left, r.top, r.right, r.bottom, rad, rad);
    SelectObject(dc, op);
    SelectObject(dc, ob);
    DeleteObject(pen);

    SetBkMode(dc, TRANSPARENT);
    RECT big{ r.left + S(10), r.top + S(4), r.right - S(12), r.top + S(40) };
    RECT rSub{ r.left + S(10), r.top + S(40), r.right - S(12), r.bottom - S(5) };
    std::wstring v, sub;
    if (c.has) {
        std::wstring mb = Num(c.r.mbps, 2) + L" MB/s", io = Num(c.r.iops, 0) + L" IOPS", us = Num(c.r.latencyUs, 1) + L" \u00B5s";
        switch (g_set.unit) {
        case UnitGB: v = Num(c.r.mbps / 1000.0, 3); sub = io + L"  \u00B7  " + us; break;
        case UnitIops: v = Num(c.r.iops, 0); sub = mb + L"  \u00B7  " + us; break;
        case UnitUs: v = Num(c.r.latencyUs, 1); sub = mb + L"  \u00B7  " + io; break;
        default: v = Num(c.r.mbps, 2); sub = io + L"  \u00B7  " + us; break;
        }
    } else {
        v = active ? L"\u2026" : L"\u2013";
    }
    HGDIOBJ of = SelectObject(dc, g_fBig);
    SetTextColor(dc, c.has ? g_col.text : g_col.dim);
    DrawTextW(dc, v.c_str(), -1, &big, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, g_fSmall);
    SetTextColor(dc, g_col.dim);
    DrawTextW(dc, sub.c_str(), -1, &rSub, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(dc, of);
}

void Paint(HWND h)
{
    PAINTSTRUCT ps;
    HDC wdc = BeginPaint(h, &ps);
    RECT rc;
    GetClientRect(h, &rc);
    rc.bottom = std::max(0L, rc.bottom - g_statusH);
    HDC dc = CreateCompatibleDC(wdc);
    HBITMAP bmp = CreateCompatibleBitmap(wdc, std::max(1L, rc.right), std::max(1L, rc.bottom));
    HGDIOBJ obmp = SelectObject(dc, bmp);
    HBRUSH bg = CreateSolidBrush(g_col.bg);
    FillRect(dc, &rc, bg);
    DeleteObject(bg);

    SetBkMode(dc, TRANSPARENT);
    HGDIOBJ of = SelectObject(dc, g_fBold);
    for (int col = 0; col < 2; col++) {
        RECT cr = CellRect(0, col);
        RECT hr{ cr.left, S(45), cr.right, S(74) };
        std::wstring t = Fmt(L"%s  [%s]", col ? TR("Schreiben", "Write") : TR("Lesen", "Read"), UnitName(g_set.unit));
        SetTextColor(dc, g_col.acc[col]);
        DrawTextW(dc, t.c_str(), -1, &hr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
    SelectObject(dc, of);
    for (int row = 0; row < kRows; row++)
        for (int col = 0; col < 2; col++) DrawCell(dc, row, col);

    BitBlt(wdc, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, obmp);
    DeleteObject(bmp);
    DeleteDC(dc);
    EndPaint(h, &ps);
}

// ----------------------------------------------------------------------- Ergebnistext

std::wstring Report()
{
    std::wstring s = Fmt(L"%s %s (Build %d)\r\n", APP_NAME, APP_VERSION, APP_BUILD);
    s += L"------------------------------------------------------------------------------\r\n";
    s += TR("* MB/s = 1.000.000 Bytes/s, GB/s = 1.000 MB/s, KiB = 1.024 Bytes\r\n", "* MB/s = 1,000,000 bytes/s, GB/s = 1,000 MB/s, KiB = 1,024 bytes\r\n");
    s += TR("* Bester Wert aus den Durchläufen, ungepuffert (ohne Windows-Cache)\r\n", "* Best value of the runs, unbuffered (no Windows cache)\r\n");
    for (int col = 0; col < 2; col++) {
        s += col ? TR("\r\n[Schreiben]\r\n", "\r\n[Write]\r\n") : TR("\r\n[Lesen]\r\n", "\r\n[Read]\r\n");
        for (int row = 0; row < kRows; row++) {
            const Row& r = kProfiles[g_set.profile][row];
            const Cell& c = g_cell[row][col];
            std::wstring name = Fmt(L"  %-7s (Q=%3d, T=%2d): ", RowName(r).c_str(), r.q, r.t);
            if (c.has)
                s += name + Fmt(L"%10s MB/s [%9s IOPS] <%9s \u00B5s>\r\n", Num(c.r.mbps, 2).c_str(), Num(c.r.iops, 0).c_str(), Num(c.r.latencyUs, 1).c_str());
            else
                s += name + L"         -\r\n";
        }
    }
    s += L"\r\n";
    if (g_run.valid) {
        s += Fmt(TR("  Ziel: %s\r\n", "Target: %s\r\n"), g_run.target.c_str());
        s += Fmt(TR("  Test: %s, %d Durchläufe, Messdauer %d s, Pause %d s, %s\r\n", "  Test: %s, %d runs, measuring time %d s, pause %d s, %s\r\n"),
            SizeLabel(g_run.sizeMiB).c_str(), g_run.count, g_run.seconds, g_run.interval,
            g_run.zero ? TR("Nullen", "zeros") : TR("Zufallsdaten", "random data"));
        s += Fmt(TR(" Datum: %04d-%02d-%02d %02d:%02d\r\n", "  Date: %04d-%02d-%02d %02d:%02d\r\n"), g_run.when.wYear, g_run.when.wMonth, g_run.when.wDay,
            g_run.when.wHour, g_run.when.wMinute);
    }
    using Fn = LONG(WINAPI*)(OSVERSIONINFOW*);
    auto f = (Fn)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
    OSVERSIONINFOW v{ sizeof v };
    if (f && f(&v) == 0) s += Fmt(L"System: Windows %lu.%lu Build %lu\r\n", v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber);
    return s;
}

void CopyReport()
{
    std::wstring s = Report();
    if (!OpenClipboard(g_wnd)) return;
    EmptyClipboard();
    size_t bytes = (s.size() + 1) * sizeof(wchar_t);
    if (HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
        memcpy(GlobalLock(g), s.c_str(), bytes);
        GlobalUnlock(g);
        if (!SetClipboardData(CF_UNICODETEXT, g)) GlobalFree(g);
    }
    CloseClipboard();
    if (!g_running) SetStatus(TR("Ergebnis in die Zwischenablage kopiert", "Result copied to the clipboard"));
}

void SaveReport()
{
    wchar_t file[1024] = L"DiskBenchBox.txt";
    OPENFILENAMEW ofn{ sizeof ofn };
    ofn.hwndOwner = g_wnd;
    ofn.lpstrFilter = g_de ? L"Textdatei (*.txt)\0*.txt\0" : L"Text file (*.txt)\0*.txt\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = _countof(file);
    ofn.lpstrDefExt = L"txt";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&ofn)) return;
    std::wstring s = Report();
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string u(3 + (size_t)n, '\0');
    memcpy(u.data(), "\xEF\xBB\xBF", 3);
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), u.data() + 3, n, nullptr, nullptr);
    HANDLE h = CreateFileW(file, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD wr = 0;
    bool ok = h != INVALID_HANDLE_VALUE && WriteFile(h, u.data(), (DWORD)u.size(), &wr, nullptr) && wr == u.size();
    DWORD e = GetLastError();
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    if (!ok) MsgBox(TR("Die Datei konnte nicht geschrieben werden:\n", "The file could not be written:\n") + ErrorText(e), MB_OK | MB_ICONERROR);
}

// Fensterinhalt (Auswahl, Knoepfe, Ergebnisse, Statuszeile) als PNG speichern
void SaveImage()
{
    wchar_t file[1024];
    bool ask = GetEnvironmentVariableW(L"DBB_SHOT", file, _countof(file)) == 0;     // Umgebungsvariable nur fuer Tests
    if (ask) {
        SYSTEMTIME st;
        GetLocalTime(&st);
        swprintf_s(file, L"DiskBenchBox_%04d%02d%02d_%02d%02d%02d.png", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        OPENFILENAMEW ofn{ sizeof ofn };
        ofn.hwndOwner = g_wnd;
        ofn.lpstrFilter = g_de ? L"PNG-Bild (*.png)\0*.png\0" : L"PNG image (*.png)\0*.png\0";
        ofn.lpstrFile = file;
        ofn.nMaxFile = _countof(file);
        ofn.lpstrDefExt = L"png";
        ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
        if (!GetSaveFileNameW(&ofn)) return;
    }
    UpdateWindow(g_wnd);
    RECT rc;
    GetClientRect(g_wnd, &rc);
    HDC wdc = GetDC(g_wnd);
    HDC dc = CreateCompatibleDC(wdc);
    HBITMAP bmp = CreateCompatibleBitmap(wdc, std::max(1L, rc.right), std::max(1L, rc.bottom));
    HGDIOBJ ob = SelectObject(dc, bmp);
    bool ok = PrintWindow(g_wnd, dc, PW_CLIENTONLY | 2 /* PW_RENDERFULLCONTENT */) != FALSE;
    SelectObject(dc, ob);
    DeleteDC(dc);
    ReleaseDC(g_wnd, wdc);
    if (ok) {
        ok = false;
        Gdiplus::GdiplusStartupInput in;
        ULONG_PTR token = 0;
        if (Gdiplus::GdiplusStartup(&token, &in, nullptr) == Gdiplus::Ok) {
            {
                Gdiplus::Bitmap img(bmp, nullptr);
                const CLSID png = { 0x557CF406, 0x1A04, 0x11D3, { 0x9A, 0x73, 0x00, 0x00, 0xF8, 0x1E, 0xF3, 0x2E } };
                ok = img.Save(file, &png, nullptr) == Gdiplus::Ok;
            }
            Gdiplus::GdiplusShutdown(token);
        }
    }
    DeleteObject(bmp);
    if (!ok) MsgBox(TR("Das Bild konnte nicht gespeichert werden.", "The image could not be saved."), MB_OK | MB_ICONERROR);
    else if (!g_running) SetStatus(TR("Bild gespeichert: ", "Image saved: ") + std::wstring(PathFindFileNameW(file)));
}

// ----------------------------------------------------------------------- Messlauf (eigener Thread)

struct Job {
    HWND wnd;
    std::wstring dir;
    uint64_t size;
    int count, seconds, interval, profile;
    bool zero;
    unsigned rows;
};

void PostStatus(HWND w, const std::wstring& s) { PostMessageW(w, WM_APP_STATUS, 0, (LPARAM) new std::wstring(s)); }

DWORD WINAPI JobProc(void* param)
{
    std::unique_ptr<Job> j((Job*)param);
    SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED);    // kein Energiesparen mitten in der Messung
    bench::TestFile file;
    int last = -1, stage = 1;
    DWORD err = file.Create(j->dir, j->size, j->zero, g_cancel, [&](int pct) {
        if (pct == last) return;
        last = pct;
        PostStatus(j->wnd, Fmt(TR("Testdatei wird angelegt … %d %%", "Creating test file … %d %%"), pct));
    });
    if (!err) {
        stage = 2;
        bool first = true;
        for (int wr = 0; wr < 2 && !err; wr++)
            for (int row = 0; row < kRows && !err; row++) {
                if (!(j->rows & (1u << row))) continue;
                const Row& rw = kProfiles[j->profile][row];
                bench::TestSpec sp{ rw.random, rw.blockKB * 1024, rw.q, rw.t, wr == 1 };
                std::wstring name = RowName(rw) + L" " + RowQt(rw) + L" \u2013 " + (wr ? TR("Schreiben", "Write") : TR("Lesen", "Read"));
                if (!first)
                    for (int s = j->interval * 10; s > 0 && !g_cancel.load(); s--) {
                        if (s % 10 == 0) PostStatus(j->wnd, Fmt(TR("Pause vor %s … %d s", "Pause before %s … %d s"), name.c_str(), s / 10));
                        Sleep(100);
                    }
                first = false;
                if (g_cancel.load()) {
                    err = ERROR_CANCELLED;
                    break;
                }
                PostMessageW(j->wnd, WM_APP_ACTIVE, (WPARAM)(row * 2 + wr), 0);
                PostStatus(j->wnd, name + TR(" \u2013 Vorlauf", " \u2013 warm-up"));
                bench::TestResult r = bench::RunTest(file.Path(), file.Size(), sp, 1.0, j->zero, g_cancel);
                bench::TestResult best;
                for (int i = 1; i <= j->count && r.ok; i++) {
                    PostStatus(j->wnd, Fmt(L"%s  (%d/%d)", name.c_str(), i, j->count));
                    r = bench::RunTest(file.Path(), file.Size(), sp, (double)j->seconds, j->zero, g_cancel);
                    if (!r.ok) break;
                    if (!best.ok || r.mbps > best.mbps) {
                        best.mbps = r.mbps;
                        best.iops = r.iops;
                    }
                    if (!best.ok || (r.latencyUs > 0 && r.latencyUs < best.latencyUs)) best.latencyUs = r.latencyUs;
                    best.ok = true;
                    PostMessageW(j->wnd, WM_APP_RESULT, (WPARAM)(row * 2 + wr), (LPARAM) new bench::TestResult(best));
                }
                if (!r.ok) err = r.error ? r.error : ERROR_GEN_FAILURE;
            }
    }
    file.Remove();
    SetThreadExecutionState(ES_CONTINUOUS);
    PostMessageW(j->wnd, WM_APP_DONE, err, stage);
    return 0;
}

void SetRunning(bool on)
{
    g_running = on;
    for (HWND h : { g_target, g_size, g_count }) EnableWindow(h, !on);
    for (HWND h : g_rowBtn) EnableWindow(h, !on);
    EnableWindow(g_all, TRUE);
    SetWindowTextW(g_all, on ? TR("Stopp", "Stop") : TR("Alle Tests", "All tests"));
    EnableMenuItem(GetMenu(g_wnd), 1, MF_BYPOSITION | (on ? MF_GRAYED : MF_ENABLED));
    DrawMenuBar(g_wnd);
}

void StartRun(unsigned rows)
{
    if (g_running) return;
    std::wstring dir = g_set.target;
    if (dir.empty() || !IsDir(dir)) {
        MsgBox(TR("Das Ziel ist nicht erreichbar. Bitte ein Laufwerk oder einen Ordner wählen.", "The target is not available. Please choose a drive or folder."),
            MB_OK | MB_ICONWARNING);
        FillTargets();
        return;
    }
    uint64_t size = (uint64_t)g_set.sizeMiB << 20;
    ULARGE_INTEGER avail{};
    if (GetDiskFreeSpaceExW(dir.c_str(), &avail, nullptr, nullptr) && avail.QuadPart < size + (64ull << 20)) {
        MsgBox(Fmt(TR("Auf dem Ziel ist zu wenig Platz frei: Die Testdatei braucht %s, frei sind %s GiB.",
                       "Not enough free space on the target: the test file needs %s, %s GiB are free."),
                   SizeLabel(g_set.sizeMiB).c_str(), Num((double)avail.QuadPart / (1024.0 * 1024.0 * 1024.0), 1).c_str()),
            MB_OK | MB_ICONWARNING);
        return;
    }
    for (int row = 0; row < kRows; row++)
        if (rows & (1u << row)) g_cell[row][0] = g_cell[row][1] = Cell{};
    g_run = { true, dir, g_set.sizeMiB, g_set.count, g_set.seconds, g_set.interval, g_set.zero, {} };
    GetLocalTime(&g_run.when);
    g_cancel.store(false);
    g_active = -1;
    Job* j = new Job{ g_wnd, dir, size, g_set.count, g_set.seconds, g_set.interval, g_set.profile, g_set.zero, rows };
    g_thread = CreateThread(nullptr, 0, JobProc, j, 0, nullptr);
    if (!g_thread) {
        delete j;
        MsgBox(ErrorText(GetLastError()), MB_OK | MB_ICONERROR);
        return;
    }
    SetRunning(true);
    InvalidateRect(g_wnd, nullptr, FALSE);
}

void StopRun()
{
    if (!g_running) return;
    g_cancel.store(true);
    EnableWindow(g_all, FALSE);
    SetStatus(TR("Wird abgebrochen …", "Cancelling …"));
}

// ----------------------------------------------------------------------- Fenster

void About()
{
    MsgBox(Fmt(TR("%s %s (Build %d)\n\nMisst Lese- und Schreibleistung von Laufwerken: fortlaufend und wahlfrei, "
                  "ungepuffert, mit eigenem Messmodul.\n\nPortabel: Die Einstellungen liegen in DiskBenchBox.ini neben dem Programm. "
                  "Keine Internetverbindung, keine Aktualisierungsprüfung.\n\n\u00A9 2026 justbox, MIT-Lizenz",
                  "%s %s (build %d)\n\nMeasures read and write performance of drives: sequential and random, "
                  "unbuffered, with its own measuring engine.\n\nPortable: the settings are stored in DiskBenchBox.ini next to the program. "
                  "No internet connection, no update check.\n\n\u00A9 2026 justbox, MIT license"),
               APP_NAME, APP_VERSION, APP_BUILD),
        MB_OK | MB_ICONINFORMATION);
}

void OnCommand(int id, int code)
{
    if (id == CID_ALL) { g_running ? StopRun() : StartRun((1u << kRows) - 1); return; }
    if (id >= CID_ROW0 && id < CID_ROW0 + kRows) { StartRun(1u << (id - CID_ROW0)); return; }
    if (code == CBN_SELCHANGE) {
        int sel = (int)SendMessageW(id == CID_TARGET ? g_target : id == CID_SIZE ? g_size : id == CID_COUNT ? g_count : g_unit, CB_GETCURSEL, 0, 0);
        if (sel < 0) return;
        switch (id) {
        case CID_TARGET:
            if ((size_t)sel < g_targets.size()) {
                if (g_targets[(size_t)sel].browse) {
                    std::wstring p;
                    if (PickFolder(p)) g_set.target = p;
                    FillTargets();
                } else g_set.target = g_targets[(size_t)sel].path;
            }
            break;
        case CID_SIZE: g_set.sizeMiB = kSizes[sel]; break;
        case CID_COUNT: g_set.count = sel + 1; break;
        case CID_UNIT: g_set.unit = sel; InvalidateRect(g_wnd, nullptr, FALSE); break;
        }
        return;
    }
    if (id == CID_TARGET && code == CBN_DROPDOWN) { FillTargets(); return; }
    if (id >= IDM_PROFILE0 && id < IDM_PROFILE0 + kProfileCount) {
        if (g_running || g_set.profile == id - IDM_PROFILE0) return;
        g_set.profile = id - IDM_PROFILE0;
        for (auto& row : g_cell)
            for (auto& c : row) c = Cell{};
        g_run.valid = false;
        RebuildMenu();
        UpdateTexts();
        return;
    }
    if (id >= IDM_SEC0 && id < IDM_SEC0 + (int)_countof(kSeconds)) { g_set.seconds = kSeconds[id - IDM_SEC0]; RebuildMenu(); return; }
    if (id >= IDM_INT0 && id < IDM_INT0 + (int)_countof(kIntervals)) { g_set.interval = kIntervals[id - IDM_INT0]; RebuildMenu(); return; }
    if (id >= IDM_LANG0 && id <= IDM_LANG0 + 2) {
        if (g_running) return;
        g_set.lang = id == IDM_LANG0 ? L"auto" : id == IDM_LANG0 + 1 ? L"de" : L"en";
        ResolveLanguage();
        RebuildMenu();
        UpdateTexts();
        return;
    }
    if (id >= IDM_THEME0 && id <= IDM_THEME0 + 2) {
        g_set.theme = (ThemeMode)(id - IDM_THEME0);
        ThemeSetMode(g_set.theme);
        UpdateColors();
        ThemeApply(g_wnd);
        RebuildMenu();
        return;
    }
    switch (id) {
    case IDM_DATA_RANDOM:
    case IDM_DATA_ZERO: g_set.zero = id == IDM_DATA_ZERO; RebuildMenu(); break;
    case IDM_COPY: CopyReport(); break;
    case IDM_SAVE: SaveReport(); break;
    case IDM_SAVEIMG: SaveImage(); break;
    case IDM_ABOUT: About(); break;
    case IDM_EXIT: SendMessageW(g_wnd, WM_CLOSE, 0, 0); break;
    }
}

HWND MakeCombo(HWND parent, int id)
{
    return CreateWindowExW(0, WC_COMBOBOXW, nullptr, WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, 0, 0, 10, 10, parent,
        (HMENU)(INT_PTR)id, g_inst, nullptr);
}

HWND MakeButton(HWND parent, int id, DWORD style)
{
    return CreateWindowExW(0, WC_BUTTONW, nullptr, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON | style, 0, 0, 10, 10, parent, (HMENU)(INT_PTR)id,
        g_inst, nullptr);
}

LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_ERASEBKGND) return 1;     // alles wird in WM_PAINT gezeichnet
    LRESULT tr = 0;
    if (ThemeWindowMessage(h, msg, wp, lp, &tr)) return tr;
    switch (msg) {
    case WM_CREATE:
        g_wnd = h;
        g_dpi = GetDpiForWindow(h);
        g_target = MakeCombo(h, CID_TARGET);
        g_size = MakeCombo(h, CID_SIZE);
        g_count = MakeCombo(h, CID_COUNT);
        g_unit = MakeCombo(h, CID_UNIT);
        g_all = MakeButton(h, CID_ALL, 0);
        for (int i = 0; i < kRows; i++) g_rowBtn[i] = MakeButton(h, CID_ROW0 + i, BS_MULTILINE);
        g_status = CreateWindowExW(0, STATUSCLASSNAMEW, nullptr, WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, h, (HMENU)(INT_PTR)CID_STATUS, g_inst, nullptr);
        SetMenu(h, BuildMenu());
        CreateFonts();
        FillCombos();
        Layout();
        UpdateTexts();
        ThemeApply(h);
        return 0;
    case WM_PAINT:
        Paint(h);
        return 0;
    case WM_COMMAND:
        OnCommand(LOWORD(wp), HIWORD(wp));
        return 0;
    case WM_DPICHANGED: {
        g_dpi = HIWORD(wp);
        RECT* r = (RECT*)lp;
        SetWindowPos(h, nullptr, r->left, r->top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        CreateFonts();
        Layout();
        return 0;
    }
    case WM_SETTINGCHANGE:
    case WM_SYSCOLORCHANGE:
        if (ThemeUpdate()) ThemeApply(h);
        UpdateColors();
        InvalidateRect(h, nullptr, FALSE);
        break;
    case WM_APP_STATUS: {
        std::unique_ptr<std::wstring> s((std::wstring*)lp);
        if (g_running && !g_cancel.load()) SetStatus(*s);
        return 0;
    }
    case WM_APP_ACTIVE:
        g_active = (int)wp;
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_APP_RESULT: {
        std::unique_ptr<bench::TestResult> r((bench::TestResult*)lp);
        int row = (int)wp / 2, col = (int)wp % 2;
        if (row >= 0 && row < kRows) g_cell[row][col] = { true, *r };
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    case WM_APP_DONE: {
        if (g_thread) {
            WaitForSingleObject(g_thread, INFINITE);
            CloseHandle(g_thread);
            g_thread = nullptr;
        }
        g_active = -1;
        SetRunning(false);
        FillTargets();
        InvalidateRect(h, nullptr, FALSE);
        DWORD err = (DWORD)wp;
        if (g_closing) {
            DestroyWindow(h);
            return 0;
        }
        if (!err) SetStatus(TR("Fertig", "Finished"));
        else if (err == ERROR_CANCELLED) SetStatus(TR("Abgebrochen", "Cancelled"));
        else {
            SetStatus(TR("Fehler", "Error"));
            MsgBox((lp == 1 ? TR("Die Testdatei konnte nicht angelegt werden:\n", "The test file could not be created:\n")
                            : TR("Der Test ist fehlgeschlagen:\n", "The test failed:\n")) + ErrorText(err),
                MB_OK | MB_ICONERROR);
        }
        return 0;
    }
    case WM_CLOSE:
        if (g_running) {    // erst sauber abbrechen (Testdatei entfernen), dann schliessen
            g_closing = true;
            StopRun();
            return 0;
        }
        DestroyWindow(h);
        return 0;
    case WM_DESTROY: {
        RECT r;
        if (!IsIconic(h) && GetWindowRect(h, &r)) {
            g_set.x = r.left;
            g_set.y = r.top;
        }
        SaveSettings();
        PostQuitMessage(0);
        return 0;
    }
    }
    return DefWindowProcW(h, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show)
{
    g_inst = inst;
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    INITCOMMONCONTROLSEX icc{ sizeof icc, ICC_STANDARD_CLASSES | ICC_BAR_CLASSES };
    InitCommonControlsEx(&icc);

    LoadSettings();
    ResolveLanguage();
    wchar_t env[16];
    if (GetEnvironmentVariableW(L"DBB_THEME", env, _countof(env))) g_set.theme = ParseThemeMode(env);     // nur fuer Tests
    ThemeInit(g_set.theme);
    UpdateColors();

    WNDCLASSEXW wc{ sizeof wc };
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.hIconSm = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    wc.lpszClassName = L"DiskBenchBoxMainWnd";
    RegisterClassExW(&wc);

    int x = CW_USEDEFAULT, y = CW_USEDEFAULT;
    if (g_set.x != INT_MIN) {
        POINT pt{ g_set.x + 40, g_set.y + 20 };
        if (MonitorFromPoint(pt, MONITOR_DEFAULTTONULL)) {
            x = g_set.x;
            y = g_set.y;
        }
    }
    HWND w = CreateWindowExW(0, wc.lpszClassName, APP_NAME, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN, x, y, 600, 420,
        nullptr, nullptr, inst, nullptr);
    if (!w) return 1;

    ACCEL acc[] = { { FVIRTKEY | FCONTROL, 'C', IDM_COPY }, { FVIRTKEY | FCONTROL, 'S', IDM_SAVE }, { FVIRTKEY | FCONTROL, 'B', IDM_SAVEIMG } };
    g_accel = CreateAcceleratorTableW(acc, _countof(acc));
    ShowWindow(w, show);
    UpdateWindow(w);

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (TranslateAcceleratorW(w, g_accel, &m)) continue;
        if (IsDialogMessageW(w, &m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    CoUninitialize();
    return 0;
}
