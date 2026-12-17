#include <windows.h>
#include <shellapi.h>

#pragma comment(lib, "Shell32.lib")

namespace
{
constexpr UINT TrayMessage = WM_APP + 1;
constexpr UINT TrayId = 1;
constexpr UINT OpenCommand = 100;
constexpr UINT ExitCommand = 101;
constexpr UINT_PTR RetryTimer = 1;
const UINT TaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

NOTIFYICONDATAW TrayData(HWND window)
{
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = window;
    data.uID = TrayId;
    return data;
}

bool EnsureTrayIcon(HWND window)
{
    auto data = TrayData(window);
    data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    data.uCallbackMessage = TrayMessage;
    data.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101));
    lstrcpyW(data.szTip, L"win_hello");
    return data.hIcon && (Shell_NotifyIconW(NIM_ADD, &data) ||
                          Shell_NotifyIconW(NIM_MODIFY, &data));
}

void RemoveTrayIcon(HWND window)
{
    KillTimer(window, RetryTimer);
    auto data = TrayData(window);
    Shell_NotifyIconW(NIM_DELETE, &data);
}

void OpenWindow(HWND window)
{
    ShowWindow(window, IsIconic(window) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(window);
}

void ShowTrayMenu(HWND window)
{
    POINT cursor{};
    if (!GetCursorPos(&cursor))
        return;

    HMENU menu = CreatePopupMenu();
    if (!menu)
        return;

    AppendMenuW(menu, MF_STRING, OpenCommand, L"開く");
    AppendMenuW(menu, MF_STRING, ExitCommand, L"終了");
    SetForegroundWindow(window);
    const UINT command = TrackPopupMenu(
        menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
        cursor.x, cursor.y, 0, window, nullptr);
    PostMessageW(window, WM_NULL, 0, 0);
    DestroyMenu(menu);

    if (command == OpenCommand)
        OpenWindow(window);
    else if (command == ExitCommand)
        DestroyWindow(window);
}
}

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    // Explorer may still be starting when it broadcasts TaskbarCreated.
    if ((TaskbarCreated && message == TaskbarCreated) ||
        (message == WM_TIMER && wParam == RetryTimer))
    {
        if (EnsureTrayIcon(window))
            KillTimer(window, RetryTimer);
        else if (message != WM_TIMER)
            SetTimer(window, RetryTimer, 1000, nullptr);
        return 0;
    }

    switch (message)
    {
    case TrayMessage:
        if (wParam != TrayId)
            return 0;
        if (lParam == WM_LBUTTONUP)
        {
            if (IsWindowVisible(window) && !IsIconic(window))
                ShowWindow(window, SW_HIDE);
            else
                OpenWindow(window);
        }
        else if (lParam == WM_RBUTTONUP)
            ShowTrayMenu(window);
        return 0;
    case WM_CLOSE:
        ShowWindow(window, SW_HIDE);
        return 0;
    case WM_ENDSESSION:
        if (wParam)
            RemoveTrayIcon(window);
        return 0;
    case WM_PAINT:
    {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        RECT client{};
        GetClientRect(window, &client);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
        DrawTextW(dc, L"Hello, Windows!", -1, &client,
                  DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        EndPaint(window, &paint);
        return 0;
    }
    case WM_DESTROY:
        RemoveTrayIcon(window);
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(window, message, wParam, lParam);
}

int WINAPI WinMain(HINSTANCE instance, HINSTANCE, LPSTR, int)
{
    WNDCLASSW wc{};
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    wc.lpszClassName = L"WinHelloWindow";
    if (!RegisterClassW(&wc))
        return 1;

    HWND window = CreateWindowExW(
        0, wc.lpszClassName, L"win_hello", WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, 640, 400,
        nullptr, nullptr, instance, nullptr);
    if (!window)
        return 1;

    if (!EnsureTrayIcon(window))
    {
        DestroyWindow(window);
        MessageBoxW(nullptr, L"通知領域にアイコンを登録できませんでした。",
                    L"win_hello", MB_OK | MB_ICONERROR);
        return 1;
    }

    MSG msg{};
    BOOL result;
    while ((result = GetMessageW(&msg, nullptr, 0, 0)) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    // Also clean up if the message loop ends before WM_DESTROY.
    if (IsWindow(window))
        DestroyWindow(window);
    return result == -1 ? 1 : static_cast<int>(msg.wParam);
}
