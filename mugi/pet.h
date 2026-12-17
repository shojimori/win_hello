#pragma once
#include <windows.h>

namespace pet {
void Initialize(HINSTANCE instance);
void Shutdown();
void AppendItems(HMENU menu);
bool HandleCommand(int command);
}
