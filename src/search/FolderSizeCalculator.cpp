#include "search/FolderSizeCalculator.h"

#include <algorithm>
#include <cstdio>
#include <deque>

namespace etab {
namespace {

std::wstring EnsureTrailingSlash(const std::wstring& path) {
    if (path.empty()) {
        return {};
    }
    if (path.back() == L'\\' || path.back() == L'/') {
        return path;
    }
    return path + L"\\";
}

struct SubdirScanResult {
    uint64_t bytes = 0;
    uint64_t files = 0;
    uint64_t dirs = 0;
};

SubdirScanResult ScanDirectoryRecursive(const std::wstring& rootDir,
                                        const std::shared_ptr<std::atomic<bool>>& cancel) {
    SubdirScanResult res{};
    std::vector<std::wstring> stack;
    stack.reserve(64);
    stack.push_back(rootDir);

    size_t iterCount = 0;
    WIN32_FIND_DATAW ffd{};

    while (!stack.empty()) {
        if (cancel->load(std::memory_order_relaxed)) {
            break;
        }
        std::wstring cur = std::move(stack.back());
        stack.pop_back();

        const std::wstring base = EnsureTrailingSlash(cur);
        const std::wstring pattern = base + L"*";
        HANDLE hFind = FindFirstFileExW(
            pattern.c_str(), FindExInfoBasic, &ffd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (hFind == INVALID_HANDLE_VALUE) {
            continue;
        }

        do {
            if ((++iterCount & 0x3FFu) == 0 && cancel->load(std::memory_order_relaxed)) {
                break;
            }
            const wchar_t* name = ffd.cFileName;
            if (name[0] == L'.' && (name[1] == L'\0' || (name[1] == L'.' && name[2] == L'\0'))) {
                continue;
            }
            const DWORD attrs = ffd.dwFileAttributes;
            if (attrs & FILE_ATTRIBUTE_DIRECTORY) {
                ++res.dirs;
                if ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) == 0) {
                    stack.push_back(base + name);
                }
            } else {
                const uint64_t fsz =
                    (static_cast<uint64_t>(ffd.nFileSizeHigh) << 32) |
                    static_cast<uint64_t>(ffd.nFileSizeLow);
                res.bytes += fsz;
                ++res.files;
            }
        } while (FindNextFileW(hFind, &ffd));

        FindClose(hFind);
    }

    return res;
}

void SortEntries(std::vector<SubfolderSizeEntry>& entries) {
    std::sort(entries.begin(), entries.end(), [](const SubfolderSizeEntry& a, const SubfolderSizeEntry& b) {
        if (a.bytes != b.bytes) {
            return a.bytes > b.bytes;
        }
        if (a.isDirectFilesRow != b.isDirectFilesRow) {
            return !a.isDirectFilesRow;
        }
        return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0;
    });
}

void PostUpdateIfLive(HWND notifyHwnd, UINT notifyMsg, const std::shared_ptr<std::atomic<bool>>& cancel) {
    if (notifyHwnd && notifyMsg != 0 && !cancel->load(std::memory_order_relaxed) && IsWindow(notifyHwnd)) {
        PostMessageW(notifyHwnd, notifyMsg, 0, 0);
    }
}

}  // namespace

std::wstring FormatByteSize(uint64_t bytes) {
    static constexpr const wchar_t* kUnits[] = {L"B", L"KB", L"MB", L"GB", L"TB"};
    double val = static_cast<double>(bytes);
    size_t unit = 0;
    while (val >= 1024.0 && unit + 1 < std::size(kUnits)) {
        val /= 1024.0;
        ++unit;
    }
    wchar_t buf[64]{};
    if (unit == 0) {
        swprintf_s(buf, L"%llu B", static_cast<unsigned long long>(bytes));
    } else if (val >= 100.0) {
        swprintf_s(buf, L"%.0f %ls", val, kUnits[unit]);
    } else if (val >= 10.0) {
        swprintf_s(buf, L"%.1f %ls", val, kUnits[unit]);
    } else {
        swprintf_s(buf, L"%.2f %ls", val, kUnits[unit]);
    }
    return buf;
}

