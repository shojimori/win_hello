#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "launcher.h"
#include "pet.h"
#include <string>
#include <vector>
#include <thread>
#include <cwctype>
#include <wininet.h>
#include <shellapi.h>
#pragma comment(lib, "wininet.lib")
#pragma comment(lib, "shell32.lib")

// Cursor Pet Launcher: a small Stream Deck-like panel of tiles. Tiles
// are read from launcher.txt next to mugi.exe on every open, so the file
// can be edited freely while the app runs. One tile per line:
//   label | kind | target
// kinds: lock (lock the workstation), open (app / file / folder),
// url (open a page), run (execute a command line), type (type the text
// into the window that had focus), get (fire an HTTP GET only).
namespace launcher {
namespace {
constexpr wchar_t kClass[] = L"Mugi.Launcher.00E0DC30";
constexpr wchar_t kTitle[] = L"ムギランチャ";
constexpr UINT kGetResult = WM_APP + 7;
constexpr int kFirstTile = 5000;
constexpr int kCols = 3, kTileW = 104, kTileH = 88, kGap = 10, kMargin = 12;
constexpr int kStatusH = 24;
constexpr int kStripH = 26; // auxiliary pet-settings strip at the bottom
constexpr int kPetMenu = 6001;

struct Tile {
    std::wstring label;
    std::wstring kind;
    std::wstring target;
    bool admin = false; // run / open tiles: elevated
};

HINSTANCE inst;
HWND panel;
HWND status;
HWND kindLabel;
HWND petBtn;
HWND returnFocus;
HFONT labelFont;
HBRUSH bgBrush; // washi-cream panel background
HBRUSH tileBrush;
HBRUSH tileBrushPressed;
HBRUSH goldBrush;
HBRUSH aiBrush;
std::vector<Tile> tiles;
std::vector<HWND> buttons;

std::wstring ConfigPath()
{
    std::wstring path(32768, L'\0');
    DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (!length || length >= path.size()) return L"launcher.txt";
    path.resize(length);
    path.resize(path.find_last_of(L'\\') + 1);
    return path + L"launcher.txt";
}

std::wstring Trim(const std::wstring& s)
{
    size_t b = s.find_first_not_of(L" \t\r\n");
    if (b == std::wstring::npos) return L"";
    size_t e = s.find_last_not_of(L" \t\r\n");
    return s.substr(b, e - b + 1);
}

std::wstring Lower(std::wstring s)
{
    for (auto& c : s) c = static_cast<wchar_t>(towlower(c));
    return s;
}

std::wstring Expand(const std::wstring& s)
{
    DWORD need = ExpandEnvironmentStringsW(s.c_str(), nullptr, 0);
    if (!need) return s;
    std::wstring out(need, L'\0');
    if (!ExpandEnvironmentStringsW(s.c_str(), out.data(), need)) return s;
    out.resize(wcslen(out.c_str()));
    return out;
}

std::wstring DecodeConfig(const std::vector<char>& bytes)
{
    if (bytes.size() >= 2 && static_cast<BYTE>(bytes[0]) == 0xFF &&
        static_cast<BYTE>(bytes[1]) == 0xFE) {
        return std::wstring(
            reinterpret_cast<const wchar_t*>(bytes.data() + 2),
            (bytes.size() - 2) / 2);
    }
    size_t off = 0;
    if (bytes.size() >= 3 && static_cast<BYTE>(bytes[0]) == 0xEF &&
        static_cast<BYTE>(bytes[1]) == 0xBB && static_cast<BYTE>(bytes[2]) == 0xBF)
        off = 3;
    const char* src = bytes.data() + off;
    int slen = static_cast<int>(bytes.size() - off);
    if (slen <= 0) return L"";
    int need = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, src, slen, nullptr, 0);
    UINT cp = CP_UTF8;
    UINT flags = MB_ERR_INVALID_CHARS;
    if (need <= 0) { cp = CP_ACP; flags = 0; need = MultiByteToWideChar(cp, flags, src, slen, nullptr, 0); }
    if (need <= 0) return L"";
    std::wstring out(need, L'\0');
    MultiByteToWideChar(cp, flags, src, slen, out.data(), need);
    return out;
}

void LoadConfig()
{
    tiles.clear();
    std::vector<char> bytes;
    HANDLE f = CreateFileW(ConfigPath().c_str(), GENERIC_READ, FILE_SHARE_READ,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        LARGE_INTEGER sz{};
        if (GetFileSizeEx(f, &sz) && sz.QuadPart > 0 && sz.QuadPart < (1 << 20)) {
            bytes.resize(static_cast<size_t>(sz.QuadPart));
            DWORD got = 0;
            if (ReadFile(f, bytes.data(), static_cast<DWORD>(bytes.size()), &got, nullptr))
                bytes.resize(got);
            else
                bytes.clear();
        }
        CloseHandle(f);
    }
    std::wstring text = DecodeConfig(bytes);
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t eol = text.find(L'\n', pos);
        std::wstring line = Trim(text.substr(pos,
            eol == std::wstring::npos ? std::wstring::npos : eol - pos));
        pos = eol == std::wstring::npos ? text.size() + 1 : eol + 1;
        if (line.empty() || line[0] == L'#') continue;
        std::vector<std::wstring> parts;
        size_t p0 = 0;
        for (int i = 0; i < 2; ++i) {
            size_t bar = line.find(L'|', p0);
            if (bar == std::wstring::npos) break;
            parts.push_back(line.substr(p0, bar - p0));
            p0 = bar + 1;
        }
        parts.push_back(line.substr(p0));
        if (parts.size() < 2) continue;
        Tile t;
        t.label = Trim(parts[0]);
        t.kind = Lower(Trim(parts[1]));
        std::wstring rest = parts.size() > 2 ? parts[2] : L"";
        // A trailing "| admin" (or | 管理者) segment selects the
        // elevated run mode; the target itself may contain pipes
        // (PowerShell pipelines), so only the last segment is read.
        size_t bar = rest.rfind(L'|');
        if (bar != std::wstring::npos) {
            std::wstring tail = Lower(Trim(rest.substr(bar + 1)));
            if (tail == L"admin" || tail == L"管理者") {
                t.admin = true;
                rest = rest.substr(0, bar);
            }
        }
        t.target = Trim(rest);
        if (t.label.empty() || t.kind.empty()) continue;
        tiles.push_back(t);
    }
}

