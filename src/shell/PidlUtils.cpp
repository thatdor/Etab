#include "shell/PidlUtils.h"

#include <shellapi.h>

#include <vector>

namespace etab {

UniquePidl ClonePidl(PCIDLIST_ABSOLUTE pidl) {
    if (!pidl) {
        return nullptr;
    }
    return UniquePidl(ILCloneFull(pidl));
}

UniquePidl ParsePathToPidl(std::wstring_view path) {
    if (path.empty()) {
        return nullptr;
    }

    std::wstring raw(path);
    DWORD needed = ExpandEnvironmentStringsW(raw.c_str(), nullptr, 0);
    std::wstring expanded;
    if (needed > 0) {
        expanded.resize(needed);
        DWORD written = ExpandEnvironmentStringsW(raw.c_str(), expanded.data(), needed);
        if (written > 0 && written <= needed) {
            expanded.resize(written - 1);
        } else {
            expanded = raw;
        }
    } else {
        expanded = raw;
    }

    // Trim surrounding quotes/whitespace if user pasted a quoted path.
    while (!expanded.empty() && (expanded.front() == L' ' || expanded.front() == L'\t')) {
        expanded.erase(expanded.begin());
    }
    while (!expanded.empty() && (expanded.back() == L' ' || expanded.back() == L'\t')) {
        expanded.pop_back();
    }
    if (expanded.size() >= 2 && expanded.front() == L'"' && expanded.back() == L'"') {
        expanded = expanded.substr(1, expanded.size() - 2);
    }
    if (expanded.empty()) {
        return nullptr;
    }

    PIDLIST_ABSOLUTE rawPidl = nullptr;
    SFGAOF sfgaoOut = 0;
    HRESULT hr = SHParseDisplayName(expanded.c_str(), nullptr, &rawPidl, 0, &sfgaoOut);
    if (FAILED(hr) || !rawPidl) {
        return nullptr;
    }
    return UniquePidl(reinterpret_cast<PIDLIST_ABSOLUTE>(rawPidl));
}

UniquePidl GetKnownFolderPidl(REFKNOWNFOLDERID rfid) {
    PIDLIST_ABSOLUTE rawPidl = nullptr;
    HRESULT hr = SHGetKnownFolderIDList(rfid, KF_FLAG_DEFAULT, nullptr, &rawPidl);
    if (FAILED(hr) || !rawPidl) {
        return nullptr;
    }
    return UniquePidl(reinterpret_cast<PIDLIST_ABSOLUTE>(rawPidl));
}

std::wstring GetDisplayNameFromPidl(PCIDLIST_ABSOLUTE pidl, SIGDN sigdn) {
    if (!pidl) {
        return {};
    }
    wil::unique_cotaskmem_string name;
    if (SUCCEEDED(SHGetNameFromIDList(pidl, sigdn, &name)) && name) {
        return std::wstring(name.get());
    }
    return {};
}

std::wstring GetEditablePathFromPidl(PCIDLIST_ABSOLUTE pidl) {
    if (!pidl) {
        return {};
    }
    if (auto fsPath = GetDisplayNameFromPidl(pidl, SIGDN_FILESYSPATH); !fsPath.empty()) {
        return fsPath;
    }
    if (auto parsingPath = GetDisplayNameFromPidl(pidl, SIGDN_DESKTOPABSOLUTEPARSING); !parsingPath.empty()) {
        return parsingPath;
    }
    return GetDisplayNameFromPidl(pidl, SIGDN_NORMALDISPLAY);
}

wil::unique_hicon GetSmallIconFromPidl(PCIDLIST_ABSOLUTE pidl) {
    if (!pidl) {
        return {};
    }
    SHFILEINFOW sfi{};
    if (SHGetFileInfoW(
            reinterpret_cast<LPCWSTR>(pidl),
            0,
            &sfi,
            sizeof(sfi),
            SHGFI_PIDL | SHGFI_ICON | SHGFI_SMALLICON)) {
        return wil::unique_hicon(sfi.hIcon);
    }
    return {};
}

}  // namespace etab
