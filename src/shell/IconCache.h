#pragma once

#include "shell/PidlUtils.h"

#include <windows.h>

#include <condition_variable>
#include <deque>
#include <list>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace etab {

class IconCache {
public:
    IconCache() = default;
    ~IconCache();

    IconCache(const IconCache&) = delete;
    IconCache& operator=(const IconCache&) = delete;

    void SetMaxEntries(size_t maxEntries);
    void TrimToEntries(size_t targetEntries);
    size_t CacheSize() const;

    HICON GetFolderIcon();
    HICON GetOpenFolderIcon();
    HICON GetStuffedFolderIcon();
    HICON GetLibraryFolderIcon();
    HICON GetIconOrRequest(const std::wstring& path, HWND notifyHwnd, UINT notifyMsg);
    HICON GetIconForPidlOrRequest(PCIDLIST_ABSOLUTE pidl,
                                  const std::wstring& keyHint,
                                  HWND notifyHwnd,
                                  UINT notifyMsg);

    // Must be called on the UI thread (outside Paint) to safely destroy evicted HICONs.
    void FlushRetiredIcons();
    void Shutdown();

private:
    struct CacheEntry {
        HICON icon = nullptr;
        bool useDefault = false;
        std::list<std::wstring>::iterator lruIt;
    };

    struct PendingRequest {
        std::wstring key;
        std::wstring path;
        UniquePidl pidl;
        HWND notifyHwnd = nullptr;
        UINT notifyMsg = 0;
    };

    HICON EnsureDefaultFolderIconLocked();
    HICON LookupOrEnqueue(const std::wstring& key,
                          const std::wstring& path,
                          PCIDLIST_ABSOLUTE pidl,
                          HWND notifyHwnd,
                          UINT notifyMsg);
    void EvictOverflowLocked();
    void EnsureWorkerStarted();
    void WorkerLoop();
    static std::wstring NormalizeKey(const std::wstring& path);

    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    size_t m_maxEntries = 512;
    std::list<std::wstring> m_lruOrder;
    std::unordered_map<std::wstring, CacheEntry> m_cache;
    std::vector<HICON> m_retiredIcons;
    std::unordered_set<std::wstring> m_pendingKeys;
    std::deque<PendingRequest> m_queue;
    HICON m_defaultFolderIcon = nullptr;
    HICON m_openFolderIcon = nullptr;
    HICON m_stuffedFolderIcon = nullptr;
    HICON m_libraryFolderIcon = nullptr;
    bool m_stopping = false;
    bool m_workerStarted = false;
    std::thread m_worker;
};

}  // namespace etab
