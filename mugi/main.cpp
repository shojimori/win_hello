#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wrl.h>
#include <WebView2.h>
#include <string>
#include <cwchar>
#include <wininet.h>
#include <atomic>
#include <chrono>
#include <thread>
#pragma comment(lib, "wininet.lib")
#include "pet.h"
#include "launcher.h"
#include "cursor.h"

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

namespace {
constexpr wchar_t kTitle[] = L"Mugi - Mori's Unified Gateway for Integrations";
constexpr wchar_t kClass[] = L"Mugi.MainWindow.00E0DC30";
constexpr wchar_t kMutex[] = L"Local\\Mugi.Instance.00E0DC30";
constexpr UINT kTray = WM_APP + 1;
constexpr UINT kOpen = WM_APP + 2;
constexpr UINT kFailed = WM_APP + 3;
constexpr UINT kSavingMsg = WM_APP + 10; // saving-mode state from the poll thread
constexpr UINT_PTR kRetry = 1;
constexpr UINT kIcon = 101;
constexpr UINT kShowCommand = 1;
constexpr UINT kExitCommand = 2;
constexpr UINT kStartupCommand = 3;
constexpr UINT kLauncherCommand = 4;
constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kStartupValue[] = L"Mugi";

HWND window = nullptr;
UINT taskbarCreated = 0;
NOTIFYICONDATAW tray{};
ComPtr<ICoreWebView2Controller> controller;
ComPtr<ICoreWebView2> web;
bool failed = false;

// Saving mode (Mori, 2026-12-17): while the usage pacing is in
// saving mode, the tray icon switches to the vermillion kamon. The
// state comes from pet-notices.php on the Mugi server, polled about
// once a minute; the vermillion icon file sits next to mugi.exe.
HICON iconNormal = nullptr;
HICON iconSaving = nullptr;
bool savingMode = false;
std::atomic<bool> pollStop{false};
std::thread pollThread;

void ReportError(const wchar_t* stage, HRESULT hr)
{
    wchar_t detail[1024]{};
    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, static_cast<DWORD>(hr), 0, detail, ARRAYSIZE(detail), nullptr);
    wchar_t code[32]{};
    swprintf_s(code, L"0x%08lX", static_cast<unsigned long>(hr));
    std::wstring message = std::wstring(stage) + L"に失敗しました。\n" + code + L"\n" + detail;
    if (hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND))
        message += L"\nWebView2 Runtime のインストール状況を確認してください。";
    MessageBoxW(nullptr, message.c_str(), kTitle, MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
}

// Leave the WebView2 callback before displaying a modal dialog or closing the controller.
void Fail(const wchar_t* stage, HRESULT hr)
{
    if (!window || failed) return;
    failed = true;
    PostMessageW(window, kFailed, reinterpret_cast<WPARAM>(stage), static_cast<LPARAM>(hr));
}

std::wstring ReadNoticeToken()
{
    wchar_t buf[128]{};
    DWORD bytes = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Mugi", L"PetNoticeToken",
                     RRF_RT_REG_SZ, nullptr, buf, &bytes) != ERROR_SUCCESS)
        return {};
    buf[ARRAYSIZE(buf) - 1] = L'\0';
    return buf;
}

bool HttpGet(const std::wstring& url, std::string& out)
{
    HINTERNET net = InternetOpenW(L"Mugi", INTERNET_OPEN_TYPE_PRECONFIG,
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
        char buf[1024];
        DWORD read = 0;
        out.clear();
        while (InternetReadFile(file, buf, sizeof(buf), &read) && read) {
            out.append(buf, read);
            if (out.size() > 65536) break;
        }
        ok = !out.empty();
        InternetCloseHandle(file);
    }
    InternetCloseHandle(net);
    return ok;
}

