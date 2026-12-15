#pragma once

#include <string>

namespace etab {

bool IsDefaultFolderTakeoverEnabled();
bool EnableDefaultFolderTakeover(const std::wstring& exePath);
bool DisableDefaultFolderTakeover();

}  // namespace etab
