#pragma once

#include <windows.h>

#include <string>
#include <string_view>
#include <vector>

namespace etab {

bool AreOnSameVolume(std::wstring_view pathA, std::wstring_view pathB);
bool TransferFilesToFolder(HWND ownerHwnd,
                           const std::vector<std::wstring>& sourcePaths,
                           const std::wstring& destFolder,
                           bool move,
                           bool silent = false);

}  // namespace etab
