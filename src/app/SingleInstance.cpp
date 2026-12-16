#include "app/SingleInstance.h"

#include <shellapi.h>

#include <algorithm>
#include <cwctype>

namespace etab {
namespace {

bool StartsWithInsensitive(std::wstring_view str, std::wstring_view prefix) {
    if (str.size() < prefix.size()) {
        return false;
    }
    for (size_t i = 0; i < prefix.size(); ++i) {
        if (std::towlower(str[i]) != std::towlower(prefix[i])) {
            return false;
        }
    }
    return true;
}

std::wstring TrimQuotes(std::wstring s) {
    while (!s.empty() && (s.front() == L' ' || s.front() == L'\t')) s.erase(s.begin());
    while (!s.empty() && (s.back() == L' ' || s.back() == L'\t')) s.pop_back();
    if (s.size() >= 2 && s.front() == L'"' && s.back() == L'"') {
        s = s.substr(1, s.size() - 2);
    } else if (!s.empty() && s.back() == L'"' && s.front() != L'"') {
        // Handle Windows CommandLineToArgvW \" escaping on trailing backslashes (e.g. "C:\").
        s.pop_back();
    }
    if (s.size() == 2 && s[1] == L':') {
        s.push_back(L'\\');
    }
    return s;
}

}  // namespace

LaunchArguments ParseLaunchArguments(PCWSTR /*cmdLine*/) {
    LaunchArguments out;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) {
        return out;
    }

    for (int i = 1; i < argc; ++i) {
        if (!argv[i] || argv[i][0] == L'\0') {
            continue;
        }
        std::wstring_view arg(argv[i]);
        if (_wcsicmp(argv[i], L"--new-instance") == 0) {
            out.newInstance = true;
            continue;
        }
        if (StartsWithInsensitive(arg, L"/select,")) {
            out.selectMode = true;
            out.path = TrimQuotes(std::wstring(arg.substr(8)));
            continue;
        }
        if (_wcsicmp(argv[i], L"/select") == 0 && i + 1 < argc) {
            out.selectMode = true;
            out.path = TrimQuotes(argv[++i]);
            continue;
        }
        if (out.path.empty()) {
            out.path = TrimQuotes(std::wstring(arg));
        }
    }

    LocalFree(argv);

    if (!out.selectMode && !out.path.empty()) {
        const DWORD attrs = GetFileAttributesW(out.path.c_str());
        if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            out.selectMode = true;
        }
    }
    return out;
}

SingleInstanceGuard::~SingleInstanceGuard() {
    Release();
}

bool SingleInstanceGuard::Acquire() {
    Release();
    DWORD sessionId = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &sessionId);
    const std::wstring mutexName = L"Local\\Etab_SingleInstance_Mutex_" + std::to_wstring(sessionId);

    m_mutex = CreateMutexW(nullptr, FALSE, mutexName.c_str());
    if (!m_mutex) {
        m_isPrimary = true;
        return false;
    }
    m_isPrimary = (GetLastError() != ERROR_ALREADY_EXISTS);
    return true;
}

void SingleInstanceGuard::Release() {
    if (m_mutex) {
        CloseHandle(m_mutex);
        m_mutex = nullptr;
    }
    m_isPrimary = false;
}

}  // namespace etab
