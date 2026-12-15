#pragma once

#include <windows.h>

#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace etab {

class IconCache {
public:
    IconCache() = default;
    ~IconCache();

    IconCache(const IconCache&) = delete;
    IconCache& operator=(const IconCache&) = delete;

    HICON GetFolderIcon();
    HICON GetIconOrRequest(const std::wstring& path, HWND notifyHwnd, UINT notifyMsg);
    void Shutdown();

private:
    struct PendingRequest {
        std::wstring key;
        std::wstring path;
        HWND notifyHwnd = nullptr;
        UINT notifyMsg = 0;
    };

    void EnsureWorkerStarted();
    void WorkerLoop();
    static std::wstring NormalizeKey(const std::wstring& path);

    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::unordered_map<std::wstring, HICON> m_cache;
    std::unordered_set<std::wstring> m_pendingKeys;
    std::deque<PendingRequest> m_queue;
    HICON m_defaultFolderIcon = nullptr;
    bool m_stopping = false;
    bool m_workerStarted = false;
    std::thread m_worker;
};

}  // namespace etab
