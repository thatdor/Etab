#include "shell/FileOps.h"

#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wil/com.h>

#include <filesystem>

namespace etab {

bool AreOnSameVolume(std::wstring_view pathA, std::wstring_view pathB) {
    if (pathA.empty() || pathB.empty()) {
        return false;
    }
    std::wstring a(pathA);
    std::wstring b(pathB);
    wchar_t volA[MAX_PATH]{};
    wchar_t volB[MAX_PATH]{};
    if (!GetVolumePathNameW(a.c_str(), volA, MAX_PATH) ||
        !GetVolumePathNameW(b.c_str(), volB, MAX_PATH)) {
        return false;
    }
    return _wcsicmp(volA, volB) == 0;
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

    size_t queuedCount = 0;
    for (const auto& src : sourcePaths) {
        if (src.empty()) {
            continue;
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
