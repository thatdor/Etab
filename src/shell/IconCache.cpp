#include "shell/IconCache.h"

#include <objbase.h>
#include <shellapi.h>

#include <cwctype>

namespace etab {

IconCache::~IconCache() {
    Shutdown();
}

std::wstring IconCache::NormalizeKey(const std::wstring& path) {
    std::wstring key = path;
    for (auto& ch : key) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    while (key.size() > 3 && key.back() == L'\\') {
        key.pop_back();
    }
    return key;
}

HICON IconCache::GetFolderIcon() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_defaultFolderIcon) {
        SHFILEINFOW sfi{};
        if (SHGetFileInfoW(
                L"folder",
                FILE_ATTRIBUTE_DIRECTORY,
                &sfi,
                sizeof(sfi),
                SHGFI_USEFILEATTRIBUTES | SHGFI_ICON | SHGFI_SMALLICON)) {
            m_defaultFolderIcon = sfi.hIcon;
        }
    }
    return m_defaultFolderIcon;
}

void IconCache::EnsureWorkerStarted() {
    if (m_workerStarted || m_stopping) {
        return;
    }
    m_workerStarted = true;
    m_worker = std::thread([this]() { WorkerLoop(); });
}

HICON IconCache::GetIconOrRequest(const std::wstring& path, HWND notifyHwnd, UINT notifyMsg) {
    if (path.empty()) {
        return GetFolderIcon();
    }

    const std::wstring key = NormalizeKey(path);
    HICON fallback = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (auto it = m_cache.find(key); it != m_cache.end() && it->second) {
            return it->second;
        }

        if (!m_defaultFolderIcon) {
            SHFILEINFOW sfi{};
            if (SHGetFileInfoW(
                    L"folder",
                    FILE_ATTRIBUTE_DIRECTORY,
                    &sfi,
                    sizeof(sfi),
                    SHGFI_USEFILEATTRIBUTES | SHGFI_ICON | SHGFI_SMALLICON)) {
                m_defaultFolderIcon = sfi.hIcon;
            }
        }
        fallback = m_defaultFolderIcon;

        if (!m_stopping && m_pendingKeys.find(key) == m_pendingKeys.end()) {
            m_pendingKeys.insert(key);
            m_queue.push_back(PendingRequest{
                .key = key,
                .path = path,
                .notifyHwnd = notifyHwnd,
                .notifyMsg = notifyMsg,
            });
            EnsureWorkerStarted();
            m_cv.notify_one();
        }
    }

    return fallback;
}

void IconCache::WorkerLoop() {
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    for (;;) {
        PendingRequest req;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_cv.wait(lock, [this]() { return m_stopping || !m_queue.empty(); });
            if (m_stopping && m_queue.empty()) {
                break;
            }
            req = std::move(m_queue.front());
            m_queue.pop_front();
        }

        SHFILEINFOW sfi{};
        DWORD_PTR ok = SHGetFileInfoW(
            req.path.c_str(),
            0,
            &sfi,
            sizeof(sfi),
            SHGFI_ICON | SHGFI_SMALLICON);
        if (!ok || !sfi.hIcon) {
            SHGetFileInfoW(
                L"folder",
                FILE_ATTRIBUTE_DIRECTORY,
                &sfi,
                sizeof(sfi),
                SHGFI_USEFILEATTRIBUTES | SHGFI_ICON | SHGFI_SMALLICON);
        }

        bool stored = false;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_pendingKeys.erase(req.key);
            if (!m_stopping && sfi.hIcon) {
                auto [it, inserted] = m_cache.emplace(req.key, sfi.hIcon);
                if (!inserted) {
                    DestroyIcon(sfi.hIcon);
                } else {
                    stored = true;
                }
            } else if (sfi.hIcon) {
                DestroyIcon(sfi.hIcon);
            }
        }

        if (stored && req.notifyHwnd && req.notifyMsg != 0 && IsWindow(req.notifyHwnd)) {
            PostMessageW(req.notifyHwnd, req.notifyMsg, 0, 0);
        }
    }

    if (SUCCEEDED(coHr)) {
        CoUninitialize();
    }
}

void IconCache::Shutdown() {
    std::thread workerToJoin;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_stopping && !m_workerStarted) {
            return;
        }
        m_stopping = true;
        m_queue.clear();
        m_pendingKeys.clear();
        if (m_workerStarted && m_worker.joinable()) {
            workerToJoin = std::move(m_worker);
        }
        m_workerStarted = false;
    }
    m_cv.notify_all();

    if (workerToJoin.joinable()) {
        workerToJoin.join();
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& [k, icon] : m_cache) {
        if (icon) {
            DestroyIcon(icon);
        }
    }
    m_cache.clear();
    if (m_defaultFolderIcon) {
        DestroyIcon(m_defaultFolderIcon);
        m_defaultFolderIcon = nullptr;
    }
}

}  // namespace etab
