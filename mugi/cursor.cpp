#include "cursor.h"
#ifndef OEMRESOURCE
#define OEMRESOURCE
#endif
#include <windows.h>
#include <string>

namespace mugi_cursor {
namespace {
constexpr wchar_t key[] = L"Software\\Mugi\\CursorPet";
constexpr wchar_t flag[] = L"RestorePending";
// OCR_NORMAL can be hidden by a precompiled windows.h without OEMRESOURCE.
constexpr DWORD normal = 32512;

bool reloadScheme() noexcept {
    return SystemParametersInfoW(SPI_SETCURSORS, 0, nullptr, 0) != FALSE;
}

bool installCopy(HCURSOR source) noexcept {
    HCURSOR copy = source ? CopyCursor(source) : nullptr;
    return copy && SetSystemCursor(copy, normal);
}

HCURSOR loadCursorFile(const wchar_t* name) {
    std::wstring path(32768, L'\0');
    DWORD n = GetModuleFileNameW(nullptr, &path[0], static_cast<DWORD>(path.size()));
    if (!n || n >= path.size()) return nullptr;
    path.resize(n);
    auto slash = path.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return nullptr;
    path.resize(slash + 1);
    path += L"assets\\";
    path += name ? name : L"cat_teaser.cur";
    return static_cast<HCURSOR>(LoadImageW(nullptr, path.c_str(), IMAGE_CURSOR,
        GetSystemMetrics(SM_CXCURSOR), GetSystemMetrics(SM_CYCURSOR), LR_LOADFROMFILE));
}

struct State {
    HKEY registry = nullptr;
    HCURSOR original = nullptr;
    bool ready = false;
    bool active = false;

    bool clearFlag() noexcept {
        LONG result = RegDeleteValueW(registry, flag);
        return result == ERROR_SUCCESS || result == ERROR_FILE_NOT_FOUND;
    }

    bool startup() noexcept {
        if (ready) return true;
        if (!registry && RegCreateKeyExW(HKEY_CURRENT_USER, key, 0, nullptr,
            REG_OPTION_NON_VOLATILE, KEY_QUERY_VALUE | KEY_SET_VALUE, nullptr,
            &registry, nullptr) != ERROR_SUCCESS) return false;

        LONG status = RegQueryValueExW(registry, flag, nullptr, nullptr, nullptr, nullptr);
        if (status == ERROR_SUCCESS) {
            if (!reloadScheme() || !clearFlag()) return false;
        } else if (status != ERROR_FILE_NOT_FOUND) {
            return false;
        }
        ready = true;
        return true;
    }

    bool restore() noexcept {
        active = false;
        if (!original) return true;
        if (!installCopy(original) && !reloadScheme()) return false;
        DestroyCursor(original);
        original = nullptr;
        // If deletion fails, retry recovery before allowing another swap.
        ready = clearFlag();
        return ready;
    }

    bool enable(const wchar_t* name) {
        if (active) return true;
        if (!restore() || !startup()) return false;
        HCURSOR custom = loadCursorFile(name);
        if (!custom) return false;
        HCURSOR arrow = LoadCursor(nullptr, IDC_ARROW);
        HCURSOR saved = arrow ? CopyCursor(arrow) : nullptr;
        const DWORD one = 1;
        if (saved && RegSetValueExW(registry, flag, 0, REG_DWORD,
                reinterpret_cast<const BYTE*>(&one), sizeof(one)) == ERROR_SUCCESS) {
            original = saved;
            active = installCopy(custom);
            if (!active) restore();
        } else if (saved) {
            DestroyCursor(saved);
        }
        DestroyCursor(custom);
        return active;
    }

    ~State() {
        restore();
        if (original) DestroyCursor(original);
        if (registry) RegCloseKey(registry);
    }
};

State& state() noexcept {
    static State instance;
    return instance;
}
}

bool Startup() noexcept { return state().startup(); }

bool Shutdown() noexcept {
    return state().restore() && Startup();
}

bool SetEnabled(bool enabled, const wchar_t* cursorFile) noexcept {
    if (!enabled) return Shutdown();
    try {
        return state().enable(cursorFile);
    } catch (...) { // Path allocation failed before changing the system cursor.
        return false;
    }
}
}
