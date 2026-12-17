#pragma once

#include <windows.h>

#include <atomic>
#include <string>
#include <vector>

namespace etab {

struct DeepSearchResult {
    std::wstring name;
    std::wstring parentDir;
    std::wstring fullPath;
    bool isFolder = false;
};

bool IsEverythingRunning();
bool QueryEverything(const std::wstring& query,
                     const std::wstring& scopeFolder,
                     size_t maxResults,
                     std::vector<DeepSearchResult>& outResults,
                     DWORD timeoutMs = 450);

std::vector<DeepSearchResult> RecursiveLocalSearch(const std::wstring& rootDir,
                                                   const std::wstring& query,
                                                   const std::atomic<bool>& cancelFlag,
                                                   size_t maxResults = 120,
                                                   int maxDepth = 6);

}  // namespace etab
