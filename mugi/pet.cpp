#define NOMINMAX
#include "pet.h"
#include "cursor.h"
#include "launcher.h"
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>
#include <cwchar>
#include <bcrypt.h>
#include <wininet.h>
#include <atomic>
#include <chrono>
#include <thread>
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "wininet.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "ole32.lib")

namespace pet {
namespace {
constexpr DWORD BORED_AFTER_MS = 30000;
constexpr DWORD SLEEP_AFTER_MS = 60000;
constexpr UINT PERIOD = 40, FRAME = 180;
constexpr double SPEED = 87.0; // pixels/sec: one third of the previous build (Mori, 2026-12-17)
constexpr int N = 84, FOOT = 76, BELOW = 16;
constexpr wchar_t KEY[] = L"Software\\Mugi";
constexpr wchar_t CLASS_NAME[] = L"Mugi.CursorPet.00E0DC30";
constexpr int TOGGLE = 4000, FIRST = 4001;
struct Variant { const wchar_t *sel, *name, *dir, *cursor; bool bakedZzz; };
constexpr Variant variants[] = {
    {L"random", L"ぜんぶ", nullptr, nullptr, false},
    {L"cat:mike", L"三毛猫", L"sprites\\mike", L"cat_teaser.cur", false},
    {L"cat:chatora", L"茶トラ", L"sprites\\chatora", L"cat_teaser.cur", false},
    {L"cat:shiro", L"白猫", L"sprites\\shiro", L"cat_teaser.cur", false},
    {L"cat:kuro", L"黒猫", L"sprites\\kuro", L"cat_teaser.cur", false},
    {L"cat:sabatora", L"サバトラ", L"sprites\\sabatora", L"cat_teaser.cur", false},
    {L"cat:hachiware", L"ハチワレ", L"sprites\\hachiware", L"cat_teaser.cur", false},
    {L"cat:sabi", L"サビ", L"sprites\\sabi", L"cat_teaser.cur", false},
    {L"cat:gray", L"グレー単色", L"sprites\\gray", L"cat_teaser.cur", false},
    {L"dog:shiba", L"柴（茶）", L"sprites\\dog\\shiba", L"bone.cur", true},
    {L"dog:shiro", L"白", L"sprites\\dog\\shiro", L"bone.cur", true},
    {L"dog:kuro", L"黒", L"sprites\\dog\\kuro", L"bone.cur", true},
    {L"bird:sekisei", L"セキセイインコ", L"sprites\\bird\\sekisei", L"butterfly.cur", false},
    {L"bird:okame", L"オカメインコ", L"sprites\\bird\\okame", L"butterfly.cur", false},
    {L"bird:kawasemi", L"カワセミ", L"sprites\\bird\\kawasemi", L"butterfly.cur", false},
    {L"bird:ruribitaki", L"ルリビタキ", L"sprites\\bird\\ruribitaki", L"butterfly.cur", false},
    {L"bird:ooruri", L"オオルリ", L"sprites\\bird\\ooruri", L"butterfly.cur", false},
    {L"bird:kibitaki", L"キビタキ", L"sprites\\bird\\kibitaki", L"butterfly.cur", false},
    {L"bird:benimashiko", L"ベニマシコ", L"sprites\\bird\\benimashiko", L"butterfly.cur", false}
};
constexpr int COUNT = _countof(variants);
// Selection codes past the variant table: one random draw per category.
// The matching menu commands are FIRST + code, like the variants.
constexpr int SEL_CAT_RANDOM = COUNT, SEL_DOG_RANDOM = COUNT + 1,
              SEL_BIRD_RANDOM = COUNT + 2;
constexpr int MODE_FIRST = FIRST + COUNT + 3; // +0: normal art, +1: pixel art
constexpr UINT kWheelMsg = WM_APP + 8; // posted by the mouse hook below
constexpr UINT kLetterMsg = WM_APP + 11; // posted by the notice poll thread
constexpr wchar_t LETTER_CLASS[] = L"Mugi.PetLetter.00E0DC30";
constexpr int LETTER_CLOSE = 1;
constexpr int FIRST_CAT = 1, LAST_CAT = 8, FIRST_DOG = 9, LAST_DOG = 11;
constexpr int FIRST_BIRD = 12, LAST_BIRD = 18;
enum Pose { Sit, Walk1, Walk2, Bored, SleepPose, Blink, Total };
constexpr const wchar_t* files[Total] = {
    L"sit.png", L"walk1.png", L"walk2.png", L"bored.png", L"sleep.png",
    L"blink.png"
};
using Microsoft::WRL::ComPtr;
using Pixels = std::vector<DWORD>;
HWND hwnd;
HDC dc;
HBITMAP bitmap;
HGDIOBJ previous;
void* bits;
Pixels images;
bool enabled = true, left, positioned;
int selection, draw, drawCat, drawDog, drawBird, loaded, loadedMode = -1, mode,
    lastPose = -1, lastPhase;
int lastBreathQ = 1024, breathQ = 1024; // vertical breathing scale, x1024 fixed point
int lastSwayQ = 0, swayQ = 0;   // horizontal shear at the sprite top, px x256
int lastHeadQ = 0, headQ = 0;   // extra vertical shift of the head area, px x256
int lastWalkSinQ = 0, walkSinQ = 0; // sin(walkPhase) x256: leg scissor + body roll
double walkPhase;               // advances with the distance actually travelled
bool loadedBird;
ULONGLONG nextBlink;
bool doubleBlink;               // a quick second blink follows the current one
// Geometry of the loaded artwork, measured at load time. The walk split is
// the gap between the feet of the walk pose; the legs below the hip line
// are sheared in opposite directions around it to fake a stride.
int spriteTop, spriteBottom = N - 1, walkHip = -1, walkSplit = -1;
double spriteCx = (N - 1) / 2.0;
Pixels stage;                   // staging buffer for the animated transforms
// Click-to-flee: 0 = normal follow, 1 = running for the nearest edge,
// 2 = away (hidden, returns after 15 s).
int fleeState;
double fleeTx, fleeTy;
ULONGLONG awayStart;
int wheelAcc; // accumulated mouse-wheel delta, in WHEEL_DELTA units
HHOOK mouseHook; // low-level mouse hook: the wheel goes where the pointer is

// Notice letters (Mori, 2026-12-17): while an unread notice exists,
// the pet holds an envelope in its mouth; a click then opens the
// message instead of fleeing. Notices are polled from
// pet-notices.php on the Mugi server (posting is CLI-only there).
struct Notice {
    long long id = 0;
    std::wstring title, body;
};
bool letterPending;
long long letterId;
std::wstring letterTitle, letterBody;
int letterQ = -1, lastLetterQ = -1; // envelope bob step, for Render's skip test
HWND letterWnd;
HINSTANCE petInstance;
std::atomic<bool> letterStop{false};
std::thread letterThread;
void DrawLetter(DWORD* dst, int step); // defined with the letter helpers below

int Resolve(int choice)
{
    switch (choice) {
    case 0: return draw;
    case SEL_CAT_RANDOM: return drawCat;
    case SEL_DOG_RANDOM: return drawDog;
    case SEL_BIRD_RANDOM: return drawBird;
    default: return choice;
    }
}

const wchar_t* SelectionId(int choice)
{
    switch (choice) {
    case SEL_CAT_RANDOM: return L"cat:random";
    case SEL_DOG_RANDOM: return L"dog:random";
    case SEL_BIRD_RANDOM: return L"bird:random";
    default: return variants[choice].sel;
    }
}
// Re-rolled every time a random entry is picked (in Initialize the same
// ranges are rolled once for the first display). The currently shown
// variant is avoided so a pick always visibly switches the pet.
int RerollRange(int lo, int hi, ULONG seed, int avoid)
{
    int span = hi - lo + 1;
    int v = lo + static_cast<int>(seed % static_cast<ULONG>(span));
    if (v == avoid && span > 1) v = lo + (v - lo + 1) % span;
    return v;
}

void RerollDraws(int choice)
{
    ULONG seeds[4] = {};
    BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(seeds), sizeof(seeds),
                    BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (choice == 0)
        draw = RerollRange(1, COUNT - 1, seeds[0], loaded);
    else if (choice == SEL_CAT_RANDOM)
        drawCat = RerollRange(FIRST_CAT, LAST_CAT, seeds[1], loaded);
    else if (choice == SEL_DOG_RANDOM)
        drawDog = RerollRange(FIRST_DOG, LAST_DOG, seeds[2], loaded);
    else if (choice == SEL_BIRD_RANDOM)
        drawBird = RerollRange(FIRST_BIRD, LAST_BIRD, seeds[3], loaded);
}

// Walk-cycle pacing: one full leg cycle per kStridePx of travel, with the
// phase rate capped so a fleeing pet's legs do not spin (~6 cycles/s max).
const double kStridePx = 200.0;
const double kMaxPhaseRate = 37.0;

bool lastLeft;
POINT lastPos;
double x, y;
ULONGLONG tick;
bool cursorOn;
std::wstring cursorName;

// Measure the loaded artwork: the silhouette box (animation pivots) and,
// for cats and dogs, the stride geometry of the walk pose — the hip line
// where the silhouette stops being one mass, and the gap between the feet.
void AnalyzeSprite(int variant)
{
    walkHip = -1;
    walkSplit = -1;
    auto alpha = [](const DWORD* img, int r, int c) {
        return (img[r * N + c] >> 24) > 10;
    };
    const DWORD* sit = images.data() + Sit * N * N;
    spriteTop = N;
    spriteBottom = -1;
    double sumX = 0;
    long cnt = 0;
    for (int r = 0; r < N; ++r)
        for (int c = 0; c < N; ++c)
            if (alpha(sit, r, c)) {
                if (r < spriteTop) spriteTop = r;
                if (r > spriteBottom) spriteBottom = r;
                sumX += c;
                ++cnt;
            }
    if (!cnt) { spriteTop = 0; spriteBottom = N - 1; return; }
    spriteCx = sumX / cnt;
    if (variant < FIRST_CAT || variant > LAST_DOG) return;
    const DWORD* wk = images.data() + Walk1 * N * N;
    int top = N, bot = -1;
    for (int r = 0; r < N; ++r)
        for (int c = 0; c < N; ++c)
            if (alpha(wk, r, c)) {
                if (r < top) top = r;
                if (r > bot) bot = r;
            }
    if (bot < 0) return;
    auto runCount = [&](int r) {
        int runs = 0;
        bool in = false;
        for (int c = 0; c < N; ++c) {
            bool a = alpha(wk, r, c);
            if (a && !in) { ++runs; in = true; }
            else if (!a) in = false;
        }
        return runs;
    };
    int hip = bot;
    for (int r = bot; r > top + 5; --r) {
        bool single = true;
        for (int k = r - 5; k <= r; ++k)
            if (runCount(k) != 1) { single = false; break; }
        if (single) { hip = r; break; }
    }
    walkHip = hip;
    struct Span { int lo, hi; };
    std::vector<Span> spans;
    for (int r = std::max(hip, bot - 3); r <= bot; ++r) {
        int c = 0;
        while (c < N) {
            if (!alpha(wk, r, c)) { ++c; continue; }
            int s = c;
            while (c < N && alpha(wk, r, c)) ++c;
            if (c - s < 3) continue;
            bool merged = false;
            for (auto& sp : spans)
                if (c >= sp.lo && s - 1 <= sp.hi) {
                    sp.lo = std::min(sp.lo, s);
                    sp.hi = std::max(sp.hi, c - 1);
                    merged = true;
                    break;
                }
            if (!merged) spans.push_back({s, c - 1});
        }
    }
    std::vector<Span> feet;
    for (auto& sp : spans)
        if (sp.hi - sp.lo + 1 >= 4) feet.push_back(sp);
    if (feet.size() < 2) return;
    std::sort(feet.begin(), feet.end(),
              [](const Span& a, const Span& b) { return a.lo < b.lo; });
    double sx = 0;
    long sc = 0;
    for (int r = hip; r <= bot; ++r)
        for (int c = 0; c < N; ++c)
            if (alpha(wk, r, c)) { sx += c; ++sc; }
    if (!sc) return;
    double centroid = sx / sc, best = 1e9;
    for (size_t i = 0; i + 1 < feet.size(); ++i) {
        double gapC = (feet[i].hi + feet[i + 1].lo) / 2.0;
        double d = std::abs(gapC - centroid);
        if (d < best) { best = d; walkSplit = static_cast<int>(std::lround(gapC)); }
    }
}

bool Load(int choice)
{
    const int variant = Resolve(choice);
    if (loaded == variant && loadedMode == mode) return true;
    std::wstring path(32768, L'\0');
    DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (!length || length >= path.size()) return false;
    path.resize(length);
    path.resize(path.find_last_of(L'\\') + 1);
    std::wstring dir = variants[variant].dir;
    if (mode == 1) dir.replace(0, 7, L"sprites-pixel"); // "sprites" -> "sprites-pixel"
    path += dir;
    path += L"\\";
    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(factory.GetAddressOf())))) return false;
    auto loadOne = [&](const wchar_t* file, DWORD* dst) {
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICBitmapScaler> scaler;
        ComPtr<IWICFormatConverter> converter;
        UINT w = 0, h = 0;
        if (FAILED(factory->CreateDecoderFromFilename((path + file).c_str(), nullptr,
                GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder)) ||
            FAILED(decoder->GetFrame(0, &frame)) ||
            FAILED(frame->GetSize(&w, &h)) || w != h ||
            FAILED(factory->CreateFormatConverter(&converter))) return false;
        IWICBitmapSource* source = frame.Get();
        if (w != N) { // Sprites may be authored at another square size; scale to N.
            if (FAILED(factory->CreateBitmapScaler(&scaler)) ||
                FAILED(scaler->Initialize(frame.Get(), N, N,
                    WICBitmapInterpolationModeFant))) return false;
            source = scaler.Get();
        }
        return SUCCEEDED(converter->Initialize(source, GUID_WICPixelFormat32bppPBGRA,
                WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)) &&
            SUCCEEDED(converter->CopyPixels(nullptr, N * 4, N * N * 4,
                reinterpret_cast<BYTE*>(dst)));
    };
    Pixels next(Total * N * N);
    for (int i = 0; i < Blink; ++i)
        if (!loadOne(files[i], next.data() + i * N * N)) return false;
    // blink.png is optional: fall back to the open-eyed sit frame.
    if (!loadOne(files[Blink], next.data() + Blink * N * N))
        std::copy_n(next.data() + Sit * N * N, N * N,
            next.data() + Blink * N * N);
    images.swap(next);
    loaded = variant;
    loadedMode = mode;
    loadedBird = std::wcsncmp(variants[variant].sel, L"bird:", 5) == 0;
    AnalyzeSprite(variant);
    fleeState = 0;
    lastPose = -1;
    return true;
}

