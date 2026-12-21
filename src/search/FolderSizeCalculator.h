#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace etab {

struct SubfolderSizeEntry {
    std::wstring name;
    std::wstring fullPath;
    uint64_t bytes = 0;
    uint64_t fileCount = 0;
    uint64_t dirCount = 0;
    bool isDirectFilesRow = false;
    bool completed = false;
};

struct FolderSizeSnapshot {
    uint64_t generation = 0;
    std::wstring rootPath;
    std::vector<SubfolderSizeEntry> entries;
    uint64_t totalBytes = 0;
    uint64_t directFileBytes = 0;
    uint64_t directFileCount = 0;
    uint64_t totalFiles = 0;
    uint64_t totalDirs = 0;
    bool scanning = false;
    uint64_t elapsedMs = 0;
};

std::wstring FormatByteSize(uint64_t bytes);

class FolderSizeCalculator {
public:
    FolderSizeCalculator();
    ~FolderSizeCalculator();

    FolderSizeCalculator(const FolderSizeCalculator&) = delete;
    FolderSizeCalculator& operator=(const FolderSizeCalculator&) = delete;

    void Start(const std::wstring& rootPath, HWND notifyHwnd, UINT notifyMsg);
    void Cancel();

    bool IsActive() const noexcept;
    std::wstring ActiveRootPath() const;
    FolderSizeSnapshot LatestSnapshot() const;

private:
    struct SharedState {
        mutable std::mutex mutex;
        FolderSizeSnapshot latest;
        std::atomic<uint64_t> activeGeneration{0};
    };

    std::shared_ptr<SharedState> m_state;
    std::shared_ptr<std::atomic<bool>> m_currentCancel;
    std::wstring m_activeRoot;
    mutable std::mutex m_metaMutex;
};

}  // namespace etab
