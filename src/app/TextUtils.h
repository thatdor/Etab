#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace etab {

std::string WideToUtf8(std::wstring_view wide);
std::wstring Utf8ToWide(std::string_view utf8);
std::filesystem::path GetCurrentModulePath();
std::wstring ResolveLongPath(std::wstring_view path);

}  // namespace etab