// Opaque pixel lettering with a white outline on the premultiplied surface.
void DrawZzz(DWORD* dst, int phase)
{
    for (int i = 0; i < 3; ++i) {
        int size = std::max(5, (10 - i * 2) * N / 128);
        int ox = 51 + 9 * i, oy = 25 - 7 * i - phase * N / 128;
        for (int border = 1; border >= 0; --border)
            for (int row = 0; row < size; ++row)
                for (int col = 0; col < size; ++col) {
                    if (row >= 2 && row < size - 2 && std::abs(row + col - size + 1) > 1)
                        continue;
                    for (int a = -border; a <= border; ++a)
                        for (int b = -border; b <= border; ++b)
                            dst[(oy + row + a) * N + ox + col + b] =
                                border ? 0xffffffffu : 0xff565384u;
                }
    }
}

void Render(POINT pos, Pose pose, int phase)
{
    bool flip = left && (pose == Walk1 || pose == Walk2);
    if (lastPose == pose && lastPhase == phase && lastLeft == flip &&
        lastBreathQ == breathQ && lastSwayQ == swayQ && lastHeadQ == headQ &&
        lastWalkSinQ == walkSinQ && lastLetterQ == letterQ &&
        lastPos.x == pos.x && lastPos.y == pos.y) return;
    auto dst = static_cast<DWORD*>(bits);
    auto src = images.data() + pose * N * N;
    bool walking = (pose == Walk1 || pose == Walk2) && !loadedBird;
    bool resting = pose == Sit || pose == Bored || pose == SleepPose || pose == Blink;
    if (stage.size() != N * N) stage.resize(N * N);
    DWORD* out = stage.data();
    bool staged = true;
    if (walking && walkSplit >= 0) {
        // Stride: below the hip line the artwork is sheared into two
        // halves at the gap between the feet, moving in opposite
        // directions, while the body rolls gently from side to side.
        double leg = 3.0 * walkSinQ / 256.0;  // px at the feet
        double roll = 1.2 * walkSinQ / 256.0; // px at the head
        double span = std::max(1, spriteBottom - spriteTop);
        for (int r = 0; r < N; ++r) {
            double ramp = std::min(1.0, std::max(0.0, (r - (walkHip - 2)) / 10.0));
            double t = std::min(1.0, std::max(0.0, (spriteBottom - r) / span));
            int shift = static_cast<int>(std::lround(roll * t));
            for (int c = 0; c < N; ++c) {
                double dy = (c <= walkSplit ? leg : -leg) * ramp;
                int sr = static_cast<int>(std::lround(r - dy));
                int sc = c + shift;
                out[r * N + c] = (sr >= 0 && sr < N && sc >= 0 && sc < N)
                    ? src[sr * N + sc] : 0u;
            }
        }
    } else if (resting && (breathQ != 1024 || swayQ != 0 || headQ != 0)) {
        // Idle life: a breathing scale around the bottom edge with a
        // slight counter-scale in width, a slow sway that moves the top
        // of the sprite most, and a small head bob trailing the breath.
        double s = breathQ / 1024.0;
        double ws = 1.0 - (s - 1.0) * 0.45;
        double sway = swayQ / 256.0, head = headQ / 256.0;
        double span = std::max(1, spriteBottom - spriteTop);
        double neck = spriteTop + span * 0.45;
        for (int r = 0; r < N; ++r) {
            double srF = (N - 1) - (N - 1 - r) / s;
            if (r < neck) srF += head * std::min(1.0, (neck - r) / 10.0);
            int sr = static_cast<int>(std::lround(srF));
            double t = std::min(1.0, std::max(0.0, (spriteBottom - r) / span));
            double shift = sway * std::pow(t, 1.1);
            for (int c = 0; c < N; ++c) {
                int sc = static_cast<int>(std::lround(
                    spriteCx + (c - spriteCx) / ws + shift));
                out[r * N + c] = (sr >= 0 && sr < N && sc >= 0 && sc < N)
                    ? src[sr * N + sc] : 0u;
            }
        }
    } else if (!flip) {
        std::copy_n(src, N * N, out);
    } else {
        staged = false; // plain mirrored copy, written straight to bits
    }
    if (staged) {
        if (!flip) std::copy_n(out, N * N, dst);
        else for (int r = 0; r < N; ++r)
            std::reverse_copy(out + r * N, out + (r + 1) * N, dst + r * N);
    } else {
        for (int r = 0; r < N; ++r)
            std::reverse_copy(src + r * N, src + (r + 1) * N, dst + r * N);
    }
    if (pose == SleepPose && loaded && !variants[loaded].bakedZzz) DrawZzz(dst, phase);
    if (letterQ >= 0) DrawLetter(dst, letterQ);
    SIZE size{N, N};
    POINT zero{};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    if (UpdateLayeredWindow(hwnd, nullptr, &pos, &size, dc, &zero, 0, &blend, ULW_ALPHA)) {
        lastPos = pos;
        lastPose = pose;
        lastPhase = phase;
        lastLeft = flip;
        lastBreathQ = breathQ;
        lastSwayQ = swayQ;
        lastHeadQ = headQ;
        lastWalkSinQ = walkSinQ;
        lastLetterQ = letterQ;
        if (!IsWindowVisible(hwnd)) ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    }
}