FolderSizeCalculator::FolderSizeCalculator() : m_state(std::make_shared<SharedState>()) {}

FolderSizeCalculator::~FolderSizeCalculator() {
    Cancel();
}

void FolderSizeCalculator::Cancel() {
    if (m_currentCancel) {
        m_currentCancel->store(true, std::memory_order_release);
        m_currentCancel.reset();
    }
    m_state->activeGeneration.fetch_add(1, std::memory_order_acq_rel);
    std::lock_guard<std::mutex> lock(m_metaMutex);
    m_activeRoot.clear();
}

bool FolderSizeCalculator::IsActive() const noexcept {
    std::lock_guard<std::mutex> lock(m_metaMutex);
    return !m_activeRoot.empty();
}

std::wstring FolderSizeCalculator::ActiveRootPath() const {
    std::lock_guard<std::mutex> lock(m_metaMutex);
    return m_activeRoot;
}

FolderSizeSnapshot FolderSizeCalculator::LatestSnapshot() const {
    std::lock_guard<std::mutex> lock(m_state->mutex);
    return m_state->latest;
}

void FolderSizeCalculator::Start(const std::wstring& rootPath, HWND notifyHwnd, UINT notifyMsg) {
    Cancel();
    if (rootPath.empty()) {
        return;
    }

    auto cancel = std::make_shared<std::atomic<bool>>(false);
    const uint64_t generation = m_state->activeGeneration.fetch_add(1, std::memory_order_acq_rel) + 1;
    m_currentCancel = cancel;
    {
        std::lock_guard<std::mutex> lock(m_metaMutex);
        m_activeRoot = rootPath;
    }

    {
        std::lock_guard<std::mutex> lock(m_state->mutex);
        m_state->latest = FolderSizeSnapshot{};
        m_state->latest.generation = generation;
        m_state->latest.rootPath = rootPath;
        m_state->latest.scanning = true;
    }
    PostUpdateIfLive(notifyHwnd, notifyMsg, cancel);

    auto state = m_state;
    std::thread([state, cancel, generation, rootPath, notifyHwnd, notifyMsg]() {
        const ULONGLONG startTick = GetTickCount64();
        const std::wstring base = EnsureTrailingSlash(rootPath);
        const std::wstring pattern = base + L"*";

        uint64_t directBytes = 0;
        uint64_t directFiles = 0;
        std::vector<SubfolderSizeEntry> entries;
        std::vector<size_t> dirEntryIndices;

        WIN32_FIND_DATAW ffd{};
        HANDLE hFind = FindFirstFileExW(
            pattern.c_str(), FindExInfoBasic, &ffd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (hFind != INVALID_HANDLE_VALUE) {
            do {
                if (cancel->load(std::memory_order_relaxed)) {
                    break;
                }
                const wchar_t* name = ffd.cFileName;
                if (name[0] == L'.' && (name[1] == L'\0' || (name[1] == L'.' && name[2] == L'\0'))) {
                    continue;
                }
                const DWORD attrs = ffd.dwFileAttributes;
                if (attrs & FILE_ATTRIBUTE_DIRECTORY) {
                    SubfolderSizeEntry e{};
                    e.name = name;
                    e.fullPath = base + name;
                    e.completed = (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
                    if (!e.completed) {
                        dirEntryIndices.push_back(entries.size());
                    }
                    entries.push_back(std::move(e));
                } else {
                    const uint64_t fsz =
                        (static_cast<uint64_t>(ffd.nFileSizeHigh) << 32) |
                        static_cast<uint64_t>(ffd.nFileSizeLow);
                    directBytes += fsz;
                    ++directFiles;
                }
            } while (FindNextFileW(hFind, &ffd));
            FindClose(hFind);
        }

        if (cancel->load(std::memory_order_relaxed)) {
            return;
        }

        if (directFiles > 0 || entries.empty()) {
            SubfolderSizeEntry directRow{};
            directRow.fullPath = rootPath;
            directRow.bytes = directBytes;
            directRow.fileCount = directFiles;
            directRow.isDirectFilesRow = true;
            directRow.completed = true;
            entries.push_back(std::move(directRow));
        }

        auto publishSnapshot = [&](bool scanning) {
            if (cancel->load(std::memory_order_relaxed) ||
                state->activeGeneration.load(std::memory_order_acquire) != generation) {
                return;
            }
            FolderSizeSnapshot snap;
            snap.generation = generation;
            snap.rootPath = rootPath;
            snap.directFileBytes = directBytes;
            snap.directFileCount = directFiles;
            snap.totalBytes = directBytes;
            snap.totalFiles = directFiles;
            snap.totalDirs = 0;
            snap.entries = entries;
            for (const auto& e : entries) {
                if (!e.isDirectFilesRow) {
                    snap.totalBytes += e.bytes;
                    snap.totalFiles += e.fileCount;
                    snap.totalDirs += 1 + e.dirCount;
                }
            }
            SortEntries(snap.entries);
            snap.scanning = scanning;
            snap.elapsedMs = GetTickCount64() - startTick;
            {
                std::lock_guard<std::mutex> lock(state->mutex);
                if (state->activeGeneration.load(std::memory_order_acquire) == generation) {
                    state->latest = std::move(snap);
                }
            }
            PostUpdateIfLive(notifyHwnd, notifyMsg, cancel);
        };

        if (dirEntryIndices.empty()) {
            publishSnapshot(false);
            return;
        }

        publishSnapshot(true);

        std::mutex workMutex;
        std::atomic<size_t> nextIdx{0};
        std::atomic<ULONGLONG> lastPublishTick{GetTickCount64()};
        const unsigned hw = std::thread::hardware_concurrency();
        const size_t maxWorkers = std::clamp<size_t>(hw > 0 ? hw / 2 : 2, 2, 4);
        const size_t workerCount = std::min<size_t>(dirEntryIndices.size(), maxWorkers);

        std::vector<std::thread> workers;
        workers.reserve(workerCount);
        for (size_t w = 0; w < workerCount; ++w) {
            workers.emplace_back([&]() {
                for (;;) {
                    if (cancel->load(std::memory_order_relaxed)) {
                        return;
                    }
                    const size_t pos = nextIdx.fetch_add(1, std::memory_order_relaxed);
                    if (pos >= dirEntryIndices.size()) {
                        return;
                    }
                    const size_t entryIdx = dirEntryIndices[pos];
                    std::wstring dirPath;
                    {
                        std::lock_guard<std::mutex> lock(workMutex);
                        dirPath = entries[entryIdx].fullPath;
                    }
                    const SubdirScanResult sub = ScanDirectoryRecursive(dirPath, cancel);
                    if (cancel->load(std::memory_order_relaxed)) {
                        return;
                    }
                    {
                        std::lock_guard<std::mutex> lock(workMutex);
                        entries[entryIdx].bytes = sub.bytes;
                        entries[entryIdx].fileCount = sub.files;
                        entries[entryIdx].dirCount = sub.dirs;
                        entries[entryIdx].completed = true;
                    }
                    const ULONGLONG now = GetTickCount64();
                    ULONGLONG prev = lastPublishTick.load(std::memory_order_relaxed);
                    if (now - prev >= 80 &&
                        lastPublishTick.compare_exchange_strong(prev, now, std::memory_order_relaxed)) {
                        publishSnapshot(true);
                    }
                }
            });
        }
        for (auto& t : workers) {
            if (t.joinable()) {
                t.join();
            }
        }

        if (!cancel->load(std::memory_order_relaxed)) {
            publishSnapshot(false);
        }
    }).detach();
}

}  // namespace etab
