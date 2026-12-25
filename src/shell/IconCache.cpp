#include "shell/IconCache.h"

#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <cwctype>

namespace etab {

IconCache::~IconCache() {
    Shutdown();
}

void IconCache::SetMaxEntries(size_t maxEntries) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_maxEntries = std::max<size_t>(1, maxEntries);
    EvictOverflowLocked();
}

void IconCache::TrimToEntries(size_t targetEntries) {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        while (m_cache.size() > targetEntries && !m_lruOrder.empty()) {
            const std::wstring& oldestKey = m_lruOrder.back();
            auto it = m_cache.find(oldestKey);
            if (it != m_cache.end()) {
                if (it->second.icon) {
                    m_retiredIcons.push_back(it->second.icon);
                }
                m_cache.erase(it);
            }
            m_lruOrder.pop_back();
        }
    }
    FlushRetiredIcons();
}

size_t IconCache::CacheSize() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_cache.size();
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

HICON IconCache::EnsureDefaultFolderIconLocked() {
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

HICON IconCache::GetFolderIcon() {
    std::lock_guard<std::mutex> lock(m_mutex);
    return EnsureDefaultFolderIconLocked();
}

HICON IconCache::GetOpenFolderIcon() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_openFolderIcon) {
        SHSTOCKICONINFO sii{};
        sii.cbSize = sizeof(sii);
        if (SUCCEEDED(SHGetStockIconInfo(SIID_FOLDEROPEN, SHGSI_ICON | SHGSI_SMALLICON, &sii)) && sii.hIcon) {
            m_openFolderIcon = sii.hIcon;
        } else {
            SHFILEINFOW sfi{};
            if (SHGetFileInfoW(
                    L"folder",
                    FILE_ATTRIBUTE_DIRECTORY,
                    &sfi,
                    sizeof(sfi),
                    SHGFI_USEFILEATTRIBUTES | SHGFI_ICON | SHGFI_SMALLICON | SHGFI_OPENICON)) {
                m_openFolderIcon = sfi.hIcon;
            }
        }
    }
    return m_openFolderIcon ? m_openFolderIcon : EnsureDefaultFolderIconLocked();
}

HICON IconCache::GetStuffedFolderIcon() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_stuffedFolderIcon) {
        SHSTOCKICONINFO sii{};
        sii.cbSize = sizeof(sii);
        if (SUCCEEDED(SHGetStockIconInfo(SIID_STUFFEDFOLDER, SHGSI_ICON | SHGSI_SMALLICON, &sii)) && sii.hIcon) {
            m_stuffedFolderIcon = sii.hIcon;
        }
    }
    return m_stuffedFolderIcon ? m_stuffedFolderIcon : EnsureDefaultFolderIconLocked();
}

HICON IconCache::GetLibraryFolderIcon() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_libraryFolderIcon) {
        if (UniquePidl libPidl = GetKnownFolderPidl(FOLDERID_Libraries)) {
            SHFILEINFOW sfi{};
            if (SHGetFileInfoW(
                    reinterpret_cast<LPCWSTR>(libPidl.get()),
                    0,
                    &sfi,
                    sizeof(sfi),
                    SHGFI_PIDL | SHGFI_ICON | SHGFI_SMALLICON) &&
                sfi.hIcon) {
                m_libraryFolderIcon = sfi.hIcon;
            }
        }
        if (!m_libraryFolderIcon) {
            HICON smallIcon = nullptr;
            if (ExtractIconExW(L"imageres.dll", -1023, nullptr, &smallIcon, 1) > 0 && smallIcon) {
                m_libraryFolderIcon = smallIcon;
            }
        }
    }
    return m_libraryFolderIcon ? m_libraryFolderIcon : EnsureDefaultFolderIconLocked();
}

void IconCache::EnsureWorkerStarted() {
    if (m_workerStarted || m_stopping) {
        return;
    }
    m_workerStarted = true;
    m_worker = std::thread([this]() { WorkerLoop(); });
}

void IconCache::EvictOverflowLocked() {
    while (m_cache.size() > m_maxEntries && !m_lruOrder.empty()) {
        const std::wstring& oldestKey = m_lruOrder.back();
        auto it = m_cache.find(oldestKey);
        if (it != m_cache.end()) {
            if (it->second.icon) {
                m_retiredIcons.push_back(it->second.icon);
            }
            m_cache.erase(it);
        }
        m_lruOrder.pop_back();
    }
}

void IconCache::FlushRetiredIcons() {
    std::vector<HICON> toDestroy;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        toDestroy.swap(m_retiredIcons);
    }
    for (HICON icon : toDestroy) {
        if (icon) {
            DestroyIcon(icon);
        }
    }
}