std::wstring ReadNoticeToken()
{
    wchar_t buf[128]{};
    DWORD bytes = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, KEY, L"PetNoticeToken",
                     RRF_RT_REG_SZ, nullptr, buf, &bytes) != ERROR_SUCCESS)
        return {};
    buf[127] = L'\0';
    return buf;
}

bool HttpGet(const std::wstring& url, std::string& out)
{
    HINTERNET net = InternetOpenW(L"MugiPet", INTERNET_OPEN_TYPE_PRECONFIG,
                                  nullptr, nullptr, 0);
    if (!net) return false;
    DWORD timeout = 5000;
    InternetSetOptionW(net, INTERNET_OPTION_CONNECT_TIMEOUT, &timeout, sizeof(timeout));
    InternetSetOptionW(net, INTERNET_OPTION_SEND_TIMEOUT, &timeout, sizeof(timeout));
    InternetSetOptionW(net, INTERNET_OPTION_RECEIVE_TIMEOUT, &timeout, sizeof(timeout));
    HINTERNET file = InternetOpenUrlW(net, url.c_str(), nullptr, 0,
        INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE, 0);
    bool ok = false;
    if (file) {
        char buf[2048];
        DWORD read = 0;
        out.clear();
        while (InternetReadFile(file, buf, sizeof(buf), &read) && read) {
            out.append(buf, read);
            if (out.size() > 262144) break;
        }
        ok = !out.empty();
        InternetCloseHandle(file);
    }
    InternetCloseHandle(net);
    return ok;
}