void EnsureDefaultConfig()
{
    std::wstring path = ConfigPath();
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) return;
    static const wchar_t* kDefault =
        L"# ムギランチャ設定（このファイルは自由に編集できます）\r\n"
        L"# 1行に1タイル: ラベル | 種類 | 内容\r\n"
        L"# 種類: lock=画面ロック / open=アプリ・ファイル・フォルダを開く /\r\n"
        L"#       url=ページを開く / run=PowerShell 7で実行 /\r\n"
        L"#       type=フォーカスのある窓へ文字列を打ち込む / get=HTTP GETだけ送る\r\n"
        L"#       build=このアプリをビルドする\r\n"
        L"# run は末尾に | 管理者 を付けると管理者で実行します。\r\n"
        L"# %USERPROFILE% のような環境変数も使えます。\r\n"
        L"\r\n"
        L"離席画面ロック | lock |\r\n"
        L"ムギWebUI | url | https://mugi.mysacca.ai/\r\n"
        L"Googleカレンダー | url | https://calendar.google.com/\r\n"
        L"Gmail | url | https://mail.google.com/\r\n"
        L"Driveフォルダ | url | https://drive.google.com/drive/u/0/folders/1pd-Soim110_Csp6PHiff5ongt2vdwkPH\r\n"
        L"エクスプローラー | open | %USERPROFILE%\r\n"
        L"gvim | open | C:\\Program Files\\gvim_9.2.0000_x64\\vim\\vim92\\gvim.exe | admin\r\n"
        L"Tera Term | open | C:\\Program Files\\teraterm5\\ttermpro.exe\r\n"
        L"ダウンロード | open | %USERPROFILE%\\Downloads\r\n"
        L"PowerShell | run |\r\n"
        L"管理者PowerShell | run |  | admin\r\n"
        L"ビルド | build |\r\n"
        L"疎通確認GET | get | https://mugi.mysacca.ai/\r\n";
    int need = WideCharToMultiByte(CP_UTF8, 0, kDefault, -1, nullptr, 0, nullptr, nullptr);
    std::vector<char> out;
    out.push_back(static_cast<char>(0xEF));
    out.push_back(static_cast<char>(0xBB));
    out.push_back(static_cast<char>(0xBF));
    if (need > 1) {
        size_t at = out.size();
        out.resize(at + need - 1);
        WideCharToMultiByte(CP_UTF8, 0, kDefault, -1, out.data() + at, need, nullptr, nullptr);
    }
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(f, out.data(), static_cast<DWORD>(out.size()), &written, nullptr);
        CloseHandle(f);
    }
}

// Wa-modern art direction (Mori, 2026-12-17): indigo, enji and gold
// on washi cream, the same world as the WebUI solitaire. Every tile
// icon is an original drawing made here, per tile meaning.
constexpr COLORREF kWashi = RGB(0xF6, 0xF0, 0xDD);
constexpr COLORREF kTileBg = RGB(0x27, 0x39, 0x6B); // indigo ground
constexpr COLORREF kTileBgPressed = RGB(0x1D, 0x2C, 0x52);
constexpr COLORREF kWhite = RGB(0xFF, 0xFF, 0xFF);
constexpr COLORREF kAi = RGB(0x27, 0x39, 0x6B);
constexpr COLORREF kEnji = RGB(0xA2, 0x20, 0x41);
constexpr COLORREF kGold = RGB(0xBF, 0xA1, 0x4F);
constexpr COLORREF kGoldFill = RGB(0xC9, 0xA2, 0x27);
constexpr COLORREF kGoldLight = RGB(0xDC, 0xBC, 0x65);
constexpr COLORREF kGoldDark = RGB(0x8C, 0x74, 0x2A);
constexpr COLORREF kInk = RGB(0x2B, 0x2B, 0x2B);
constexpr COLORREF kTea = RGB(0x8A, 0x5A, 0x2B);
constexpr COLORREF kNone = 0xFFFFFFFF;

void FillRectC(HDC dc, const RECT& r, COLORREF c)
{
    HBRUSH b = CreateSolidBrush(c);
    FillRect(dc, &r, b);
    DeleteObject(b);
}

void Shape(HDC dc, const RECT& r, COLORREF fill, COLORREF line, int lw, bool ellipse, int rad = 0)
{
    HBRUSH b = fill == kNone ? static_cast<HBRUSH>(GetStockObject(NULL_BRUSH))
                             : CreateSolidBrush(fill);
    HPEN p = CreatePen(PS_SOLID, lw, line);
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
    if (ellipse) Ellipse(dc, r.left, r.top, r.right, r.bottom);
    else if (rad > 0) RoundRect(dc, r.left, r.top, r.right, r.bottom, rad, rad);
    else Rectangle(dc, r.left, r.top, r.right, r.bottom);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    if (fill != kNone) DeleteObject(b);
    DeleteObject(p);
}

void LineC(HDC dc, int x1, int y1, int x2, int y2, COLORREF c, int w = 1)
{
    HPEN p = CreatePen(PS_SOLID, w, c);
    HGDIOBJ op = SelectObject(dc, p);
    MoveToEx(dc, x1, y1, nullptr);
    LineTo(dc, x2, y2);
    SelectObject(dc, op);
    DeleteObject(p);
}

void PolyC(HDC dc, const POINT* pts, int n, COLORREF fill, COLORREF line, int lw = 1)
{
    HBRUSH b = fill == kNone ? static_cast<HBRUSH>(GetStockObject(NULL_BRUSH))
                             : CreateSolidBrush(fill);
    HPEN p = CreatePen(PS_SOLID, lw, line);
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
    Polygon(dc, pts, n);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    if (fill != kNone) DeleteObject(b);
    DeleteObject(p);
}

bool Has(const std::wstring& s, const wchar_t* part)
{
    return s.find(part) != std::wstring::npos;
}

