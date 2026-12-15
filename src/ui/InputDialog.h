#pragma once

#include <windows.h>

#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace etab {

std::optional<std::wstring> ShowTextInputDialog(
    HWND owner,
    std::wstring_view caption,
    std::wstring_view label,
    std::wstring_view initialValue);

std::optional<std::pair<std::wstring, std::wstring>> ShowBookmarkEditDialog(
    HWND owner,
    std::wstring_view caption,
    std::wstring_view initialTitle,
    std::wstring_view initialPath);

}  // namespace etab