bool HttpPostForm(const std::wstring& url, const std::string& body)
{
    const size_t scheme = url.find(L"://");
    if (scheme == std::wstring::npos) return false;
    const size_t hostBegin = scheme + 3;
    const size_t pathBegin = url.find(L'/', hostBegin);
    if (pathBegin == std::wstring::npos) return false;
    const std::wstring host = url.substr(hostBegin, pathBegin - hostBegin);
    const std::wstring path = url.substr(pathBegin);
    HINTERNET net = InternetOpenW(L"MugiPet", INTERNET_OPEN_TYPE_PRECONFIG,
                                  nullptr, nullptr, 0);
    if (!net) return false;
    DWORD timeout = 5000;
    InternetSetOptionW(net, INTERNET_OPTION_CONNECT_TIMEOUT, &timeout, sizeof(timeout));
    InternetSetOptionW(net, INTERNET_OPTION_SEND_TIMEOUT, &timeout, sizeof(timeout));
    InternetSetOptionW(net, INTERNET_OPTION_RECEIVE_TIMEOUT, &timeout, sizeof(timeout));
    bool ok = false;
    HINTERNET conn = InternetConnectW(net, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT,
                                      nullptr, nullptr, INTERNET_SERVICE_HTTP, 0, 0);
    if (conn) {
        HINTERNET req = HttpOpenRequestW(conn, L"POST", path.c_str(), nullptr,
            nullptr, nullptr, INTERNET_FLAG_SECURE | INTERNET_FLAG_RELOAD, 0);
        if (req) {
            ok = HttpSendRequestW(req,
                L"Content-Type: application/x-www-form-urlencoded",
                static_cast<DWORD>(-1), const_cast<char*>(body.c_str()),
                static_cast<DWORD>(body.size())) != FALSE;
            InternetCloseHandle(req);
        }
        InternetCloseHandle(conn);
    }
    InternetCloseHandle(net);
    return ok;
}

