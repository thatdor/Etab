#include "search/EverythingClient.h"

#include "search/PinyinIndex.h"

#include <algorithm>
#include <cwctype>
#include <cstring>
#include <filesystem>
#include <vector>

namespace etab {
namespace {

constexpr wchar_t kEverythingClassName[] = L"EVERYTHING_TASKBAR_NOTIFICATION";
constexpr wchar_t kReplyClassName[] = L"EtabEverythingReplyWnd";
constexpr ULONG_PTR kEverythingCopyDataQueryW = 2;
constexpr DWORD kEverythingIpcFolder = 0x00000001;
constexpr DWORD kEverythingReplyMsg = 1;

#pragma pack(push, 1)
struct EverythingIpcQueryW {
    DWORD reply_hwnd;
    DWORD reply_copydata_message;
    DWORD search_flags;
    DWORD offset;
    DWORD max_results;
    wchar_t search_string[1];
};

struct EverythingIpcItemW {
    DWORD flags;
    DWORD filename_offset;
    DWORD path_offset;
};

struct EverythingIpcListW {
    DWORD totfolders;
    DWORD totfiles;
    DWORD totitems;
    DWORD numitems;
    DWORD offset;
    EverythingIpcItemW items[1];
};
#pragma pack(pop)

struct ReplyState {
    bool received = false;
    std::vector<DeepSearchResult> results;
    size_t maxResults = 100;
};

LRESULT CALLBACK ReplyWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }

