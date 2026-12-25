#include "app/TextUtils.h"

#include <windows.h>

namespace etab {

std::string WideToUtf8(std::wstring_view wide) {
    if (wide.empty()) {
        return {};
    }
    const int len = WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) {
        return {};
    }
    std::string utf8(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), utf8.data(), len, nullptr, nullptr);
    return utf8;
}

std::wstring Utf8ToWide(std::string_view utf8) {
    if (utf8.empty()) {
        return {};
    }
    const int len = MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (len <= 0) {
        return {};
    }
    std::wstring wide(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), len);
    return wide;
}

std::filesystem::path GetCurrentModulePath() {
    size_t cap = 512;
    while (cap <= 32768) {
        std::wstring buf(cap, L'\0');
        SetLastError(ERROR_SUCCESS);
        const DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) {
            break;
        }
        if (len < buf.size() - 1 && GetLastError() != ERROR_INSUFFICIENT_BUFFER) {
            buf.resize(len);
            return std::filesystem::path(std::move(buf));
        }
        cap *= 2;
    }
    return {};
}

std::wstring ResolveLongPath(std::wstring_view path) {
    std::wstring s(path);
    if (s.empty() || s.find(L'~') == std::wstring::npos) {
        return s;
    }
    const DWORD needed = GetLongPathNameW(s.c_str(), nullptr, 0);
    if (needed > 1) {
        std::wstring out(needed, L'\0');
        const DWORD written = GetLongPathNameW(s.c_str(), out.data(), needed);
        if (written > 0 && written < needed) {
            out.resize(written);
            return out;
        }
    }
    return s;
}

}  // namespace etab