void SavingPollLoop()
{
    const std::wstring token = ReadNoticeToken();
    if (token.empty()) return;
    const std::wstring url =
        L"https://mugi.mysacca.ai/pet-notices.php?a=saving&t=" + token;
    bool known = false, current = false;
    int waitSlices = 6; // first check after ~3 s, then about once a minute
    while (!pollStop.load()) {
        for (int i = 0; i < waitSlices && !pollStop.load(); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
        if (pollStop.load()) break;
        waitSlices = 120;
        std::string body;
        if (!HttpGet(url, body)) continue;
        const size_t key = body.find("\"saving\"");
        if (key == std::string::npos) continue;
        const size_t colon = body.find(':', key);
        if (colon == std::string::npos) continue;
        const size_t tv = body.find("true", colon);
        const size_t fv = body.find("false", colon);
        if (tv == std::string::npos && fv == std::string::npos) continue;
        const bool state = tv != std::string::npos &&
            (fv == std::string::npos || tv < fv);
        if (!known || state != current) {
            known = true;
            current = state;
            if (window) PostMessageW(window, kSavingMsg, state ? 1 : 0, 0);
        }
    }
}

void RegisterTray()
{
    if (Shell_NotifyIconW(NIM_ADD, &tray) || Shell_NotifyIconW(NIM_MODIFY, &tray))
        KillTimer(window, kRetry);
    else if (!SetTimer(window, kRetry, 1500, nullptr))
        Fail(L"通知アイコンの再登録予約", HRESULT_FROM_WIN32(GetLastError()));
}

void ShowMain()
{
    ShowWindow(window, IsIconic(window) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(window);
    if (controller)
        controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
}

void Layout()
{
    if (!controller) return;
    RECT bounds{};
    GetClientRect(window, &bounds);
    controller->put_Bounds(bounds);
    controller->put_IsVisible(IsWindowVisible(window) && !IsIconic(window));
}

HRESULT ConfigureBrowser()
{
    HRESULT hr = controller->get_CoreWebView2(web.GetAddressOf());
    if (FAILED(hr)) return hr;
    ComPtr<ICoreWebView2Settings> settings;
    hr = web->get_Settings(settings.GetAddressOf());
    if (FAILED(hr)) return hr;
    hr = settings->put_IsStatusBarEnabled(FALSE);
    if (FAILED(hr)) return hr;

    EventRegistrationToken token{};
    hr = web->add_NewWindowRequested(
        Callback<ICoreWebView2NewWindowRequestedEventHandler>(
            [](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
                args->put_Handled(TRUE);
                LPWSTR uri = nullptr;
                if (SUCCEEDED(args->get_Uri(&uri)) && uri && *uri)
                    ShellExecuteW(window, L"open", uri, nullptr, nullptr, SW_SHOWNORMAL);
                CoTaskMemFree(uri);
                return S_OK;
            }).Get(), &token);
    if (FAILED(hr)) return hr;
    Layout();
    return web->Navigate(L"https://mugi.mysacca.ai/");
}

HRESULT ControllerReady(HRESULT result, ICoreWebView2Controller* created)
{
    if (!window || failed) return S_OK;
    if (FAILED(result) || !created) {
        Fail(L"WebView2 コントローラーの作成", FAILED(result) ? result : E_POINTER);
        return S_OK;
    }
    controller = created;
    HRESULT hr = ConfigureBrowser();
    if (FAILED(hr)) Fail(L"WebView2 の設定またはページの読み込み開始", hr);
    else if (GetForegroundWindow() == window)
        controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
    return S_OK;
}

HRESULT EnvironmentReady(HRESULT result, ICoreWebView2Environment* environment)
{
    if (!window || failed) return S_OK;
    if (FAILED(result) || !environment) {
        Fail(L"WebView2 環境の作成", FAILED(result) ? result : E_POINTER);
        return S_OK;
    }
    HRESULT hr = environment->CreateCoreWebView2Controller(window,
        Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
            &ControllerReady).Get());
    if (FAILED(hr)) Fail(L"WebView2 コントローラーの作成開始", hr);
    return S_OK;
}

void StartBrowser()
{
    PWSTR local = nullptr;
    HRESULT hr = SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local);
    if (FAILED(hr)) {
        Fail(L"ローカルアプリデータの取得", hr);
        return;
    }
    std::wstring path = std::wstring(local) + L"\\Mugi\\WebView2";
    CoTaskMemFree(local);
    int status = SHCreateDirectoryExW(nullptr, path.c_str(), nullptr);
    if (status != ERROR_SUCCESS && status != ERROR_ALREADY_EXISTS) {
        Fail(L"ユーザーデータフォルダーの作成", HRESULT_FROM_WIN32(status));
        return;
    }
    hr = CreateCoreWebView2EnvironmentWithOptions(nullptr, path.c_str(), nullptr,
        Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
            &EnvironmentReady).Get());
    if (FAILED(hr)) Fail(L"WebView2 環境の作成開始", hr);
}