    auto* st = reinterpret_cast<ReplyState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_COPYDATA && st && lParam) {
        const auto* cds = reinterpret_cast<const COPYDATASTRUCT*>(lParam);
        if (cds->dwData == kEverythingReplyMsg && cds->lpData &&
            cds->cbData >= offsetof(EverythingIpcListW, items)) {
            const auto* base = static_cast<const BYTE*>(cds->lpData);
            const auto* list = reinterpret_cast<const EverythingIpcListW*>(base);
            const DWORD count = std::min<DWORD>(list->numitems, static_cast<DWORD>(st->maxResults));
            const size_t minItemsEnd =
                offsetof(EverythingIpcListW, items) + static_cast<size_t>(count) * sizeof(EverythingIpcItemW);
            if (cds->cbData >= minItemsEnd) {
                st->results.reserve(count);
                for (DWORD i = 0; i < count; ++i) {
                    const auto& item = list->items[i];
                    if (item.filename_offset >= cds->cbData || item.path_offset >= cds->cbData) {
                        continue;
                    }
                    const wchar_t* namePtr = reinterpret_cast<const wchar_t*>(base + item.filename_offset);
                    const wchar_t* pathPtr = reinterpret_cast<const wchar_t*>(base + item.path_offset);
                    const size_t maxNameChars = (cds->cbData - item.filename_offset) / sizeof(wchar_t);
                    const size_t maxPathChars = (cds->cbData - item.path_offset) / sizeof(wchar_t);
                    const size_t nameLen = wcsnlen(namePtr, maxNameChars);
                    const size_t pathLen = wcsnlen(pathPtr, maxPathChars);

                    DeepSearchResult r;
                    r.name.assign(namePtr, nameLen);
                    r.parentDir.assign(pathPtr, pathLen);
                    if (!r.parentDir.empty() && r.parentDir.back() == L'\\') {
                        r.fullPath = r.parentDir + r.name;
                    } else if (!r.parentDir.empty()) {
                        r.fullPath = r.parentDir + L"\\" + r.name;
                    } else {
                        r.fullPath = r.name;
                    }
                    r.isFolder = (item.flags & kEverythingIpcFolder) != 0;
                    st->results.push_back(std::move(r));
                }
            }
            st->received = true;
            return TRUE;
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void EnsureReplyClassRegistered(HINSTANCE hInst) {
    static bool s_registered = false;
    if (s_registered) return;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &ReplyWndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = kReplyClassName;
    if (RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
        s_registered = true;
    }
}

std::wstring ToLowerStr(std::wstring_view sv) {
    std::wstring out(sv);
    for (auto& ch : out) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    return out;
}

}  // namespace

bool IsEverythingRunning() {
    return FindWindowW(kEverythingClassName, nullptr) != nullptr;
}

bool QueryEverything(const std::wstring& query,
                     const std::wstring& scopeFolder,
                     size_t maxResults,
                     std::vector<DeepSearchResult>& outResults,
                     DWORD timeoutMs) {
    outResults.clear();
    HWND everythingHwnd = FindWindowW(kEverythingClassName, nullptr);
    if (!everythingHwnd) {
        return false;
    }

    std::wstring fullQuery;
    if (!scopeFolder.empty()) {
        std::wstring cleanScope = scopeFolder;
        while (cleanScope.size() > 3 && cleanScope.back() == L'\\') {
            cleanScope.pop_back();
        }
        fullQuery = L"\"" + cleanScope + L"\\\" " + query;
    } else {
        fullQuery = query;
    }

    const HINSTANCE hInst = GetModuleHandleW(nullptr);
    EnsureReplyClassRegistered(hInst);

    ReplyState state;
    state.maxResults = std::clamp<size_t>(maxResults, 1, 500);
    HWND replyHwnd = CreateWindowExW(
        0,
        kReplyClassName,
        L"",
        0,
        0,
        0,
        0,
        0,
        HWND_MESSAGE,
        nullptr,
        hInst,
        &state);
    if (!replyHwnd) {
        return false;
    }

    const size_t queryBytes = (fullQuery.size() + 1) * sizeof(wchar_t);
    const size_t totalBytes = offsetof(EverythingIpcQueryW, search_string) + queryBytes;
    std::vector<BYTE> buf(totalBytes, 0);
    auto* q = reinterpret_cast<EverythingIpcQueryW*>(buf.data());
    q->reply_hwnd = static_cast<DWORD>(reinterpret_cast<ULONG_PTR>(replyHwnd));
    q->reply_copydata_message = kEverythingReplyMsg;
    q->search_flags = 0;
    q->offset = 0;
    q->max_results = static_cast<DWORD>(state.maxResults);
    memcpy(q->search_string, fullQuery.c_str(), queryBytes);

    COPYDATASTRUCT cds{};
    cds.dwData = kEverythingCopyDataQueryW;
    cds.cbData = static_cast<DWORD>(totalBytes);
    cds.lpData = buf.data();

    DWORD_PTR sendRes = 0;
    if (!SendMessageTimeoutW(
            everythingHwnd,
            WM_COPYDATA,
            reinterpret_cast<WPARAM>(replyHwnd),
            reinterpret_cast<LPARAM>(&cds),
            SMTO_ABORTIFHUNG,
            timeoutMs,
            &sendRes)) {
        DestroyWindow(replyHwnd);
        return false;
    }

    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    MSG msg{};
    while (!state.received) {
        while (PeekMessageW(&msg, replyHwnd, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (state.received) break;
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) break;
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 15, QS_ALLINPUT);
    }

    DestroyWindow(replyHwnd);
    if (!state.received) {
        return false;
    }
    outResults = std::move(state.results);
    return true;
}

std::vector<DeepSearchResult> RecursiveLocalSearch(const std::wstring& rootDir,
                                                   const std::wstring& query,
                                                   const std::atomic<bool>& cancelFlag,
                                                   size_t maxResults,
                                                   int maxDepth) {
    struct ScoredResult {
        DeepSearchResult item;
        int score = 0;
    };
    std::vector<ScoredResult> scored;
    if (rootDir.empty()) {
        return {};
    }

    const std::wstring queryLower = ToLowerStr(query);
    std::error_code ec;
    std::filesystem::recursive_directory_iterator it(
        rootDir,
        std::filesystem::directory_options::skip_permission_denied,
        ec);
    std::filesystem::recursive_directory_iterator end;

    size_t visited = 0;
    constexpr size_t kMaxVisited = 25000;

    for (; it != end; it.increment(ec)) {
        if (ec) {
            ec.clear();
            continue;
        }
        if (cancelFlag.load(std::memory_order_acquire) || visited >= kMaxVisited) {
            break;
        }
        if (it.depth() > maxDepth) {
            it.disable_recursion_pending();
            continue;
        }

        const auto& entry = *it;
        std::error_code symEc;
        if (entry.is_symlink(symEc)) {
            it.disable_recursion_pending();
        }
        ++visited;

        const std::wstring name = entry.path().filename().wstring();
        if (name.empty()) continue;

        std::error_code dirEc;
        const bool isDir = entry.is_directory(dirEc);
        const std::wstring nameLower = ToLowerStr(name);
        const PinyinText py = BuildPinyinText(name);
        const FuzzyMatchResult m = MatchWithHighlights(queryLower, nameLower, py, isDir);
        if (m.score > 0) {
            DeepSearchResult r;
            r.name = name;
            r.parentDir = entry.path().parent_path().wstring();
            r.fullPath = entry.path().wstring();
            r.isFolder = isDir;
            scored.push_back(ScoredResult{std::move(r), m.score});
            if (scored.size() >= maxResults * 4) {
                break;
            }
        }
    }

    std::stable_sort(scored.begin(), scored.end(), [](const ScoredResult& a, const ScoredResult& b) {
        return a.score > b.score;
    });
    if (scored.size() > maxResults) {
        scored.resize(maxResults);
    }

    std::vector<DeepSearchResult> out;
    out.reserve(scored.size());
    for (auto& s : scored) {
        out.push_back(std::move(s.item));
    }
    return out;
}

}  // namespace etab