std::wstring Utf8ToWide(const std::string& s)
{
    if (s.empty()) return {};
    const int len = MultiByteToWideChar(CP_UTF8, 0, s.data(),
                                        static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring w(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                        w.data(), len);
    return w;
}

// Extracts a JSON string field, searching from `from`. Handles the
// standard escapes including \uXXXX surrogate pairs.
bool JsonString(const std::wstring& json, const wchar_t* key, size_t from,
                std::wstring& out, size_t& next)
{
    const std::wstring pat = std::wstring(L"\"") + key + L"\"";
    size_t p = json.find(pat, from);
    if (p == std::wstring::npos) return false;
    p = json.find(L':', p + pat.size());
    if (p == std::wstring::npos) return false;
    p = json.find(L'"', p + 1);
    if (p == std::wstring::npos) return false;
    ++p;
    out.clear();
    while (p < json.size()) {
        wchar_t c = json[p++];
        if (c == L'"') { next = p; return true; }
        if (c == L'\\' && p < json.size()) {
            wchar_t e = json[p++];
            switch (e) {
            case L'n': out += L'\n'; break;
            case L'r': out += L'\r'; break;
            case L't': out += L'\t'; break;
            case L'u': {
                auto hex4 = [&]() -> unsigned {
                    unsigned v = 0;
                    for (int i = 0; i < 4 && p < json.size(); ++i) {
                        wchar_t h = json[p++];
                        v <<= 4;
                        if (h >= L'0' && h <= L'9') v |= h - L'0';
                        else if (h >= L'a' && h <= L'f') v |= h - L'a' + 10;
                        else if (h >= L'A' && h <= L'F') v |= h - L'A' + 10;
                    }
                    return v;
                };
                unsigned u = hex4();
                if (u >= 0xD800 && u <= 0xDBFF && p + 1 < json.size() &&
                    json[p] == L'\\' && json[p + 1] == L'u') {
                    p += 2;
                    unsigned lo = hex4();
                    if (lo >= 0xDC00 && lo <= 0xDFFF)
                        u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
                }
                if (u < 0x10000) {
                    out += static_cast<wchar_t>(u);
                } else {
                    out += static_cast<wchar_t>(0xD800 + ((u - 0x10000) >> 10));
                    out += static_cast<wchar_t>(0xDC00 + ((u - 0x10000) & 0x3FF));
                }
                break;
            }
            default: out += e; break;
            }
        } else out += c;
    }
    return false;
}

// 1 = oldest unread notice fetched, 0 = none unread, -1 = fetch failed.
int FetchOldestNotice(const std::wstring& token, Notice& out)
{
    std::string utf8;
    if (!HttpGet(L"https://mugi.mysacca.ai/pet-notices.php?a=poll&t=" + token, utf8))
        return -1;
    const std::wstring json = Utf8ToWide(utf8);
    const size_t idKey = json.find(L"\"id\"");
    if (idKey == std::wstring::npos) return 0;
    size_t p = json.find(L':', idKey);
    if (p == std::wstring::npos) return -1;
    ++p;
    while (p < json.size() && (json[p] == L' ' || json[p] == L'\t')) ++p;
    long long id = 0;
    bool digits = false;
    while (p < json.size() && json[p] >= L'0' && json[p] <= L'9') {
        id = id * 10 + (json[p++] - L'0');
        digits = true;
    }
    if (!digits) return -1;
    std::wstring title, body;
    size_t next = p;
    JsonString(json, L"title", p, title, next);
    JsonString(json, L"body", next, body, next);
    out.id = id;
    out.title = title;
    out.body = body;
    return 1;
}

void PostLetterState(Notice* n) // takes ownership; nullptr clears
{
    if (hwnd) {
        if (!PostMessageW(hwnd, kLetterMsg, 0, reinterpret_cast<LPARAM>(n)))
            delete n;
    } else delete n;
}

void LetterPollLoop()
{
    const std::wstring token = ReadNoticeToken();
    if (token.empty()) return;
    bool postedHas = false;
    long long postedId = -1;
    int waitSlices = 8; // first check after ~4 s, then about once a minute
    while (!letterStop.load()) {
        for (int i = 0; i < waitSlices && !letterStop.load(); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
        if (letterStop.load()) break;
        waitSlices = 120;
        Notice n;
        const int r = FetchOldestNotice(token, n);
        if (r < 0) continue;
        const bool has = r == 1;
        if (has != postedHas || (has && n.id != postedId)) {
            postedHas = has;
            postedId = has ? n.id : -1;
            PostLetterState(has ? new Notice(n) : nullptr);
        }
    }
}

void AckAndRefetch(long long id)
{
    const std::wstring token = ReadNoticeToken();
    if (token.empty()) return;
    HttpPostForm(L"https://mugi.mysacca.ai/pet-notices.php?a=ack&t=" + token,
                 "id=" + std::to_string(id));
    Notice n;
    if (FetchOldestNotice(token, n) == 1)
        PostLetterState(new Notice(n));
}

// The envelope the pet holds while a notice is unread: cream paper,
// indigo border and flap, vermillion seal, drawn over the finished
// frame at the lower middle of the sprite so every kind and both
// art modes show it the same way.
void DrawLetter(DWORD* dst, int step)
{
    static constexpr int bob[4] = {0, -1, -2, -1};
    const int w = 34, h = 22;
    const int cx = static_cast<int>(std::lround(spriteCx));
    const int span = std::max(1, spriteBottom - spriteTop);
    const int cy = spriteTop + span * 3 / 5 + bob[step & 3];
    const int x0 = std::max(1, std::min(cx - w / 2, N - w - 1));
    const int y0 = std::max(1, std::min(cy - h / 2, N - h - 1));
    constexpr DWORD kPaper = 0xFFF6F0DD, kInk = 0xFF27396B, kSeal = 0xFFEE4A21;
    for (int r = 0; r < h; ++r)
        for (int c = 0; c < w; ++c)
            dst[(y0 + r) * N + x0 + c] =
                (r == 0 || c == 0 || r == h - 1 || c == w - 1) ? kInk : kPaper;
    const int flapDrop = h * 3 / 5;
    for (int dx = 0; dx <= w / 2; ++dx) {
        const int fy = y0 + (flapDrop * dx) / (w / 2);
        dst[fy * N + x0 + dx] = kInk;
        dst[fy * N + x0 + w - 1 - dx] = kInk;
    }
    const int sx = x0 + w / 2, sy = y0 + h / 2 + 2;
    for (int r = -3; r <= 3; ++r)
        for (int c = -3; c <= 3; ++c)
            if (r * r + c * c <= 9)
                dst[(sy + r) * N + sx + c] = kSeal;
}

void CloseLetter();

void OpenLetter()
{
    if (!letterPending) return;
    if (letterWnd) {
        ShowWindow(letterWnd, SW_SHOW);
        SetForegroundWindow(letterWnd);
        return;
    }
    RECT pr{};
    GetWindowRect(hwnd, &pr);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromPoint({pr.left, pr.top}, MONITOR_DEFAULTTONEAREST), &mi);
    const int W = 348, H = 240;
    const int lx = std::max(mi.rcWork.left, std::min(pr.left, mi.rcWork.right - W));
    const int ly = std::max(mi.rcWork.top, std::min(pr.top, mi.rcWork.bottom - H));
    letterWnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, LETTER_CLASS,
        L"お知らせ", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        lx, ly, W, H, nullptr, nullptr, petInstance, nullptr);
    if (!letterWnd) return;
    const std::wstring text = letterTitle + L"\r\n\r\n" + letterBody;
    HWND edit = CreateWindowExW(0, L"EDIT", text.c_str(),
        WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY | WS_VSCROLL,
        10, 10, W - 36, H - 100, letterWnd, nullptr, petInstance, nullptr);
    if (edit) SendMessageW(edit, WM_SETFONT,
        reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    HWND btn = CreateWindowExW(0, L"BUTTON", L"閉じる",
        WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
        W - 120, H - 78, 94, 30, letterWnd,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(LETTER_CLOSE)),
        petInstance, nullptr);
    if (btn) SendMessageW(btn, WM_SETFONT,
        reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    ShowWindow(letterWnd, SW_SHOW);
    SetForegroundWindow(letterWnd);
}

void CloseLetter()
{
    const long long id = letterId;
    letterPending = false;
    letterId = 0;
    if (letterWnd) { DestroyWindow(letterWnd); letterWnd = nullptr; }
    if (id > 0) std::thread(AckAndRefetch, id).detach();
}

LRESULT CALLBACK LetterProc(HWND h, UINT msg, WPARAM w, LPARAM l)
{
    if (msg == WM_COMMAND && LOWORD(w) == LETTER_CLOSE) { CloseLetter(); return 0; }
    if (msg == WM_CLOSE) { CloseLetter(); return 0; }
    if (msg == WM_DESTROY) { if (letterWnd == h) letterWnd = nullptr; return 0; }
    return DefWindowProcW(h, msg, w, l);
}

// A click on the body sends the pet running for the nearest edge of
// the monitor it is on; it comes back near the cursor 60 s later.
void StartFlee()
{
    if (!enabled || !loaded || fleeState != 0) return;
    POINT c{static_cast<LONG>(std::lround(x)) + N / 2,
            static_cast<LONG>(std::lround(y)) + N / 2};
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(MonitorFromPoint(c, MONITOR_DEFAULTTONEAREST), &mi)) return;
    const RECT& m = mi.rcMonitor;
    int dl = c.x - m.left, dr = m.right - c.x, dtp = c.y - m.top, db = m.bottom - c.y;
    int nearest = std::min(std::min(dl, dr), std::min(dtp, db));
    fleeTx = x;
    fleeTy = y;
    if (nearest == dl) fleeTx = m.left - N - 16;
    else if (nearest == dr) fleeTx = m.right + 16;
    else if (nearest == dtp) fleeTy = m.top - N - 16;
    else fleeTy = m.bottom + 16;
    fleeState = 1;
}

