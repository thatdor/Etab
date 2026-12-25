#pragma once

#include "search/EverythingClient.h"
#include "search/PinyinIndex.h"
#include "shell/IconCache.h"
#include "shell/TabSession.h"
#include "ui/Theme.h"

#include <windows.h>
#include <wil/resource.h>

#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace etab {

struct QuickSearchCallbacks {
    std::function<void(const ViewItemEntry& item)> onHighlightItem;
    std::function<void(const ViewItemEntry& item)> onActivateItem;
    std::function<void(const ViewItemEntry& item)> onLocateItem;
    std::function<void(const std::wstring& fullPath)> onDeepLocatePath;
    std::function<void(const ViewItemEntry& item)> onCopyItemPath;
    std::function<void()> onGoUp;
    std::function<void(bool restoreViewFocus)> onDismissed;
};

class QuickSearchOverlay {
public:
    QuickSearchOverlay() = default;
    ~QuickSearchOverlay();

    QuickSearchOverlay(const QuickSearchOverlay&) = delete;
    QuickSearchOverlay& operator=(const QuickSearchOverlay&) = delete;

    bool Show(HWND ownerHwnd,
              const RECT& viewBoundsScreen,
              UINT dpi,
              IconCache* iconCache,
              std::vector<ViewItemEntry> items,
              std::wstring initialQuery,
              bool closeOnEmptyBackspace,
              QuickSearchCallbacks callbacks,
              std::wstring scopeFolderPath = {});
    void AppendItems(std::vector<ViewItemEntry> extraItems);
    void Hide(bool restoreViewFocus = false);
    void ReleaseMemory();
    void ReleaseBackBuffer() noexcept { m_backBuffer.Reset(); }
    void Reposition(const RECT& viewBoundsScreen, UINT dpi);

    bool IsOpen() const noexcept;
    HWND Hwnd() const noexcept { return m_hwnd; }
    HWND EditHwnd() const noexcept { return m_editHwnd; }

    bool HandleKeyMessage(const MSG& msg);

    // Test & programmatic helpers
    void SetQueryForTest(const std::wstring& query);
    size_t MatchCount() const noexcept { return m_matches.size(); }
    std::wstring SelectedMatchName() const;
    void MoveSelection(int delta);

    // Pure matching helpers (public for unit testing)
    static std::wstring BuildPinyinInitials(std::wstring_view text);
    static int ScoreMatch(std::wstring_view queryLower,
                          std::wstring_view nameLower,
                          std::wstring_view pinyinLower,
                          bool isFolder);

private:
    struct IndexedItemMeta {
        std::wstring lowerName;
        PinyinText pinyin;
    };

    struct MatchEntry {
        size_t itemIndex = 0;
        int score = 0;
        std::vector<std::pair<size_t, size_t>> highlightRanges;
        bool isParentNav = false;
    };

    int Scale(int dip) const noexcept;
    void RebuildFonts();
    void Refilter();
    void ScheduleDeepSearch(const std::wstring& deepQuery);
    void CancelDeepSearch();
    void StartDeepSearchThread(uint64_t gen, std::wstring deepQuery);
    void DeepWorkerLoop();
    void UpdateWindowGeometry();
    void Paint(HDC hdc);
    int HitTestRow(POINT clientPt) const noexcept;
    void NotifyHighlightChanged();
    void TriggerSelected(bool locateOnly);
    void CopySelectedPath();

    static void EnsureClassRegistered(HINSTANCE hInst);
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    HWND m_ownerHwnd = nullptr;
    HWND m_hwnd = nullptr;
    HWND m_editHwnd = nullptr;
    UINT m_dpi = 96;
    RECT m_viewBoundsScreen{};
    IconCache* m_iconCache = nullptr;
    std::wstring m_scopeFolderPath;

    wil::unique_hfont m_font;
    wil::unique_hfont m_boldFont;
    wil::unique_hfont m_badgeFont;
    wil::unique_hfont m_iconFont;
    wil::unique_hbrush m_editBgBrush;

    std::vector<ViewItemEntry> m_items;
    std::vector<IndexedItemMeta> m_itemMeta;
    std::vector<ViewItemEntry> m_deepItems;
    std::vector<MatchEntry> m_matches;
    std::wstring m_query;
    size_t m_selectedIndex = 0;
    size_t m_scrollOffset = 0;
    int m_wheelRemainder = 0;
    int m_hoverRow = -1;

    bool m_deepSearchMode = false;
    bool m_deepSearching = false;
    bool m_deepUsedEverything = false;
    std::wstring m_pendingDeepQuery;
    uint64_t m_deepGeneration = 0;
    std::atomic<uint64_t> m_activeDeepGen{0};
    std::atomic<bool> m_deepCancel{false};
    std::mutex m_deepMutex;
    std::condition_variable m_deepCv;
    std::thread m_deepWorker;
    bool m_deepWorkerStarted = false;
    bool m_deepWorkerStop = false;
    bool m_hasDeepJob = false;
    uint64_t m_jobGen = 0;
    std::wstring m_jobQuery;
    std::wstring m_jobScope;
    HWND m_jobTargetHwnd = nullptr;
    uint64_t m_readyDeepGen = 0;
    bool m_readyUsedEverything = false;
    std::vector<DeepSearchResult> m_readyDeepResults;

    bool m_closeOnEmptyBackspace = false;
    bool m_suppressDeactivate = false;
    bool m_updatingEdit = false;
    bool m_trackingMouse = false;
    GdiBackBuffer m_backBuffer;
    QuickSearchCallbacks m_callbacks;
};

}  // namespace etab