// Draws the tile's motif inside a 44x44 box (viewport origin set).
// Mori (2026-12-17): white figures on the indigo ground, with a retro
// air — the lock tile carries an old-fashioned key.
void DrawMotif(HDC dc, const Tile& t)
{
    const COLORREF W = kWhite;
    std::wstring target = Lower(t.target);
    if (t.kind == L"lock") {
        // An old key: round bow, long shaft, two teeth.
        Shape(dc, RECT{5, 13, 21, 29}, kNone, W, 3, true);
        Shape(dc, RECT{11, 19, 15, 23}, kNone, W, 2, true);
        LineC(dc, 20, 21, 39, 21, W, 3);
        LineC(dc, 33, 21, 33, 29, W, 3);
        LineC(dc, 39, 21, 39, 27, W, 3);
    } else if (t.kind == L"build") {
        POINT head[] = {{21, 5}, {39, 5}, {39, 14}, {21, 14}, {14, 9}};
        PolyC(dc, head, 5, W, W);
        LineC(dc, 26, 13, 15, 34, W, 4);
    } else if (t.kind == L"get") {
        // Mori (2026-12-17): the GET tile wears a front-desk call
        // bell: dome, top button, base.
        LineC(dc, 22, 13, 22, 10, W, 2);
        Shape(dc, RECT{19, 5, 25, 11}, W, W, 1, true);
        {
            HPEN p = CreatePen(PS_SOLID, 2, W);
            HGDIOBJ op = SelectObject(dc, p);
            HGDIOBJ ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
            Pie(dc, 9, 13, 35, 29, 35, 21, 9, 21);
            SelectObject(dc, op);
            SelectObject(dc, ob);
            DeleteObject(p);
        }
        Shape(dc, RECT{6, 29, 38, 33}, kNone, W, 2, false, 2);
        LineC(dc, 4, 36, 40, 36, W, 2);
    } else if (t.kind == L"type") {
        Shape(dc, RECT{5, 15, 39, 33}, kNone, W, 2, false, 4);
        for (int row = 0; row < 2; ++row)
            for (int col = 0; col < 4; ++col)
                FillRectC(dc, RECT{9 + col * 6, 19 + row * 5, 13 + col * 6, 22 + row * 5}, W);
        FillRectC(dc, RECT{13, 29, 31, 31}, W);
    } else if (Has(target, L"ttermpro")) {
        // Mori (2026-12-17): the terminal tile wears an old
        // typewriter: paper, platen, sloped body, round keys.
        Shape(dc, RECT{15, 3, 29, 13}, kNone, W, 1, false, 1);
        LineC(dc, 18, 7, 26, 7, W, 1);
        Shape(dc, RECT{4, 12, 9, 18}, kNone, W, 1, true);
        Shape(dc, RECT{35, 12, 40, 18}, kNone, W, 1, true);
        Shape(dc, RECT{8, 12, 36, 17}, kNone, W, 2, false, 3);
        POINT body[] = {{10, 19}, {34, 19}, {37, 33}, {7, 33}};
        PolyC(dc, body, 4, kNone, W, 2);
        for (int row = 0; row < 2; ++row)
            for (int col = 0; col < 3; ++col)
                Shape(dc, RECT{14 + col * 7, 22 + row * 5, 17 + col * 7, 25 + row * 5}, W, W, 1, true);
    } else if (t.kind == L"run") {
        Shape(dc, RECT{5, 10, 39, 35}, kNone, W, 2, false, 4);
        LineC(dc, 5, 16, 39, 16, W, 2);
        HFONT f = CreateFontW(-13, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET,
                              0, 0, 0, 0, L"Consolas");
        HFONT old = static_cast<HFONT>(SelectObject(dc, f));
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, W);
        TextOutW(dc, 10, 20, L">_", 2);
        SelectObject(dc, old);
        DeleteObject(f);
    } else if (t.kind == L"url" && Has(target, L"mysacca")) {
        LineC(dc, 22, 41, 22, 16, W, 2);
        const RECT grains[] = {{13, 8, 22, 17}, {22, 8, 31, 17}, {14, 16, 23, 25},
                               {21, 16, 30, 25}, {15, 24, 24, 32}, {20, 24, 29, 32}};
        for (auto& g : grains) Shape(dc, g, kNone, W, 2, true);
        LineC(dc, 22, 36, 12, 30, W, 2);
        LineC(dc, 22, 38, 32, 31, W, 2);
    } else if (t.kind == L"url" && Has(target, L"calendar.google")) {
        // Mori (2026-12-17): the calendar tile wears a koyomi-cho,
        // an old stab-bound calendar book with a title slip.
        Shape(dc, RECT{13, 5, 33, 39}, kNone, W, 2, false, 2);
        LineC(dc, 18, 5, 18, 39, W, 1);
        const int holes[] = {11, 16, 28, 33};
        for (int hy : holes) Shape(dc, RECT{14, hy - 1, 17, hy + 2}, W, W, 1, true);
        Shape(dc, RECT{21, 8, 28, 25}, kNone, W, 1, false, 1);
        LineC(dc, 24, 11, 24, 18, W, 1);
        LineC(dc, 24, 19, 24, 22, W, 1);
        LineC(dc, 21, 32, 29, 32, W, 1);
    } else if (t.kind == L"url" && Has(target, L"mail.google")) {
        // Mori (2026-12-17): the mail tile wears the postal mark
        // itself, drawn large in white.
        HFONT f = CreateFontW(-36, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
                              0, 0, 0, 0, L"Yu Mincho");
        HFONT old = static_cast<HFONT>(SelectObject(dc, f));
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, W);
        RECT tr{0, 0, 44, 44};
        DrawTextW(dc, L"〒", 1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(dc, old);
        DeleteObject(f);
    } else if (t.kind == L"url" && Has(target, L"drive.google")) {
        POINT outer[] = {{22, 7}, {37, 35}, {7, 35}};
        PolyC(dc, outer, 3, kNone, W, 2);
        POINT inner[] = {{22, 21}, {29, 33}, {15, 33}};
        PolyC(dc, inner, 3, kNone, W, 2);
    } else if (t.kind == L"url") {
        Shape(dc, RECT{5, 5, 39, 39}, kNone, W, 2, true);
        Shape(dc, RECT{15, 5, 29, 39}, kNone, W, 1, true);
        Shape(dc, RECT{5, 14, 39, 30}, kNone, W, 1, true);
        LineC(dc, 5, 22, 39, 22, W, 1);
    } else if (t.kind == L"open" && Has(target, L"gvim")) {
        POINT page[] = {{12, 5}, {27, 5}, {33, 11}, {33, 39}, {12, 39}};
        PolyC(dc, page, 5, kNone, W, 2);
        LineC(dc, 16, 19, 29, 19, W, 1);
        LineC(dc, 16, 24, 29, 24, W, 1);
        LineC(dc, 37, 6, 28, 22, W, 4);
        POINT tip[] = {{28, 22}, {24, 30}, {31, 27}};
        PolyC(dc, tip, 3, W, W);
    } else if (t.kind == L"open") {
        DWORD attrs = GetFileAttributesW(Expand(t.target).c_str());
        bool isDir = attrs != INVALID_FILE_ATTRIBUTES &&
                     (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (isDir && Has(target, L"downloads")) {
            // Mori (2026-12-17): downloads wear a document tray with
            // a downward arrow in the middle.
            Shape(dc, RECT{15, 7, 29, 20}, kNone, W, 1, false, 1);
            LineC(dc, 18, 11, 26, 11, W, 1);
            POINT tray[] = {{6, 20}, {38, 20}, {35, 36}, {9, 36}};
            PolyC(dc, tray, 4, kNone, W, 2);
            LineC(dc, 8, 24, 36, 24, W, 1);
            LineC(dc, 22, 25, 22, 31, W, 3);
            POINT head[] = {{17, 28}, {27, 28}, {22, 34}};
            PolyC(dc, head, 3, W, W);
        } else if (isDir) {
            Shape(dc, RECT{5, 9, 19, 14}, kNone, W, 2, false, 2);
            Shape(dc, RECT{5, 13, 39, 36}, kNone, W, 2, false, 2);
            LineC(dc, 5, 20, 39, 20, W, 2);
        } else {
            POINT page[] = {{12, 5}, {27, 5}, {33, 11}, {33, 39}, {12, 39}};
            PolyC(dc, page, 5, kNone, W, 2);
            LineC(dc, 27, 5, 27, 11, W, 1);
            LineC(dc, 27, 11, 33, 11, W, 1);
            LineC(dc, 16, 19, 29, 19, W, 1);
            LineC(dc, 16, 24, 29, 24, W, 1);
            LineC(dc, 16, 29, 24, 29, W, 1);
        }
    }
    if (t.admin) {
        POINT shield[] = {{35, 29}, {39, 31}, {39, 36}, {35, 40}, {31, 36}, {31, 31}};
        PolyC(dc, shield, 6, kNone, W, 1);
        LineC(dc, 33, 34, 35, 36, W, 1);
        LineC(dc, 35, 36, 37, 32, W, 1);
    }
}