void ReturnPet()
{
    POINT p{};
    MONITORINFO mi{sizeof(mi)};
    if (!GetCursorPos(&p) ||
        !GetMonitorInfoW(MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST), &mi)) {
        fleeState = 0;
        positioned = false;
        return;
    }
    const RECT& m = mi.rcMonitor;
    double ty = std::max(m.top, std::min(p.y + BELOW - FOOT, m.bottom - N));
    double tx = std::max(m.left, std::min(p.x - N / 2, m.right - N));
    int dl = p.x - m.left, dr = m.right - p.x, dtp = p.y - m.top, db = m.bottom - p.y;
    int nearest = std::min(std::min(dl, dr), std::min(dtp, db));
    if (nearest == dl) { x = m.left - N / 2; y = ty; }
    else if (nearest == dr) { x = m.right - N / 2; y = ty; }
    else if (nearest == dtp) { x = tx; y = m.top - N / 2; }
    else { x = tx; y = m.bottom - N / 2; }
    positioned = true;
    fleeState = 0;
}

void Step()
{
    if (!enabled || !loaded || !hwnd) return;
    POINT p{};
    if (!GetCursorPos(&p)) return;
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST), &mi)) return;
    const RECT& m = mi.rcMonitor;
    double tx = std::max(m.left, std::min(p.x - N / 2, m.right - N));
    double ty = std::max(m.top, std::min(p.y + BELOW - FOOT, m.bottom - N));
    ULONGLONG now = GetTickCount64();
    double dt = std::min(0.08, (now - tick) * 0.001);
    tick = now;
    if (fleeState == 2) {
        if (now - awayStart < 60000) return; // stay away 60s after fleeing (Mori, 2026-12-17)
        ReturnPet();
    }
    if (!positioned) { x = tx; y = ty; positioned = true; }
    double dx = tx - x, dy = ty - y, distance = std::hypot(dx, dy);
    bool moving = distance > 1.5;
    if (fleeState == 1) {
        double fdist = std::hypot(fleeTx - x, fleeTy - y);
        double stepLen = (loadedBird ? 3400.0 : 2600.0) * dt;
        if (fdist <= stepLen) {
            x = fleeTx;
            y = fleeTy;
            fleeState = 2;
            awayStart = now;
            ShowWindow(hwnd, SW_HIDE);
            return;
        }
        x += (fleeTx - x) / fdist * stepLen;
        y += (fleeTy - y) / fdist * stepLen;
        double adv = stepLen * 6.283185307179586 / kStridePx;
        if (adv > dt * kMaxPhaseRate) adv = dt * kMaxPhaseRate;
        walkPhase += adv;
        moving = true;
    } else if (moving) {
        if (std::abs(dx) > 1) left = dx < 0;
        double factor = std::min(1 - std::exp(-3.0 * dt), SPEED * dt / distance);
        double ox = x, oy = y;
        x += dx * factor;
        y += dy * factor;
        // The stride phase advances with the distance actually travelled,
        // so the steps slow down as the pet catches up with the cursor.
        double adv = std::hypot(x - ox, y - oy) * 6.283185307179586 / kStridePx;
        if (adv > dt * kMaxPhaseRate) adv = dt * kMaxPhaseRate;
        walkPhase += adv;
    } else { x = tx; y = ty; }

    LASTINPUTINFO input{sizeof(input)};
    DWORD idle = GetLastInputInfo(&input) ? GetTickCount() - input.dwTime : 0;
    // Cats and dogs walk on the Walk1 artwork with a synthesized stride;
    // birds keep the two-frame wing flap (faster while fleeing).
    Pose pose = moving ? (loadedBird && (now / (fleeState == 1 ? 90 : FRAME)) % 2
                               ? Walk2 : Walk1) : Sit;
    int phase = 0;
    if (idle >= SLEEP_AFTER_MS) {
        pose = SleepPose;
        phase = 8 - std::abs(8 - static_cast<int>((now / 120) % 16));
    } else if (idle >= BORED_AFTER_MS) pose = Bored;

    // Animation state for this tick. Resting poses breathe deeply enough
    // to be seen, with a slow sway and a small head bob; walking cats and
    // dogs run the stride cycle; perched birds hover with a wide bob.
    breathQ = 1024;
    swayQ = 0;
    headQ = 0;
    walkSinQ = 0;
    if (moving && !loadedBird) {
        walkSinQ = static_cast<int>(std::lround(std::sin(walkPhase) * 256.0));
    } else if (pose == Sit || pose == Bored || pose == SleepPose) {
        double period = pose == SleepPose ? 4600.0 : pose == Bored ? 3400.0 : 2600.0;
        double amp = pose == SleepPose ? 0.055 : pose == Bored ? 0.040 : 0.045;
        double ph = now * 6.283185307179586 / period;
        breathQ = static_cast<int>(std::lround((1.0 + amp * std::sin(ph)) * 1024.0));
        if (pose != SleepPose) {
            double sway = (pose == Bored ? 1.2 : 1.6) * std::sin(
                now * 6.283185307179586 / (pose == Bored ? 4700.0 : 3900.0) + 1.3);
            swayQ = static_cast<int>(std::lround(sway * 256.0));
            headQ = static_cast<int>(std::lround(1.1 * std::sin(ph - 0.7) * 256.0));
        }
    }
    Pose shown = pose;
    if (pose == Sit) {
        if (nextBlink && now >= nextBlink && now < nextBlink + 280)
            shown = Blink;
        else if (!nextBlink || now >= nextBlink + 280) {
            ULONGLONG hash = now * 2654435761ull;
            if (doubleBlink) {
                nextBlink = now + 750;
                doubleBlink = false;
            } else {
                nextBlink = now + 2600 + (hash >> 16) % 2400;
                doubleBlink = ((hash >> 24) % 4) == 0;
            }
        }
    }
    letterQ = letterPending ? static_cast<int>((now / 300) % 4) : -1;
    POINT rp{std::lround(x), std::lround(y)};
    if (moving && !loadedBird) {
        // Body bob: the body lifts twice per stride cycle.
        rp.y -= static_cast<long>(std::lround(2.0 * std::abs(std::cos(walkPhase))));
    }
    if (shown == Sit && loadedBird) {
        rp.y += static_cast<long>(std::lround(
            std::sin(now * 6.283185307179586 / 1400.0) * 3.0));
        rp.x += static_cast<long>(std::lround(
            std::sin(now * 6.283185307179586 / 2300.0) * 1.0));
    }
    Render(rp, shown, phase);
}

// The same test the hit test uses: the pointer is on the pet only over
// an opaque pixel of the frame that is actually on screen.
bool PointOnBody(POINT pt)
{
    if (!hwnd || !bits) return false;
    RECT rc{};
    if (!GetWindowRect(hwnd, &rc)) return false;
    int cx = pt.x - rc.left, cy = pt.y - rc.top;
    if (cx < 0 || cy < 0 || cx >= N || cy >= N) return false;
    return (static_cast<DWORD*>(bits)[cy * N + cx] >> 24) > 10;
}

