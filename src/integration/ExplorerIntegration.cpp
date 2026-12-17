#include "integration/ExplorerIntegration.h"

#include <windows.h>

namespace etab {
namespace {

constexpr wchar_t kFolderOpenSubkey[] = L"Software\\Classes\\Folder\\shell\\open";
constexpr wchar_t kFolderCmdSubkey[] = L"Software\\Classes\\Folder\\shell\\open\\command";
constexpr wchar_t kDriveOpenSubkey[] = L"Software\\Classes\\Drive\\shell\\open";
constexpr wchar_t kDriveCmdSubkey[] = L"Software\\Classes\\Drive\\shell\\open\\command";
constexpr wchar_t kRunSubkey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValueName[] = L"Etab";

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

bool DeleteOpenTree(const wchar_t* subkey) {
    LONG rc = RegDeleteTreeW(HKEY_CURRENT_USER, subkey);
    return rc == ERROR_SUCCESS || rc == ERROR_FILE_NOT_FOUND || rc == ERROR_PATH_NOT_FOUND;
}

}  // namespace

bool IsDefaultFolderTakeoverEnabled() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kFolderCmdSubkey, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS) {
        return false;
    }

    wchar_t buf[1024]{};
    DWORD bytes = sizeof(buf);
    DWORD type = 0;
    LONG rc = RegQueryValueExW(hKey, nullptr, nullptr, &type, reinterpret_cast<BYTE*>(buf), &bytes);
    RegCloseKey(hKey);

    if (rc != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) {
        return false;
    }
    return wcsstr(buf, L"Etab.exe") != nullptr || wcsstr(buf, L"etab.exe") != nullptr;
}

bool EnableDefaultFolderTakeover(const std::wstring& exePath) {
    if (exePath.empty()) {
        return false;
    }
    const std::wstring cmdLine = L"\"" + exePath + L"\" \"%1\"";
    return WriteOpenCommandKey(kFolderCmdSubkey, cmdLine) &&
           WriteOpenCommandKey(kDriveCmdSubkey, cmdLine);
}

bool DisableDefaultFolderTakeover() {
    const bool ok1 = DeleteOpenTree(kFolderOpenSubkey);
    const bool ok2 = DeleteOpenTree(kDriveOpenSubkey);
    return ok1 && ok2;
}

bool IsStartWithWindowsEnabled() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunSubkey, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS) {
        return false;
    }

    wchar_t buf[1024]{};
    DWORD bytes = sizeof(buf);
    DWORD type = 0;
    LONG rc = RegQueryValueExW(hKey, kRunValueName, nullptr, &type, reinterpret_cast<BYTE*>(buf), &bytes);
    RegCloseKey(hKey);

    if (rc != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) {
        return false;
    }
    return buf[0] != L'\0';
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
