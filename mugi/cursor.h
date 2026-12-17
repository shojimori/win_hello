#pragma once

namespace mugi_cursor {
// Call on the primary instance's UI thread, even when starting with the pet off.
bool Startup() noexcept;
// cursorFile is a file name under the exe-side assets folder
// (L"cat_teaser.cur" or L"bone.cur"); nullptr selects the cat teaser.
bool SetEnabled(bool enabled, const wchar_t* cursorFile = nullptr) noexcept;
// Safe to repeat. A false result means recovery or flag cleanup is pending.
bool Shutdown() noexcept;
}