// Wheel routing depends on the focus / scroll settings of the machine,
// so the pet takes its wheel events from a low-level hook instead: a
// wheel turn over the body is the pet's, everything else passes on.
LRESULT CALLBACK MouseHook(int code, WPARAM w, LPARAM l)
{
    if (code >= 0 && w == WM_MOUSEWHEEL && enabled && loaded && fleeState == 0) {
        auto* ms = reinterpret_cast<MSLLHOOKSTRUCT*>(l);
        if (PointOnBody(ms->pt)) {
            short delta = static_cast<short>(HIWORD(ms->mouseData));
            PostMessageW(hwnd, kWheelMsg, MAKEWPARAM(0, static_cast<WORD>(delta)), 0);
            return 1;
        }
    }
    return CallNextHookEx(mouseHook, code, w, l);
}

LRESULT CALLBACK Proc(HWND h, UINT msg, WPARAM w, LPARAM l)
{
    if (msg == WM_TIMER && w == 1) { Step(); return 0; }
    if (msg == kLetterMsg) {
        auto* n = reinterpret_cast<Notice*>(l);
        if (n) {
            letterPending = true;
            letterId = n->id;
            letterTitle = n->title;
            letterBody = n->body;
            delete n;
        } else {
            letterPending = false;
            letterId = 0;
        }
        lastPose = -1; // force a redraw with / without the envelope
        return 0;
    }
    if (msg == WM_NCHITTEST) {
        // Only the pet's opaque body takes the click; the rest of the
        // window stays click-through, as before. The hit test reads the
        // frame that is actually on screen (transforms included).
        POINT pt{static_cast<int>(static_cast<short>(LOWORD(l))),
                 static_cast<int>(static_cast<short>(HIWORD(l)))};
        return PointOnBody(pt) ? HTCLIENT : HTTRANSPARENT;
    }
    if (msg == WM_MOUSEWHEEL || msg == kWheelMsg) {
        // Wheel over the body (the hit test above lets the rest of the
        // window pass through): cycle to the next / previous kind in
        // menu order, with the same treatment as a menu pick.
        if (enabled && loaded && fleeState == 0) {
            wheelAcc += GET_WHEEL_DELTA_WPARAM(w);
            while (wheelAcc >= WHEEL_DELTA || wheelAcc <= -WHEEL_DELTA) {
                int step = wheelAcc > 0 ? 1 : -1;
                wheelAcc -= step * WHEEL_DELTA;
                int next = Resolve(selection) + step;
                if (next > COUNT - 1) next = 1;
                if (next < 1) next = COUNT - 1;
                HandleCommand(FIRST + next);
            }
        }
        return 0;
    }
    if (msg == WM_RBUTTONUP) {
        // Mori (2026-12-17): no two-step menu-then-panel. The launcher
        // opens right here, its tiles ready to press; the pet's own
        // settings ride along as a small auxiliary strip in the panel.
        if (enabled && loaded && fleeState == 0) {
            POINT pt{static_cast<int>(static_cast<short>(LOWORD(l))),
                     static_cast<int>(static_cast<short>(HIWORD(l)))};
            ClientToScreen(h, &pt);
            launcher::ToggleAt(pt);
        }
        return 0;
    }
    if (msg == WM_LBUTTONDOWN) {
        // With an unread notice the click opens the letter instead
        // of making the pet flee (Mori, 2026-12-17).
        if (letterPending) OpenLetter();
        else StartFlee();
        return 0;
    }
    if (msg == WM_CLOSE) return 0;
    return DefWindowProcW(h, msg, w, l);
}

void Refresh()
{
    if (!hwnd) return;
    KillTimer(hwnd, 1);
    if (!enabled || !loaded) {
        ShowWindow(hwnd, SW_HIDE);
        positioned = false;
        fleeState = 0;
        lastPose = -1;
        return;
    }
    Step();
    SetTimer(hwnd, 1, PERIOD, nullptr);
}

// Mori (2026-12-17): the pointer stays the normal arrow even while the
// pet is shown; the custom cursors (teaser / bone / butterfly) are no
// longer applied, in pixel mode too. If one is still on from an earlier
// run, put the arrow back here. The restore safety net in cursor.cpp
// (the RestorePending flag, checked at startup) stays in place.
void ApplyCursor()
{
    if (cursorOn) {
        mugi_cursor::SetEnabled(false);
        cursorOn = false;
        cursorName.clear();
    }
}

void LoadError()
{
    MessageBoxW(nullptr, L"ペットの画像を読み込めません。実行ファイル横の画像フォルダーを確認してください。",
                L"ムギ", MB_OK | MB_ICONWARNING);
}
} // namespace

void Initialize(HINSTANCE instance)
{
    ULONG seeds[4] = {};
    seeds[0] = GetTickCount() ^ GetCurrentProcessId();
    BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(seeds), sizeof(seeds),
                    BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    draw = 1 + seeds[0] % (COUNT - 1);
    drawCat = FIRST_CAT + seeds[1] % (LAST_CAT - FIRST_CAT + 1);
    drawDog = FIRST_DOG + seeds[2] % (LAST_DOG - FIRST_DOG + 1);
    drawBird = FIRST_BIRD + seeds[3] % (LAST_BIRD - FIRST_BIRD + 1);
    DWORD value = 1, bytes = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, KEY, L"CursorPetEnabled", RRF_RT_REG_DWORD,
                     nullptr, &value, &bytes) == ERROR_SUCCESS) enabled = value != 0;
    value = 0; bytes = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, KEY, L"CursorPetMode", RRF_RT_REG_DWORD,
                     nullptr, &value, &bytes) == ERROR_SUCCESS) mode = value ? 1 : 0;
    wchar_t id[64]{};
    bytes = sizeof(id);
    if (RegGetValueW(HKEY_CURRENT_USER, KEY, L"CursorPetSelection", RRF_RT_REG_SZ,
                     nullptr, id, &bytes) == ERROR_SUCCESS) {
        for (int i = 0; i < COUNT; ++i)
            if (!wcscmp(id, variants[i].sel)) selection = i;
        if (!wcscmp(id, L"cat:random")) selection = SEL_CAT_RANDOM;
        else if (!wcscmp(id, L"dog:random")) selection = SEL_DOG_RANDOM;
        else if (!wcscmp(id, L"bird:random")) selection = SEL_BIRD_RANDOM;
    }

    WNDCLASSW wc{};
    wc.hInstance = instance;
    wc.lpfnWndProc = Proc;
    wc.lpszClassName = CLASS_NAME;
    if (!RegisterClassW(&wc)) return;
    petInstance = instance;
    WNDCLASSW lc{};
    lc.hInstance = instance;
    lc.lpfnWndProc = LetterProc;
    lc.lpszClassName = LETTER_CLASS;
    lc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    lc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    RegisterClassW(&lc);
    dc = CreateCompatibleDC(nullptr);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = N;
    info.bmiHeader.biHeight = -N;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dc || !bitmap || !(previous = SelectObject(dc, bitmap))) return;
    // Not WS_EX_TRANSPARENT: WM_NCHITTEST above passes clicks through
    // everywhere except on the pet's opaque body pixels.
    hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW |
        WS_EX_NOACTIVATE, CLASS_NAME, L"", WS_POPUP,
        0, 0, N, N, nullptr, nullptr, instance, nullptr);
    if (!hwnd) return;
    mouseHook = SetWindowsHookExW(WH_MOUSE_LL, MouseHook, instance, 0);
    if (enabled && !Load(selection)) {
        enabled = false;
        OutputDebugStringW(L"Mugi: cannot load pet sprites.\n");
    }
    Refresh();
    ApplyCursor();
    letterThread = std::thread(LetterPollLoop);
}

