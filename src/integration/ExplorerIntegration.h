#pragma once

#include <string>

namespace etab {

bool IsDefaultFolderTakeoverEnabled();
bool EnableDefaultFolderTakeover(const std::wstring& exePath);
bool DisableDefaultFolderTakeover();

bool IsStartWithWindowsEnabled();
bool EnableStartWithWindows(const std::wstring& exePath);
bool DisableStartWithWindows();

}  // namespace etab
