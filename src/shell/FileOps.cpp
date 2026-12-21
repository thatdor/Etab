#include "shell/FileOps.h"

#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wil/com.h>

#include <algorithm>
#include <cwctype>
#include <filesystem>

namespace etab {
namespace {

std::wstring NormalizeFsPathForGuard(std::wstring_view path) {
    std::wstring s(path);
    for (auto& ch : s) {
        if (ch == L'/') ch = L'\\';
        else ch = static_cast<wchar_t>(std::towlower(ch));
    }
    while (s.size() > 3 && s.back() == L'\\') {
        s.pop_back();
    }
    return s;
}

bool TryGetVolumePath(const std::wstring& path, std::wstring* out) {
    size_t cap = std::max<size_t>(MAX_PATH, path.size() + 2);
    while (cap <= 32768) {
        std::wstring buf(cap, L'\0');
        if (GetVolumePathNameW(path.c_str(), buf.data(), static_cast<DWORD>(buf.size()))) {
            buf.resize(wcslen(buf.c_str()));
            *out = std::move(buf);
            return true;
        }
        const DWORD err = GetLastError();
        if (err == ERROR_FILENAME_EXCED_RANGE || err == ERROR_INSUFFICIENT_BUFFER) {
            cap *= 2;
            continue;
        }
        return false;
    }
    return false;
}

}  // namespace

bool AreOnSameVolume(std::wstring_view pathA, std::wstring_view pathB) {
    if (pathA.empty() || pathB.empty()) {
        return false;
    }
    std::wstring volA;
    std::wstring volB;
    if (!TryGetVolumePath(std::wstring(pathA), &volA) ||
        !TryGetVolumePath(std::wstring(pathB), &volB)) {
        return false;
    }
    return _wcsicmp(volA.c_str(), volB.c_str()) == 0;
}

bool TransferFilesToFolder(HWND ownerHwnd,
                           const std::vector<std::wstring>& sourcePaths,
                           const std::wstring& destFolder,
                           bool move,
                           bool silent) {
    if (sourcePaths.empty() || destFolder.empty()) {
        return false;
    }

    std::error_code ec;
    if (!std::filesystem::exists(destFolder, ec) || !std::filesystem::is_directory(destFolder, ec)) {
        return false;
    }

    wil::com_ptr<IShellItem> destItem;
    if (FAILED(SHCreateItemFromParsingName(destFolder.c_str(), nullptr, IID_PPV_ARGS(&destItem))) ||
        !destItem) {
        return false;
    }

    wil::com_ptr<IFileOperation> fileOp;
    if (FAILED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&fileOp))) ||
        !fileOp) {
        return false;
    }

    DWORD flags = FOF_ALLOWUNDO | FOFX_NOCOPYHOOKS;
    if (silent) {
        flags |= FOF_SILENT | FOF_NOCONFIRMATION | FOF_NOERRORUI;
    }
    fileOp->SetOperationFlags(flags);
    if (ownerHwnd && IsWindow(ownerHwnd)) {
        fileOp->SetOwnerWindow(ownerHwnd);
    }

    const std::wstring destNorm = NormalizeFsPathForGuard(destFolder);
    size_t queuedCount = 0;
    for (const auto& src : sourcePaths) {
        if (src.empty()) {
            continue;
        }
        if (move) {
            const std::wstring srcNorm = NormalizeFsPathForGuard(src);
            if (!srcNorm.empty() &&
                (destNorm == srcNorm ||
                 (destNorm.size() > srcNorm.size() &&
                  destNorm.compare(0, srcNorm.size(), srcNorm) == 0 &&
                  destNorm[srcNorm.size()] == L'\\'))) {
                continue;
            }
        }
        wil::com_ptr<IShellItem> srcItem;
        if (FAILED(SHCreateItemFromParsingName(src.c_str(), nullptr, IID_PPV_ARGS(&srcItem))) || !srcItem) {
            continue;
        }
        const HRESULT hr = move
                               ? fileOp->MoveItem(srcItem.get(), destItem.get(), nullptr, nullptr)
                               : fileOp->CopyItem(srcItem.get(), destItem.get(), nullptr, nullptr);
        if (SUCCEEDED(hr)) {
            ++queuedCount;
        }
    }

    if (queuedCount == 0) {
        return false;
    }

    const HRESULT opHr = fileOp->PerformOperations();
    BOOL aborted = FALSE;
    fileOp->GetAnyOperationsAborted(&aborted);
    return SUCCEEDED(opHr) && !aborted;
}

}  // namespace etab