DWORD HttpGet(const std::wstring& url)
{
    DWORD code = 0;
    HINTERNET net = InternetOpenW(L"MugiCursorPetLauncher/1.0",
        INTERNET_OPEN_TYPE_PRECONFIG, nullptr, nullptr, 0);
    if (!net) return 0;
    DWORD timeout = 5000;
    InternetSetOptionW(net, INTERNET_OPTION_CONNECT_TIMEOUT, &timeout, sizeof(timeout));
    InternetSetOptionW(net, INTERNET_OPTION_SEND_TIMEOUT, &timeout, sizeof(timeout));
    InternetSetOptionW(net, INTERNET_OPTION_RECEIVE_TIMEOUT, &timeout, sizeof(timeout));
    HINTERNET file = InternetOpenUrlW(net, url.c_str(), nullptr, 0,
        INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE |
        INTERNET_FLAG_PRAGMA_NOCACHE, 0);
    if (file) {
        DWORD len = sizeof(code), idx = 0;
        if (!HttpQueryInfoW(file, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER,
                            &code, &len, &idx))
            code = 0;
        char buf[2048];
        DWORD read = 0;
        InternetReadFile(file, buf, sizeof(buf), &read); // first chunk is enough
        InternetCloseHandle(file);
    }
    InternetCloseHandle(net);
    return code;
}

void TypeText(const std::wstring& text)
{
    std::vector<INPUT> in;
    for (wchar_t ch : text) {
        INPUT down{};
        down.type = INPUT_KEYBOARD;
        down.ki.wScan = ch;
        down.ki.dwFlags = KEYEVENTF_UNICODE;
        INPUT up = down;
        up.ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
        in.push_back(down);
        in.push_back(up);
    }
    if (!in.empty())
        SendInput(static_cast<UINT>(in.size()), in.data(), sizeof(INPUT));
}

std::wstring ExeDir()
{
    std::wstring path(32768, L'\0');
    DWORD n = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (!n || n >= path.size()) return L"";
    path.resize(n);
    path.resize(path.find_last_of(L'\\') + 1);
    return path;
}

// The build tile: (re)write the helper script next to the exe and run
// it in a console window. It stops the app, rebuilds with the usual
// procedure, reports BUILD SUCCEEDED / BUILD FAILED in the window and
// in build_result.txt, and starts the app again.
void RunBuild()
{
    std::wstring dir = ExeDir();
    if (dir.empty()) return;
    std::wstring root = dir + L"..\\..\\";
    std::string bat =
        "@echo off\r\n"
        "title Mugi Build\r\n"
        "echo ======================================\r\n"
        "echo  Building the Mugi app...\r\n"
        "echo ======================================\r\n"
        "taskkill /IM mugi.exe /F\r\n"
        "timeout /t 1 /nobreak >nul\r\n"
        "call \"C:\\Program Files\\Microsoft Visual Studio\\18\\Community\\VC\\Auxiliary\\Build\\vcvars64.bat\"\r\n"
        "cd /d \"" + std::string(root.begin(), root.end()) + "\"\r\n"
        "\"C:\\Program Files\\Microsoft Visual Studio\\18\\Community\\MSBuild\\Current\\Bin\\MSBuild.exe\" mugi.sln -p:Configuration=Release -p:Platform=x64 -v:minimal > \"" + std::string(dir.begin(), dir.end()) + "build_tile_log.txt\" 2>&1\r\n"
        "if %ERRORLEVEL%==0 (echo BUILD SUCCEEDED & echo success> \"" + std::string(dir.begin(), dir.end()) + "build_result.txt\") else (echo BUILD FAILED - see build_tile_log.txt & echo fail> \"" + std::string(dir.begin(), dir.end()) + "build_result.txt\")\r\n"
        "start \"\" \"" + std::string(dir.begin(), dir.end()) + "mugi.exe\"\r\n"
        "echo Press any key to close this window.\r\n"
        "pause >nul\r\n";
    std::wstring batPath = dir + L"build_mugi.bat";
    HANDLE f = CreateFileW(batPath.c_str(), GENERIC_WRITE, 0, nullptr,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(f, bat.data(), static_cast<DWORD>(bat.size()), &written, nullptr);
        CloseHandle(f);
    }
    ShellExecuteW(nullptr, L"open", batPath.c_str(), nullptr, dir.c_str(), SW_SHOWNORMAL);
}