void Shutdown()
{
    letterStop = true;
    if (letterThread.joinable()) letterThread.join();
    if (letterWnd) { DestroyWindow(letterWnd); letterWnd = nullptr; }
    if (cursorOn) {
        mugi_cursor::SetEnabled(false);
        cursorOn = false;
        cursorName.clear();
    }
    if (mouseHook) { UnhookWindowsHookEx(mouseHook); mouseHook = nullptr; }
    if (hwnd) { KillTimer(hwnd, 1); DestroyWindow(hwnd); hwnd = nullptr; }
    if (previous) SelectObject(dc, previous);
    if (bitmap) DeleteObject(bitmap);
    if (dc) DeleteDC(dc);
    UnregisterClassW(CLASS_NAME, GetModuleHandleW(nullptr));
    images.clear();
}

void AppendItems(HMENU menu)
{
    UINT flags = hwnd ? MF_STRING : MF_GRAYED;
    AppendMenuW(menu, flags | (enabled && hwnd ? MF_CHECKED : 0), TOGGLE,
                L"カーソルペットを表示");
    HMENU sub = CreatePopupMenu();
    if (!sub) return;
    AppendMenuW(sub, MF_STRING | (selection == 0 ? MF_CHECKED : 0),
                FIRST, variants[0].name);
    HMENU cats = CreatePopupMenu();
    if (cats) {
        AppendMenuW(cats, MF_STRING | (selection == SEL_CAT_RANDOM ? MF_CHECKED : 0),
                    FIRST + SEL_CAT_RANDOM, L"ランダム");
        for (int i = FIRST_CAT; i <= LAST_CAT; ++i)
            AppendMenuW(cats, MF_STRING | (selection == i ? MF_CHECKED : 0),
                        FIRST + i, variants[i].name);
        AppendMenuW(sub, MF_POPUP, reinterpret_cast<UINT_PTR>(cats), L"ねこさん");
    }
    HMENU dogs = CreatePopupMenu();
    if (dogs) {
        AppendMenuW(dogs, MF_STRING | (selection == SEL_DOG_RANDOM ? MF_CHECKED : 0),
                    FIRST + SEL_DOG_RANDOM, L"ランダム");
        for (int i = FIRST_DOG; i <= LAST_DOG; ++i)
            AppendMenuW(dogs, MF_STRING | (selection == i ? MF_CHECKED : 0),
                        FIRST + i, variants[i].name);
        AppendMenuW(sub, MF_POPUP, reinterpret_cast<UINT_PTR>(dogs), L"ワンちゃん");
    }
    HMENU birds = CreatePopupMenu();
    if (birds) {
        AppendMenuW(birds, MF_STRING | (selection == SEL_BIRD_RANDOM ? MF_CHECKED : 0),
                    FIRST + SEL_BIRD_RANDOM, L"ランダム");
        for (int i = FIRST_BIRD; i <= LAST_BIRD; ++i)
            AppendMenuW(birds, MF_STRING | (selection == i ? MF_CHECKED : 0),
                        FIRST + i, variants[i].name);
        AppendMenuW(sub, MF_POPUP, reinterpret_cast<UINT_PTR>(birds), L"とりさん");
    }
    if (!AppendMenuW(menu, flags | MF_POPUP, reinterpret_cast<UINT_PTR>(sub),
                     L"カーソルペットの種類"))
        DestroyMenu(sub);
    HMENU style = CreatePopupMenu();
    if (style) {
        AppendMenuW(style, MF_STRING | (mode == 0 ? MF_CHECKED : 0),
                    MODE_FIRST, L"普通モード");
        AppendMenuW(style, MF_STRING | (mode == 1 ? MF_CHECKED : 0),
                    MODE_FIRST + 1, L"ピクセルモード");
        if (!AppendMenuW(menu, flags | MF_POPUP, reinterpret_cast<UINT_PTR>(style),
                         L"カーソルペットの描き方"))
            DestroyMenu(style);
    }
}

bool HandleCommand(int command)
{
    if (!hwnd || command < TOGGLE || command >= MODE_FIRST + 2) return false;
    LSTATUS result;
    if (command == TOGGLE) {
        if (!enabled && !Load(selection)) { LoadError(); return true; }
        enabled = !enabled;
        DWORD value = enabled;
        result = RegSetKeyValueW(HKEY_CURRENT_USER, KEY, L"CursorPetEnabled",
                                 REG_DWORD, &value, sizeof(value));
    } else if (command >= MODE_FIRST) {
        int newMode = command - MODE_FIRST;
        if (newMode == mode) return true;
        int oldMode = mode;
        mode = newMode;
        if (!Load(selection)) { mode = oldMode; LoadError(); return true; }
        DWORD value = static_cast<DWORD>(mode);
        result = RegSetKeyValueW(HKEY_CURRENT_USER, KEY, L"CursorPetMode",
                                 REG_DWORD, &value, sizeof(value));
    } else {
        int choice = command - FIRST;
        // A random pick re-draws on the spot, so the pet switches to a
        // freshly drawn kind of that scope right away.
        RerollDraws(choice);
        if (!Load(choice)) { LoadError(); return true; }
        selection = choice;
        auto id = SelectionId(choice);
        result = RegSetKeyValueW(HKEY_CURRENT_USER, KEY, L"CursorPetSelection", REG_SZ,
            id, static_cast<DWORD>((wcslen(id) + 1) * sizeof(wchar_t)));
    }
    Refresh();
    ApplyCursor();
    if (result != ERROR_SUCCESS)
        MessageBoxW(nullptr, L"カーソルペットの設定を保存できませんでした。今回のみ反映します。",
                    L"ムギ", MB_OK | MB_ICONWARNING);
    return true;
}
} // namespace pet