void ReportStartupError(const wchar_t* action, LSTATUS status)
{
    wchar_t message[256]{};
    swprintf_s(message, L"自動起動の%sに失敗しました。\nエラーコード: %ld", action, status);
    MessageBoxW(window, message, kTitle, MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
}

LSTATUS SetStartup(bool enable)
{
    if (!enable) {
        const LSTATUS status = RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kStartupValue);
        // Another process may have removed the entry while the menu was open.
        return status == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : status;
    }

    // The Run command limit includes both quotation marks.
    constexpr DWORD maxCommand = 260;
    wchar_t path[maxCommand + 1]{};
    const DWORD length = GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
    if (!length) return GetLastError();
    if (length + 2 > maxCommand) return ERROR_FILENAME_EXCED_RANGE;

    const std::wstring command = std::wstring(L"\"") + path + L"\"";
    return RegSetKeyValueW(HKEY_CURRENT_USER, kRunKey, kStartupValue, REG_SZ,
        command.c_str(), static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
}

void ShowTrayMenu()
{
    POINT point{};
    GetCursorPos(&point);
    DWORD size = 0;
    const LSTATUS status = RegGetValueW(HKEY_CURRENT_USER, kRunKey, kStartupValue,
        RRF_RT_ANY | RRF_NOEXPAND, nullptr, nullptr, &size);
    const bool registered = status == ERROR_SUCCESS;
    const bool readable = registered || status == ERROR_FILE_NOT_FOUND;
    if (!readable) ReportStartupError(L"設定の読み取り", status);

    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, kShowCommand, L"開く");
    const UINT flags = registered ? MF_CHECKED : (readable ? MF_UNCHECKED : MF_GRAYED);
    AppendMenuW(menu, MF_STRING | flags, kStartupCommand, L"起動時に自動起動する");
    pet::AppendItems(menu);
    AppendMenuW(menu, MF_STRING, kLauncherCommand,
                L"ムギランチャ");
    AppendMenuW(menu, MF_STRING, kExitCommand, L"終了");
    SetForegroundWindow(window);
    const int choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
        point.x, point.y, 0, window, nullptr);
    DestroyMenu(menu);
    PostMessageW(window, WM_NULL, 0, 0);
    if (pet::HandleCommand(choice)) return;
    if (choice == kLauncherCommand) { launcher::Toggle(); return; }
    if (choice == kShowCommand) ShowMain();
    if (choice == kStartupCommand && readable) {
        const LSTATUS result = SetStartup(!registered);
        if (result != ERROR_SUCCESS)
            ReportStartupError(registered ? L"登録解除" : L"登録", result);
    }
    if (choice == kExitCommand) DestroyWindow(window);
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == taskbarCreated && window) {
        RegisterTray();
        return 0;
    }
    switch (msg) {
    case kTray:
        if (failed) return 0;
        if (lp == WM_LBUTTONUP) {
            if (IsWindowVisible(hwnd) && !IsIconic(hwnd)) ShowWindow(hwnd, SW_HIDE);
            else ShowMain();
        } else if (lp == WM_RBUTTONUP) {
            ShowTrayMenu();
        }
        return 0;
    case WM_TIMER:
        if (wp == kRetry) RegisterTray();
        return 0;
    case kSavingMsg:
        savingMode = wp != 0;
        tray.hIcon = (savingMode && iconSaving) ? iconSaving : iconNormal;
        Shell_NotifyIconW(NIM_MODIFY, &tray);
        return 0;
    case kOpen:
        if (!failed) ShowMain();
        return 0;
    case WM_CLOSE:
        ShowWindow(hwnd, SW_HIDE);
        return 0;
    case WM_SHOWWINDOW:
        if (controller) controller->put_IsVisible(wp && !IsIconic(hwnd));
        break;
    case WM_SIZE:
        Layout();
        return 0;
    case WM_MOVE:
        if (controller) controller->NotifyParentWindowPositionChanged();
        break;
    case WM_SETFOCUS:
        if (controller) controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
        return 0;
    case kFailed:
        ReportError(reinterpret_cast<const wchar_t*>(wp), static_cast<HRESULT>(lp));
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        pollStop = true;
        if (pollThread.joinable()) pollThread.join();
        if (iconSaving) { DestroyIcon(iconSaving); iconSaving = nullptr; }
        pet::Shutdown();
        launcher::Shutdown();
        mugi_cursor::Shutdown();
        window = nullptr;
        KillTimer(hwnd, kRetry);
        Shell_NotifyIconW(NIM_DELETE, &tray);
        if (controller) controller->Close();
        web.Reset();
        controller.Reset();
        PostQuitMessage(failed ? 1 : 0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int Run(HINSTANCE instance)
{
    taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    if (!taskbarCreated) {
        ReportError(L"TaskbarCreated の登録", HRESULT_FROM_WIN32(GetLastError()));
        return 1;
    }
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = instance;
    wc.lpfnWndProc = WindowProc;
    wc.lpszClassName = kClass;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(kIcon));
    if (!wc.hIcon) {
        ReportError(L"アイコンの読み込み", HRESULT_FROM_WIN32(GetLastError()));
        return 1;
    }
    wc.hIconSm = wc.hIcon;
    wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    if (!RegisterClassExW(&wc)) {
        ReportError(L"ウィンドウの登録", HRESULT_FROM_WIN32(GetLastError()));
        return 1;
    }
    window = CreateWindowExW(0, kClass, kTitle, WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, 1280, 860, nullptr, nullptr, instance, nullptr);
    if (!window) {
        ReportError(L"ウィンドウの作成", HRESULT_FROM_WIN32(GetLastError()));
        return 1;
    }
    tray.cbSize = sizeof(tray);
    tray.hWnd = window;
    tray.uID = kIcon;
    tray.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    tray.uCallbackMessage = kTray;
    tray.hIcon = wc.hIcon;
    iconNormal = wc.hIcon;
    {
        wchar_t exePath[MAX_PATH]{};
        GetModuleFileNameW(nullptr, exePath, ARRAYSIZE(exePath));
        std::wstring iconPath = exePath;
        const size_t slash = iconPath.find_last_of(L'\\');
        if (slash != std::wstring::npos) {
            iconPath = iconPath.substr(0, slash + 1) + L"mugi-vermillion.ico";
            iconSaving = static_cast<HICON>(LoadImageW(nullptr, iconPath.c_str(),
                IMAGE_ICON, 32, 32, LR_LOADFROMFILE));
        }
    }
    wcscpy_s(tray.szTip, kTitle);
    RegisterTray();
    mugi_cursor::Startup();
    pet::Initialize(instance);
    launcher::Initialize(instance);
    pollThread = std::thread(SavingPollLoop);
    StartBrowser();

    MSG msg{};
    for (;;) {
        const BOOL status = GetMessageW(&msg, nullptr, 0, 0);
        if (status == 0) {
            mugi_cursor::Shutdown();
            return static_cast<int>(msg.wParam);
        }
        if (status == -1) {
            DestroyWindow(window);
            return 1;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

void ActivateExisting()
{
    // The first process may still be registering its window class.
    for (int attempt = 0; attempt < 100; ++attempt) {
        if (HWND existing = FindWindowW(kClass, nullptr)) {
            DWORD pid = 0;
            GetWindowThreadProcessId(existing, &pid);
            if (pid) AllowSetForegroundWindow(pid);
            if (PostMessageW(existing, kOpen, 0, 0)) return;
        }
        Sleep(50);
    }
}
} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int)
{
    // Desktop context menu entries run "mugi.exe --tile <label>":
    // execute that one tile and exit, without touching the resident
    // instance (no mutex, no window).
    int argc = 0;
    PWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv && argc >= 3 && wcscmp(argv[1], L"--tile") == 0) {
        const std::wstring label = argv[2];
        LocalFree(argv);
        const HRESULT chr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        const bool ok = launcher::ExecuteStandalone(label);
        if (SUCCEEDED(chr)) CoUninitialize();
        return ok ? 0 : 1;
    }
    if (argv) LocalFree(argv);
    HANDLE mutex = CreateMutexW(nullptr, FALSE, kMutex);
    const DWORD error = GetLastError();
    if (!mutex) {
        ReportError(L"多重起動防止用ミューテックスの作成", HRESULT_FROM_WIN32(error));
        return 1;
    }
    if (error == ERROR_ALREADY_EXISTS) {
        ActivateExisting();
        CloseHandle(mutex);
        return 0;
    }
    const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    int result = 1;
    if (SUCCEEDED(hr)) {
        result = Run(instance);
        CoUninitialize();
    } else {
        ReportError(L"COM の初期化", hr);
    }
    CloseHandle(mutex);
    return result;
}