void Execute(const Tile& t)
{
    if (t.kind == L"lock") {
        ShowWindow(panel, SW_HIDE);
        LockWorkStation();
        return;
    }
    if (t.kind == L"get") {
        // The panel stays open so the small result line can be read.
        SetWindowTextW(status, (L"GET送信中… " + t.target).c_str());
        std::wstring url = Expand(t.target);
        HWND p = panel;
        std::thread([url, p]() {
            DWORD code = HttpGet(url);
            if (IsWindow(p)) PostMessageW(p, kGetResult, static_cast<WPARAM>(code), 0);
        }).detach();
        return;
    }
    ShowWindow(panel, SW_HIDE);
    std::wstring target = Expand(t.target);
    if (t.kind == L"build") {
        RunBuild();
    } else if (t.kind == L"open" || t.kind == L"url") {
        ShellExecuteW(nullptr, t.admin ? L"runas" : L"open", target.c_str(),
                      nullptr, nullptr, SW_SHOWNORMAL);
    } else if (t.kind == L"run") {
        // Command tiles run in PowerShell 7 (pwsh). The tile setting
        // chooses a normal or an elevated (administrator) shell.
        std::wstring params = L"-NoProfile -NoExit";
        if (!target.empty()) params += L" -Command " + target;
        if (t.admin) {
            ShellExecuteW(nullptr, L"runas", L"pwsh.exe", params.c_str(),
                          nullptr, SW_SHOWNORMAL);
        } else {
            std::wstring cmdline = L"pwsh.exe " + params;
            std::vector<wchar_t> buf(cmdline.begin(), cmdline.end());
            buf.push_back(L'\0');
            STARTUPINFOW si{};
            si.cb = sizeof(si);
            PROCESS_INFORMATION pi{};
            if (CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE,
                               CREATE_NEW_CONSOLE, nullptr, nullptr, &si, &pi)) {
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
            } else {
                ShellExecuteW(nullptr, L"open", L"pwsh.exe", params.c_str(),
                              nullptr, SW_SHOWNORMAL);
            }
        }
    } else if (t.kind == L"type") {
        HWND dest = returnFocus;
        std::wstring text = t.target;
        std::thread([dest, text]() {
            if (dest && IsWindow(dest)) SetForegroundWindow(dest);
            Sleep(180);
            TypeText(text);
        }).detach();
    }
}

// The pet's current kind, shown small in the auxiliary strip. The
// selection id is read from the registry the pet maintains.
std::wstring ReadKindText()
{
    wchar_t id[64]{};
    DWORD bytes = sizeof(id);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Mugi", L"CursorPetSelection",
                     RRF_RT_REG_SZ, nullptr, id, &bytes) != ERROR_SUCCESS)
        return L"ぜんぶ";
    static const struct { const wchar_t* sel; const wchar_t* name; } table[] = {
        {L"random", L"ぜんぶ"},
        {L"cat:random", L"ねこさん（ランダム）"},
        {L"dog:random", L"ワンちゃん（ランダム）"},
        {L"bird:random", L"とりさん（ランダム）"},
        {L"cat:mike", L"三毛猫"}, {L"cat:chatora", L"茶トラ"},
        {L"cat:shiro", L"白猫"}, {L"cat:kuro", L"黒猫"},
        {L"cat:sabatora", L"サバトラ"}, {L"cat:hachiware", L"ハチワレ"},
        {L"cat:sabi", L"サビ"}, {L"cat:gray", L"グレー単色"},
        {L"dog:shiba", L"柴（茶）"}, {L"dog:shiro", L"白"}, {L"dog:kuro", L"黒"},
        {L"bird:sekisei", L"セキセイインコ"}, {L"bird:okame", L"オカメインコ"},
        {L"bird:kawasemi", L"カワセミ"}, {L"bird:ruribitaki", L"ルリビタキ"},
        {L"bird:ooruri", L"オオルリ"}, {L"bird:kibitaki", L"キビタキ"},
        {L"bird:benimashiko", L"ベニマシコ"},
    };
    for (auto& e : table)
        if (!wcscmp(id, e.sel)) return e.name;
    return id;
}

void RefreshKindLabel()
{
    if (kindLabel)
        SetWindowTextW(kindLabel, (L"ペット: " + ReadKindText()).c_str());
}

void Rebuild()
{
    for (HWND b : buttons) DestroyWindow(b);
    buttons.clear();
    int total = static_cast<int>(tiles.size()) + 1; // + the close tile
    int rows = (total + kCols - 1) / kCols;
    if (rows < 1) rows = 1;
    for (int i = 0; i < total; ++i) {
        bool isClose = i == static_cast<int>(tiles.size());
        const wchar_t* label = isClose ? L"閉じる" : tiles[i].label.c_str();
        int col = i % kCols, row = i / kCols;
        HWND b = CreateWindowExW(0, L"BUTTON", label,
            WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            kMargin + col * (kTileW + kGap), kMargin + row * (kTileH + kGap),
            kTileW, kTileH, panel,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(kFirstTile + i)),
            inst, nullptr);
        if (b) buttons.push_back(b);
    }
    int cw = kMargin * 2 + kCols * kTileW + (kCols - 1) * kGap;
    int tilesBottom = kMargin + rows * kTileH + (rows - 1) * kGap;
    int ch = tilesBottom + 8 + kStatusH + 8 + kStripH + kMargin;
    RECT rc{0, 0, cw, ch};
    AdjustWindowRectEx(&rc, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, FALSE, WS_EX_TOOLWINDOW);
    SetWindowPos(panel, nullptr, 0, 0, rc.right - rc.left, rc.bottom - rc.top,
                 SWP_NOMOVE | SWP_NOZORDER);
    SetWindowPos(status, nullptr, kMargin, tilesBottom + 8,
                 cw - kMargin * 2, kStatusH, SWP_NOZORDER);
    // Auxiliary strip: the pet's own settings stay small, in the
    // corner; the tiles above are the panel's main act (Mori,
    // 2026-12-17).
    int stripY = tilesBottom + 8 + kStatusH + 8;
    SetWindowPos(kindLabel, nullptr, kMargin, stripY + 3, 150, 20, SWP_NOZORDER);
    SetWindowPos(petBtn, nullptr, cw - kMargin - 170, stripY, 170, kStripH,
                 SWP_NOZORDER);
    RefreshKindLabel();
    SetWindowTextW(status, tiles.empty()
        ? L"launcher.txt にタイルがありません"
        : L"タイルを押すと実行します");
}

