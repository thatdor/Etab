#include "integration/ExplorerIntegration.h"

#include <windows.h>
#include <shlobj.h>

#include <cwctype>
#include <string_view>

namespace etab {
namespace {

constexpr wchar_t kFolderOpenSubkey[] = L"Software\\Classes\\Folder\\shell\\open";
constexpr wchar_t kFolderCmdSubkey[] = L"Software\\Classes\\Folder\\shell\\open\\command";
constexpr wchar_t kDriveOpenSubkey[] = L"Software\\Classes\\Drive\\shell\\open";
constexpr wchar_t kDriveCmdSubkey[] = L"Software\\Classes\\Drive\\shell\\open\\command";
constexpr wchar_t kRunSubkey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValueName[] = L"Etab";

bool ContainsInsensitive(std::wstring_view haystack, std::wstring_view needle) {
    if (needle.empty() || haystack.size() < needle.size()) {
        return false;
    }
    for (size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
        bool match = true;
        for (size_t j = 0; j < needle.size(); ++j) {
            if (std::towlower(haystack[i + j]) != std::towlower(needle[j])) {
                match = false;
                break;
            }
        }
        if (match) {
            return true;
        }
    }
    return false;
}

std::wstring StripOuterQuotes(std::wstring s) {
    while (!s.empty() && (s.front() == L' ' || s.front() == L'\t')) s.erase(s.begin());
    while (!s.empty() && (s.back() == L' ' || s.back() == L'\t')) s.pop_back();
    if (s.size() >= 2 && s.front() == L'"' && s.back() == L'"') {
        s = s.substr(1, s.size() - 2);
    }
    return s;
}

bool QueryRegStringValue(const wchar_t* subkey, const wchar_t* valueName, std::wstring* out) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, subkey, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    wchar_t buf[2048]{};
    DWORD bytes = sizeof(buf);
    DWORD type = 0;
    const LONG rc = RegQueryValueExW(hKey, valueName, nullptr, &type, reinterpret_cast<BYTE*>(buf), &bytes);
    RegCloseKey(hKey);
    if (rc != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) {
        return false;
    }
    if (out) {
        *out = buf;
    }
    return true;
}

bool WriteOpenCommandKey(const wchar_t* subkey, const std::wstring& commandLine) {
    HKEY hKey = nullptr;
    LONG rc = RegCreateKeyExW(
        HKEY_CURRENT_USER,
        subkey,
        0,
        nullptr,
        REG_OPTION_NON_VOLATILE,
        KEY_SET_VALUE,
        nullptr,
        &hKey,
        nullptr);
    if (rc != ERROR_SUCCESS || !hKey) {
        return false;
    }

    const DWORD cmdBytes = static_cast<DWORD>((commandLine.size() + 1) * sizeof(wchar_t));
    LONG rc1 = RegSetValueExW(
        hKey,
        nullptr,
        0,
        REG_SZ,
        reinterpret_cast<const BYTE*>(commandLine.c_str()),
        cmdBytes);

    const wchar_t emptyStr[] = L"";
    LONG rc2 = RegSetValueExW(
        hKey,
        L"DelegateExecute",
        0,
        REG_SZ,
        reinterpret_cast<const BYTE*>(emptyStr),
        sizeof(emptyStr));

    RegCloseKey(hKey);
    return rc1 == ERROR_SUCCESS && rc2 == ERROR_SUCCESS;
}

bool DeleteOpenTreeIfOwnedByEtab(const wchar_t* openSubkey, const wchar_t* cmdSubkey) {
    std::wstring cmdVal;
    if (QueryRegStringValue(cmdSubkey, nullptr, &cmdVal) && !cmdVal.empty()) {
        if (!ContainsInsensitive(cmdVal, L"etab.exe")) {
            // Leave third-party shell handler untouched.
            return false;
        }
    }
    const LONG rc = RegDeleteTreeW(HKEY_CURRENT_USER, openSubkey);
    return rc == ERROR_SUCCESS || rc == ERROR_FILE_NOT_FOUND || rc == ERROR_PATH_NOT_FOUND;
}

}  // namespace

bool IsDefaultFolderTakeoverEnabled(const std::wstring& expectedExePath) {
    std::wstring folderCmd;
    std::wstring driveCmd;
    if (!QueryRegStringValue(kFolderCmdSubkey, nullptr, &folderCmd) ||
        !QueryRegStringValue(kDriveCmdSubkey, nullptr, &driveCmd)) {
        return false;
    }
    const std::wstring_view needle = expectedExePath.empty()
                                         ? std::wstring_view(L"etab.exe")
                                         : std::wstring_view(expectedExePath);
    return ContainsInsensitive(folderCmd, needle) && ContainsInsensitive(driveCmd, needle);
}

bool EnableDefaultFolderTakeover(const std::wstring& exePath) {
    if (exePath.empty()) {
        return false;
    }
    const std::wstring cmdLine = L"\"" + exePath + L"\" \"%1\"";
    const bool ok = WriteOpenCommandKey(kFolderCmdSubkey, cmdLine) &&
                    WriteOpenCommandKey(kDriveCmdSubkey, cmdLine);
    if (ok) {
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    }
    return ok;
}

bool DisableDefaultFolderTakeover() {
    const bool ok1 = DeleteOpenTreeIfOwnedByEtab(kFolderOpenSubkey, kFolderCmdSubkey);
    const bool ok2 = DeleteOpenTreeIfOwnedByEtab(kDriveOpenSubkey, kDriveCmdSubkey);
    if (ok1 || ok2) {
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    }
    return ok1 && ok2;
}

bool IsStartWithWindowsEnabled(const std::wstring& expectedExePath) {
    std::wstring val;
    if (!QueryRegStringValue(kRunSubkey, kRunValueName, &val) || val.empty()) {
        return false;
    }
    if (expectedExePath.empty()) {
        return true;
    }
    return _wcsicmp(StripOuterQuotes(val).c_str(), StripOuterQuotes(expectedExePath).c_str()) == 0;
}

bool EnableStartWithWindows(const std::wstring& exePath) {
    if (exePath.empty()) {
        return false;
    }
    HKEY hKey = nullptr;
    LONG rc = RegCreateKeyExW(
        HKEY_CURRENT_USER,
        kRunSubkey,
        0,
        nullptr,
        REG_OPTION_NON_VOLATILE,
        KEY_SET_VALUE,
        nullptr,
        &hKey,
        nullptr);
    if (rc != ERROR_SUCCESS || !hKey) {
        return false;
    }
    const std::wstring value = L"\"" + exePath + L"\"";
    const DWORD bytes = static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t));
    LONG rcSet = RegSetValueExW(hKey, kRunValueName, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()), bytes);
    RegCloseKey(hKey);
    return rcSet == ERROR_SUCCESS;
}

bool DisableStartWithWindows() {
    HKEY hKey = nullptr;
    LONG rc = RegOpenKeyExW(HKEY_CURRENT_USER, kRunSubkey, 0, KEY_SET_VALUE, &hKey);
    if (rc == ERROR_FILE_NOT_FOUND || rc == ERROR_PATH_NOT_FOUND) {
        return true;
    }
    if (rc != ERROR_SUCCESS || !hKey) {
        return false;
    }
    LONG rcDel = RegDeleteValueW(hKey, kRunValueName);
    RegCloseKey(hKey);
    return rcDel == ERROR_SUCCESS || rcDel == ERROR_FILE_NOT_FOUND;
}

}  // namespace etab
