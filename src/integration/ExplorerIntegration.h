#pragma once

#include <string>

namespace etab {

bool IsDefaultFolderTakeoverEnabled(const std::wstring& expectedExePath = {});
bool EnableDefaultFolderTakeover(const std::wstring& exePath);
bool DisableDefaultFolderTakeover();

bool IsStartWithWindowsEnabled(const std::wstring& expectedExePath = {});
bool EnableStartWithWindows(const std::wstring& exePath);
bool DisableStartWithWindows();

}  // namespace etab