void DrawTile(DRAWITEMSTRUCT* dis)
{
    int idx = static_cast<int>(dis->CtlID) - kFirstTile;
    bool isClose = idx == static_cast<int>(tiles.size());
    if (idx < 0 || idx > static_cast<int>(tiles.size())) return;
    HDC dc = dis->hDC;
    RECT rc = dis->rcItem;
    bool pressed = (dis->itemState & ODS_SELECTED) != 0;
    FillRect(dc, &rc, pressed ? tileBrushPressed : tileBrush);
    FrameRect(dc, &rc, goldBrush);
    RECT inner = rc;
    InflateRect(&inner, -3, -3);
    HPEN p = CreatePen(PS_SOLID, 1, kGold);
    HGDIOBJ op = SelectObject(dc, p);
    HGDIOBJ ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
    Rectangle(dc, inner.left, inner.top, inner.right, inner.bottom);
    SelectObject(dc, op);
    SelectObject(dc, ob);
    DeleteObject(p);
    int cx = (rc.left + rc.right) / 2;
    POINT oldOrg{};
    SetViewportOrgEx(dc, cx - 22, rc.top + 7 + (pressed ? 1 : 0), &oldOrg);
    if (isClose) {
        LineC(dc, 13, 13, 31, 31, kWhite, 3);
        LineC(dc, 31, 13, 13, 31, kWhite, 3);
    } else {
        DrawMotif(dc, tiles[idx]);
    }
    SetViewportOrgEx(dc, oldOrg.x, oldOrg.y, nullptr);
    const wchar_t* label = isClose ? L"閉じる" : tiles[idx].label.c_str();
    HFONT old = static_cast<HFONT>(SelectObject(dc, labelFont));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, kWashi);
    RECT lr{rc.left + 2, rc.bottom - 22, rc.right - 2, rc.bottom - 3};
    DrawTextW(dc, label, -1, &lr, DT_CENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    SelectObject(dc, old);
    if (dis->itemState & ODS_FOCUS) {
        RECT fr = rc;
        InflateRect(&fr, -5, -5);
        DrawFocusRect(dc, &fr);
    }
}

void DrawStripButton(DRAWITEMSTRUCT* dis)
{
    HDC dc = dis->hDC;
    RECT rc = dis->rcItem;
    bool pressed = (dis->itemState & ODS_SELECTED) != 0;
    FillRect(dc, &rc, tileBrush ? tileBrush : aiBrush);
    FrameRect(dc, &rc, goldBrush);
    wchar_t text[64]{};
    GetWindowTextW(dis->hwndItem, text, ARRAYSIZE(text));
    HFONT old = static_cast<HFONT>(SelectObject(dc, labelFont));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, kWashi);
    DrawTextW(dc, text, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dc, old);
}

LRESULT CALLBACK PanelProc(HWND h, UINT msg, WPARAM w, LPARAM l)
{
    switch (msg) {
    case WM_COMMAND: {
        int id = LOWORD(w);
        if (id == kFirstTile + static_cast<int>(tiles.size())) {
            ShowWindow(panel, SW_HIDE); // the close tile just closes
            return 0;
        }
        if (id == kPetMenu) {
            HMENU menu = CreatePopupMenu();
            if (menu) {
                pet::AppendItems(menu);
                RECT br{};
                GetWindowRect(petBtn, &br);
                int choice = TrackPopupMenu(menu,
                    TPM_RETURNCMD | TPM_RIGHTBUTTON, br.left, br.bottom, 0,
                    panel, nullptr);
                DestroyMenu(menu);
                PostMessageW(panel, WM_NULL, 0, 0);
                if (choice) pet::HandleCommand(choice);
                RefreshKindLabel();
            }
            return 0;
        }
        if (id >= kFirstTile && id < kFirstTile + static_cast<int>(tiles.size())) {
            Execute(tiles[id - kFirstTile]);
            return 0;
        }
        break;
    }
    case WM_DRAWITEM: {
        auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(l);
        if (dis && dis->CtlType == ODT_BUTTON) {
            if (static_cast<int>(dis->CtlID) == kPetMenu) DrawStripButton(dis);
            else DrawTile(dis);
            return TRUE;
        }
        break;
    }
    case WM_CTLCOLORSTATIC:
        SetTextColor(reinterpret_cast<HDC>(w), kInk);
        SetBkColor(reinterpret_cast<HDC>(w), kWashi);
        return reinterpret_cast<LRESULT>(bgBrush);
    case kGetResult: {
        DWORD code = static_cast<DWORD>(w);
        std::wstring text;
        if (code == 0) text = L"GET失敗（接続できませんでした）";
        else if (code >= 200 && code < 400)
            text = L"GET成功（HTTP " + std::to_wstring(code) + L"）";
        else
            text = L"GET失敗（HTTP " + std::to_wstring(code) + L"）";
        SetWindowTextW(status, text.c_str());
        return 0;
    }
    case WM_CLOSE:
        ShowWindow(h, SW_HIDE);
        return 0;
    }
    return DefWindowProcW(h, msg, w, l);
}

std::wstring ExePath()
{
    std::wstring path(32768, L'\0');
    DWORD n = GetModuleFileNameW(nullptr, path.data(),
                                 static_cast<DWORD>(path.size()));
    if (!n || n >= path.size()) return L"mugi.exe";
    path.resize(n);
    return path;
}

