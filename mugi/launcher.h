#pragma once
#include <windows.h>
#include <string>

namespace launcher {
void Initialize(HINSTANCE instance);
void Shutdown();
void Toggle();
void ToggleAt(POINT pt);
bool ExecuteStandalone(const std::wstring& label);
}