HICON IconCache::LookupOrEnqueue(const std::wstring& key,
                                 const std::wstring& path,
                                 PCIDLIST_ABSOLUTE pidl,
                                 HWND notifyHwnd,
                                 UINT notifyMsg) {
    HICON fallback = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (auto it = m_cache.find(key); it != m_cache.end() && (it->second.icon || it->second.useDefault)) {
            m_lruOrder.splice(m_lruOrder.begin(), m_lruOrder, it->second.lruIt);
            if (it->second.icon) {
                return it->second.icon;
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
            return m_defaultFolderIcon;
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
            PendingRequest req;
            req.key = key;
            req.path = path;
            if (pidl) {
                req.pidl = ClonePidl(pidl);
            }
            req.notifyHwnd = notifyHwnd;
            req.notifyMsg = notifyMsg;
            m_queue.push_back(std::move(req));
            EnsureWorkerStarted();
            m_cv.notify_one();
        }
    }

    return fallback;
}

HICON IconCache::GetIconOrRequest(const std::wstring& path, HWND notifyHwnd, UINT notifyMsg) {
    if (path.empty()) {
        return GetFolderIcon();
    }
    return LookupOrEnqueue(NormalizeKey(path), path, nullptr, notifyHwnd, notifyMsg);
}

HICON IconCache::GetIconForPidlOrRequest(PCIDLIST_ABSOLUTE pidl,
                                         const std::wstring& keyHint,
                                         HWND notifyHwnd,
                                         UINT notifyMsg) {
    if (!pidl) {
        return GetFolderIcon();
    }
    std::wstring key = keyHint.empty() ? GetDisplayNameFromPidl(pidl, SIGDN_DESKTOPABSOLUTEPARSING) : keyHint;
    if (key.empty()) {
        key = GetDisplayNameFromPidl(pidl, SIGDN_NORMALDISPLAY);
    }
    if (key.empty()) {
        return GetFolderIcon();
    }
    return LookupOrEnqueue(L"pidl:" + NormalizeKey(key), {}, pidl, notifyHwnd, notifyMsg);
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
        DWORD_PTR ok = 0;
        if (req.pidl) {
            ok = SHGetFileInfoW(
                reinterpret_cast<LPCWSTR>(req.pidl.get()),
                0,
                &sfi,
                sizeof(sfi),
                SHGFI_PIDL | SHGFI_ICON | SHGFI_SMALLICON);
        } else if (!req.path.empty()) {
            ok = SHGetFileInfoW(
                req.path.c_str(),
                0,
                &sfi,
                sizeof(sfi),
                SHGFI_ICON | SHGFI_SMALLICON);
        }
        const bool gotRealIcon = (ok != 0 && sfi.hIcon != nullptr);

        bool stored = false;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_pendingKeys.erase(req.key);
            if (!m_stopping && gotRealIcon) {
                auto it = m_cache.find(req.key);
                if (it != m_cache.end()) {
                    DestroyIcon(sfi.hIcon);
                } else {
                    m_lruOrder.push_front(req.key);
                    m_cache.emplace(req.key, CacheEntry{sfi.hIcon, false, m_lruOrder.begin()});
                    EvictOverflowLocked();
                    stored = true;
                }
            } else if (!m_stopping && !gotRealIcon) {
                auto it = m_cache.find(req.key);
                if (it == m_cache.end()) {
                    m_lruOrder.push_front(req.key);
                    m_cache.emplace(req.key, CacheEntry{nullptr, true, m_lruOrder.begin()});
                    EvictOverflowLocked();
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
    for (auto& [k, entry] : m_cache) {
        if (entry.icon) {
            DestroyIcon(entry.icon);
        }
    }
    m_cache.clear();
    m_lruOrder.clear();
    for (HICON icon : m_retiredIcons) {
        if (icon) {
            DestroyIcon(icon);
        }
    }
    m_retiredIcons.clear();
    if (m_defaultFolderIcon) {
        DestroyIcon(m_defaultFolderIcon);
        m_defaultFolderIcon = nullptr;
    }
    if (m_openFolderIcon) {
        DestroyIcon(m_openFolderIcon);
        m_openFolderIcon = nullptr;
    }
    if (m_stuffedFolderIcon) {
        DestroyIcon(m_stuffedFolderIcon);
        m_stuffedFolderIcon = nullptr;
    }
    if (m_libraryFolderIcon) {
        DestroyIcon(m_libraryFolderIcon);
        m_libraryFolderIcon = nullptr;
    }
}

}  // namespace etab