// Renders one tile icon (indigo ground, gold frame, white motif —
// the panel's own art) as a multi-size .ico file.
bool RenderTileIcon(const Tile& t, const std::wstring& path)
{
    const int sizes[] = {48, 32, 24, 16};
    struct Image { int size; std::vector<BYTE> bytes; };
    std::vector<Image> images;
    for (int s : sizes) {
        HDC screen = GetDC(nullptr);
        if (!screen) return false;
        HDC dc = CreateCompatibleDC(screen);
        HBITMAP bmp = CreateCompatibleBitmap(screen, s, s);
        ReleaseDC(nullptr, screen);
        if (!dc || !bmp) {
            if (bmp) DeleteObject(bmp);
            if (dc) DeleteDC(dc);
            return false;
        }
        HGDIOBJ oldBmp = SelectObject(dc, bmp);
        SetMapMode(dc, MM_ANISOTROPIC);
        SetWindowExtEx(dc, 48, 48, nullptr);
        SetViewportExtEx(dc, s, s, nullptr);
        RECT full{0, 0, 48, 48};
        FillRect(dc, &full, tileBrush);
        FrameRect(dc, &full, goldBrush);
        HPEN pen = CreatePen(PS_SOLID, 1, kGold);
        HGDIOBJ oldPen = SelectObject(dc, pen);
        HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
        Rectangle(dc, 3, 3, 45, 45);
        SelectObject(dc, oldPen);
        SelectObject(dc, oldBrush);
        DeleteObject(pen);
        SetWindowOrgEx(dc, -2, -2, nullptr);
        DrawMotif(dc, t);
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = s;
        bmi.bmiHeader.biHeight = s;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        std::vector<BYTE> bits(static_cast<size_t>(s) * s * 4);
        GetDIBits(dc, bmp, 0, s, bits.data(), &bmi, DIB_RGB_COLORS);
        SelectObject(dc, oldBmp);
        DeleteObject(bmp);
        DeleteDC(dc);
        for (size_t i = 3; i < bits.size(); i += 4) bits[i] = 0xFF;
        Image img;
        img.size = s;
        BITMAPINFOHEADER head{};
        head.biSize = sizeof(head);
        head.biWidth = s;
        head.biHeight = s * 2;
        head.biPlanes = 1;
        head.biBitCount = 32;
        head.biCompression = BI_RGB;
        head.biSizeImage = static_cast<DWORD>(bits.size());
        const BYTE* hp = reinterpret_cast<const BYTE*>(&head);
        img.bytes.assign(hp, hp + sizeof(head));
        img.bytes.insert(img.bytes.end(), bits.begin(), bits.end());
        const size_t maskRow = ((static_cast<size_t>(s) + 31) / 32) * 4;
        img.bytes.insert(img.bytes.end(), maskRow * s, 0);
        images.push_back(std::move(img));
    }
    std::vector<BYTE> file;
    auto put16 = [&file](WORD v) {
        file.push_back(static_cast<BYTE>(v & 0xFF));
        file.push_back(static_cast<BYTE>((v >> 8) & 0xFF));
    };
    auto put32 = [&file](DWORD v) {
        for (int i = 0; i < 4; ++i)
            file.push_back(static_cast<BYTE>((v >> (8 * i)) & 0xFF));
    };
    put16(0);
    put16(1);
    put16(static_cast<WORD>(images.size()));
    DWORD offset = 6 + 16 * static_cast<DWORD>(images.size());
    for (const Image& img : images) {
        file.push_back(static_cast<BYTE>(img.size));
        file.push_back(static_cast<BYTE>(img.size));
        file.push_back(0);
        file.push_back(0);
        put16(1);
        put16(32);
        put32(static_cast<DWORD>(img.bytes.size()));
        put32(offset);
        offset += static_cast<DWORD>(img.bytes.size());
    }
    for (const Image& img : images)
        file.insert(file.end(), img.bytes.begin(), img.bytes.end());
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool ok = WriteFile(f, file.data(),
        static_cast<DWORD>(file.size()), &written, nullptr) &&
        written == file.size();
    CloseHandle(f);
    return ok;
}

void WriteRegSz(HKEY key, const wchar_t* name, const std::wstring& value)
{
    RegSetValueExW(key, name, 0, REG_SZ,
                   reinterpret_cast<const BYTE*>(value.c_str()),
                   static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
}

// Desktop background context menu (Mori, 2026-12-17): the same
// tiles, under a "ムギランチャ" cascading entry in the desktop's
// right-click menu. Each item runs "mugi.exe --tile <label>".
// Refreshed on every startup so launcher.txt edits carry over.
// On Windows 11 this appears under "その他のオプションを表示".
void RegisterMenuAt(const std::wstring& rootPath,
                    const std::wstring& parentIcon,
                    const std::vector<std::wstring>& icons);

void RegisterDesktopMenu()
{
    LoadConfig();
    const std::wstring dir = ExeDir() + L"menu-icons";
    CreateDirectoryW(dir.c_str(), nullptr);
    Tile parentTile;
    parentTile.label = L"ムギランチャ";
    parentTile.kind = L"url";
    parentTile.target = L"https://mugi.mysacca.ai/";
    const std::wstring parentIcon = dir + L"\\launcher.ico";
    RenderTileIcon(parentTile, parentIcon);
    std::vector<std::wstring> icons;
    for (size_t i = 0; i < tiles.size(); ++i) {
        wchar_t name[32]{};
        swprintf_s(name, L"\\tile-%02zu.ico", i);
        icons.push_back(dir + name);
        RenderTileIcon(tiles[i], icons.back());
    }
    RegisterMenuAt(
        L"Software\\Classes\\DesktopBackground\\Shell\\MugiLauncher",
        parentIcon, icons);
    RegisterMenuAt(
        L"Software\\Classes\\Directory\\Background\\shell\\MugiLauncher",
        parentIcon, icons);
}

void RegisterMenuAt(const std::wstring& rootPath,
                    const std::wstring& parentIcon,
                    const std::vector<std::wstring>& icons)
{
    RegDeleteTreeW(HKEY_CURRENT_USER, (rootPath + L"\\shell").c_str());
    HKEY root = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, rootPath.c_str(), 0, nullptr, 0,
                        KEY_WRITE, nullptr, &root, nullptr) != ERROR_SUCCESS)
        return;
    WriteRegSz(root, nullptr, L"ムギランチャ");
    WriteRegSz(root, L"MUIVerb", L"ムギランチャ");
    WriteRegSz(root, L"SubCommands", L"");
    WriteRegSz(root, L"Icon", parentIcon);
    RegCloseKey(root);
    const std::wstring exe = ExePath();
    for (size_t i = 0; i < tiles.size(); ++i) {
        wchar_t sub[32]{};
        swprintf_s(sub, L"tile%02zu", i);
        HKEY item = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER,
                (rootPath + L"\\shell\\" + sub).c_str(), 0, nullptr, 0,
                KEY_WRITE, nullptr, &item, nullptr) != ERROR_SUCCESS)
            continue;
        WriteRegSz(item, nullptr, tiles[i].label);
        WriteRegSz(item, L"MUIVerb", tiles[i].label);
        WriteRegSz(item, L"Icon", icons[i]);
        HKEY cmd = nullptr;
        if (RegCreateKeyExW(item, L"command", 0, nullptr, 0, KEY_WRITE,
                            nullptr, &cmd, nullptr) == ERROR_SUCCESS) {
            WriteRegSz(cmd, nullptr,
                L"\"" + exe + L"\" --tile \"" + tiles[i].label + L"\"");
            RegCloseKey(cmd);
        }
        RegCloseKey(item);
    }
}

// Executes one tile without the panel ("mugi.exe --tile <label>",
// used by the desktop context menu). Same actions as Execute();
// the panel-only feedback (status line, remembered focus window)
// has no counterpart in this short-lived process.
void RunTileStandalone(const Tile& t)
{
    if (t.kind == L"lock") {
        LockWorkStation();
        return;
    }
    if (t.kind == L"get") {
        HttpGet(Expand(t.target));
        return;
    }
    std::wstring target = Expand(t.target);
    if (t.kind == L"build") {
        RunBuild();
        return;
    }
    if (t.kind == L"open" || t.kind == L"url") {
        ShellExecuteW(nullptr, t.admin ? L"runas" : L"open",
                      target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    if (t.kind == L"run") {
        std::wstring params = L"-NoProfile -NoExit";
        if (!target.empty()) params += L" -Command " + target;
        if (t.admin) {
            ShellExecuteW(nullptr, L"runas", L"pwsh.exe", params.c_str(),
                          nullptr, SW_SHOWNORMAL);
        } else {
            std::wstring cmdline = L"pwsh.exe " + params;
            std::vector<wchar_t> buf(cmdline.begin(), cmdline.end());
            buf.push_back(L'\0');
            STARTUPINFOW si{};
            si.cb = sizeof(si);
            PROCESS_INFORMATION pi{};
            if (CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE,
                               CREATE_NEW_CONSOLE, nullptr, nullptr, &si, &pi)) {
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
            } else {
                ShellExecuteW(nullptr, L"open", L"pwsh.exe", params.c_str(),
                              nullptr, SW_SHOWNORMAL);
            }
        }
        return;
    }
    if (t.kind == L"type") {
        HWND dest = GetForegroundWindow();
        if (dest) SetForegroundWindow(dest);
        Sleep(180);
        TypeText(t.target);
        return;
    }
}

} // namespace

bool ExecuteStandalone(const std::wstring& label)
{
    EnsureDefaultConfig();
    LoadConfig();
    for (const Tile& t : tiles)
        if (t.label == label) {
            RunTileStandalone(t);
            return true;
        }
    return false;
}

void Initialize(HINSTANCE instance)
{
    inst = instance;
    labelFont = CreateFontW(-12, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
                            0, 0, 0, 0, L"Yu Mincho");
    bgBrush = CreateSolidBrush(kWashi);
    tileBrush = CreateSolidBrush(kTileBg);
    tileBrushPressed = CreateSolidBrush(kTileBgPressed);
    goldBrush = CreateSolidBrush(kGold);
    aiBrush = CreateSolidBrush(kAi);
    EnsureDefaultConfig();
    WNDCLASSW wc{};
    wc.hInstance = instance;
    wc.lpfnWndProc = PanelProc;
    wc.lpszClassName = kClass;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = bgBrush;
    if (!RegisterClassW(&wc)) return;
    panel = CreateWindowExW(WS_EX_TOOLWINDOW, kClass, kTitle,
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        CW_USEDEFAULT, CW_USEDEFAULT, 540, 300, nullptr, nullptr, instance, nullptr);
    if (!panel) return;
    status = CreateWindowExW(0, L"STATIC", L"",
        WS_CHILD | WS_VISIBLE | SS_LEFT,
        kMargin, 260, 480, kStatusH, panel, nullptr, instance, nullptr);
    if (status)
        SendMessageW(status, WM_SETFONT,
                     reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    kindLabel = CreateWindowExW(0, L"STATIC", L"",
        WS_CHILD | WS_VISIBLE | SS_LEFT,
        kMargin, 268, 250, 20, panel, nullptr, instance, nullptr);
    petBtn = CreateWindowExW(0, L"BUTTON", L"種類・描き方など",
        WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        330, 264, 170, kStripH, panel,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kPetMenu)), instance, nullptr);
    if (kindLabel)
        SendMessageW(kindLabel, WM_SETFONT,
                     reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    if (petBtn)
        SendMessageW(petBtn, WM_SETFONT,
                     reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    RegisterDesktopMenu();
}

void Shutdown()
{
    if (labelFont) { DeleteObject(labelFont); labelFont = nullptr; }
    if (bgBrush) { DeleteObject(bgBrush); bgBrush = nullptr; }
    if (tileBrush) { DeleteObject(tileBrush); tileBrush = nullptr; }
    if (tileBrushPressed) { DeleteObject(tileBrushPressed); tileBrushPressed = nullptr; }
    if (goldBrush) { DeleteObject(goldBrush); goldBrush = nullptr; }
    if (aiBrush) { DeleteObject(aiBrush); aiBrush = nullptr; }
    if (panel) { DestroyWindow(panel); panel = nullptr; }
    UnregisterClassW(kClass, inst);
}

void ShowPanel(const POINT* at)
{
    // Remember who had focus, for the "type" tiles. Windows of this app
    // itself do not count; focus then falls back naturally on hide.
    returnFocus = GetForegroundWindow();
    if (returnFocus) {
        wchar_t cls[128]{};
        GetClassNameW(returnFocus, cls, ARRAYSIZE(cls));
        if (wcsncmp(cls, L"Mugi.", 5) == 0) returnFocus = nullptr;
    }
    LoadConfig();
    Rebuild();
    POINT cur{};
    GetCursorPos(&cur);
    MONITORINFO mi{sizeof(mi)};
    RECT wr{};
    GetWindowRect(panel, &wr);
    int w = wr.right - wr.left, h = wr.bottom - wr.top;
    if (GetMonitorInfoW(MonitorFromPoint(at ? *at : cur,
                        MONITOR_DEFAULTTONEAREST), &mi)) {
        int x, y;
        if (at) {
            // Open right where the pet was right-clicked.
            x = at->x + 8;
            y = at->y + 8;
            if (x + w > mi.rcWork.right) x = mi.rcWork.right - w;
            if (y + h > mi.rcWork.bottom) y = mi.rcWork.bottom - h;
            if (x < mi.rcWork.left) x = mi.rcWork.left;
            if (y < mi.rcWork.top) y = mi.rcWork.top;
        } else {
            x = mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - w) / 2;
            y = mi.rcWork.top + (mi.rcWork.bottom - mi.rcWork.top - h) / 2;
        }
        SetWindowPos(panel, HWND_TOP, x, y, 0, 0, SWP_NOSIZE);
    }
    ShowWindow(panel, SW_SHOW);
    SetForegroundWindow(panel);
}

void Toggle()
{
    if (!panel) return;
    if (IsWindowVisible(panel)) {
        ShowWindow(panel, SW_HIDE);
        return;
    }
    ShowPanel(nullptr);
}

void ToggleAt(POINT pt)
{
    if (!panel) return;
    if (IsWindowVisible(panel)) {
        ShowWindow(panel, SW_HIDE);
        return;
    }
    ShowPanel(&pt);
}
} // namespace launcher
