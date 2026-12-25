#include "ui/QuickSearchOverlay.h"

#include "app/I18n.h"
#include "ui/Theme.h"

#include <windowsx.h>

#include <algorithm>
#include <cstdint>
#include <cwctype>
#include <filesystem>

namespace etab {
namespace {

constexpr wchar_t kQuickSearchClassName[] = L"EtabQuickSearchOverlay";
constexpr UINT kMsgIconReady = WM_APP + 24;
constexpr UINT kMsgDeepSearchReady = WM_APP + 25;
constexpr UINT_PTR kDeepSearchDebounceTimerId = 501;
constexpr UINT_PTR kReleaseMemoryTimerId = 602;
constexpr UINT kReleaseMemoryDelayMs = 2000;

constexpr int kPanelWidthDip = 360;
constexpr int kDeepPanelWidthDip = 460;
constexpr int kRowHeightDip = 28;
constexpr int kMaxVisibleRows = 8;
constexpr int kInputBarHeightDip = 34;
constexpr int kRightMarginDip = 14;
constexpr int kBottomMarginDip = 26;
constexpr int kListPadDip = 4;

std::wstring ToLowerStr(std::wstring_view sv) {
    std::wstring out(sv);
    for (auto& ch : out) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    return out;
}

bool IsParentDirQuery(std::wstring_view query) noexcept {
    while (!query.empty() && std::iswspace(query.front())) {
        query.remove_prefix(1);
    }
    while (!query.empty() && std::iswspace(query.back())) {
        query.remove_suffix(1);
    }
    return query == L".." || query == L"..\\" || query == L"../";
}

bool TryParseDeepQuery(std::wstring_view query, std::wstring& outDeepQuery) {
    size_t i = 0;
    while (i < query.size() && std::iswspace(query[i])) {
        ++i;
    }
    if (i >= query.size()) {
        return false;
    }
    if (query[i] == L'/') {
        ++i;
        while (i < query.size() && std::iswspace(query[i])) ++i;
        outDeepQuery.assign(query.substr(i));
        return true;
    }
    if (query.size() - i >= 3 &&
        (query[i] == L'e' || query[i] == L'E') &&
        (query[i + 1] == L'v' || query[i + 1] == L'V') &&
        query[i + 2] == L':') {
        i += 3;
        while (i < query.size() && std::iswspace(query[i])) ++i;
        outDeepQuery.assign(query.substr(i));
        return true;
    }
    return false;
}

void DrawHighlightedText(HDC hdc,
                         const std::wstring& text,
                         const RECT& rc,
                         HFONT normalFont,
                         HFONT boldFont,
                         COLORREF normalColor,
                         COLORREF highlightColor,
                         COLORREF highlightBg,
                         int pillInsetY,
                         const std::vector<std::pair<size_t, size_t>>& ranges) {
    if (text.empty() || rc.right <= rc.left) {
        return;
    }
    if (ranges.empty()) {
        if (normalFont) SelectObject(hdc, normalFont);
        SetTextColor(hdc, normalColor);
        DrawTextW(
            hdc,
            text.c_str(),
            static_cast<int>(text.size()),
            const_cast<RECT*>(&rc),
            DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        return;
    }

    const int savedDc = SaveDC(hdc);
    IntersectClipRect(hdc, rc.left, rc.top, rc.right, rc.bottom);

    int curX = rc.left;
    size_t pos = 0;

    auto drawSeg = [&](size_t start, size_t end, bool highlighted) {
        if (start >= end || start >= text.size() || curX >= rc.right) return;
        end = std::min(end, text.size());
        const std::wstring_view seg(text.data() + start, end - start);
        SelectObject(hdc, highlighted && boldFont ? boldFont : normalFont);

        RECT measureRc{};
        DrawTextW(hdc, seg.data(), static_cast<int>(seg.size()), &measureRc, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
        const int segW = measureRc.right - measureRc.left;
        RECT segRc{curX, rc.top, curX + segW, rc.bottom};

        if (highlighted) {
            RECT pillRc{curX, rc.top + pillInsetY, std::min<int>(rc.right, curX + segW), rc.bottom - pillInsetY};
            FillSolidRect(hdc, pillRc, highlightBg);
            SetTextColor(hdc, highlightColor);
        } else {
            SetTextColor(hdc, normalColor);
        }
        DrawTextW(hdc, seg.data(), static_cast<int>(seg.size()), &segRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        curX += segW;
    };

    for (const auto& [rs, re] : ranges) {
        if (rs > pos) {
            drawSeg(pos, rs, false);
        }
        drawSeg(std::max(pos, rs), re, true);
        pos = std::max(pos, re);
    }
    if (pos < text.size()) {
        drawSeg(pos, text.size(), false);
    }

    RestoreDC(hdc, savedDc);
}

}  // namespace

QuickSearchOverlay::~QuickSearchOverlay() {
    CancelDeepSearch();
    {
        std::lock_guard<std::mutex> lock(m_deepMutex);
        m_deepWorkerStop = true;
        m_hasDeepJob = false;
    }
    m_deepCv.notify_all();
    if (m_deepWorker.joinable()) {
        m_deepWorker.join();
    }
    m_backBuffer.Reset();
    if (m_hwnd && IsWindow(m_hwnd)) {
        KillTimer(m_hwnd, kReleaseMemoryTimerId);
        DestroyWindow(m_hwnd);
    }
    m_hwnd = nullptr;
    m_editHwnd = nullptr;
}

int QuickSearchOverlay::Scale(int dip) const noexcept {
    return MulDiv(dip, static_cast<int>(m_dpi), 96);
}

std::wstring QuickSearchOverlay::BuildPinyinInitials(std::wstring_view text) {
    return etab::BuildPinyinInitials(text);
}

int QuickSearchOverlay::ScoreMatch(std::wstring_view queryLower,
                                   std::wstring_view nameLower,
                                   std::wstring_view pinyinLower,
                                   bool isFolder) {
    return etab::ScoreFuzzyMatch(queryLower, nameLower, pinyinLower, isFolder);
}

void QuickSearchOverlay::EnsureClassRegistered(HINSTANCE hInst) {
    static bool s_registered = false;
    if (s_registered) {
        return;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DROPSHADOW | CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = &QuickSearchOverlay::WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kQuickSearchClassName;
    if (RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
        s_registered = true;
    }
}

LRESULT CALLBACK QuickSearchOverlay::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        auto* self = static_cast<QuickSearchOverlay*>(cs->lpCreateParams);
        self->m_hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }

    auto* self = reinterpret_cast<QuickSearchOverlay*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) {
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    LRESULT res = self->HandleMessage(msg, wParam, lParam);
    if (msg == WM_NCDESTROY) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        self->m_hwnd = nullptr;
        self->m_editHwnd = nullptr;
    }
    return res;
}

void QuickSearchOverlay::RebuildFonts() {
    LOGFONTW lf{};
    lf.lfHeight = -MulDiv(9, static_cast<int>(m_dpi), 72);
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(lf.lfFaceName, L"Segoe UI");
    m_font.reset(CreateFontIndirectW(&lf));

    lf.lfWeight = FW_SEMIBOLD;
    m_boldFont.reset(CreateFontIndirectW(&lf));

    lf.lfWeight = FW_NORMAL;
    lf.lfHeight = -MulDiv(8, static_cast<int>(m_dpi), 72);
    m_badgeFont.reset(CreateFontIndirectW(&lf));

    LOGFONTW iconLf{};
    iconLf.lfHeight = -MulDiv(10, static_cast<int>(m_dpi), 72);
    iconLf.lfWeight = FW_NORMAL;
    iconLf.lfCharSet = DEFAULT_CHARSET;
    iconLf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(iconLf.lfFaceName, L"Segoe MDL2 Assets");
    m_iconFont.reset(CreateFontIndirectW(&iconLf));

    if (m_editHwnd && IsWindow(m_editHwnd) && m_font) {
        SendMessageW(m_editHwnd, WM_SETFONT, reinterpret_cast<WPARAM>(m_font.get()), TRUE);
    }
}

bool QuickSearchOverlay::Show(HWND ownerHwnd,
                              const RECT& viewBoundsScreen,
                              UINT dpi,
                              IconCache* iconCache,
                              std::vector<ViewItemEntry> items,
                              std::wstring initialQuery,
                              bool closeOnEmptyBackspace,
                              QuickSearchCallbacks callbacks,
                              std::wstring scopeFolderPath) {
    if (!ownerHwnd || !IsWindow(ownerHwnd)) {
        return false;
    }

    CancelDeepSearch();
    if (m_hwnd && IsWindow(m_hwnd)) {
        KillTimer(m_hwnd, kReleaseMemoryTimerId);
    }

    m_ownerHwnd = ownerHwnd;
    const UINT effectiveDpi = dpi ? dpi : 96;
    const bool dpiChanged = (m_dpi != effectiveDpi);
    m_dpi = effectiveDpi;
    m_viewBoundsScreen = viewBoundsScreen;
    m_iconCache = iconCache;
    m_closeOnEmptyBackspace = closeOnEmptyBackspace;
    m_callbacks = std::move(callbacks);
    m_scopeFolderPath = std::move(scopeFolderPath);
    m_hoverRow = -1;
    m_deepItems.clear();

    m_items = std::move(items);
    m_itemMeta.clear();
    m_itemMeta.reserve(m_items.size());
    for (const auto& item : m_items) {
        m_itemMeta.push_back(IndexedItemMeta{
            .lowerName = ToLowerStr(item.displayName),
            .pinyin = BuildPinyinText(item.displayName),
        });
    }

    const HINSTANCE hInst = GetModuleHandleW(nullptr);
    EnsureClassRegistered(hInst);
    if (!m_editBgBrush) {
        m_editBgBrush.reset(CreateSolidBrush(GetThemePalette().popupInputBg));
    }
    if (dpiChanged || !m_font) {
        RebuildFonts();
    }

    m_suppressDeactivate = true;

    if (!m_hwnd || !IsWindow(m_hwnd)) {
        HWND hwnd = CreateWindowExW(
            WS_EX_TOOLWINDOW,
            kQuickSearchClassName,
            L"",
            WS_POPUP | WS_CLIPSIBLINGS | WS_CLIPCHILDREN,
            0,
            0,
            Scale(kPanelWidthDip),
            Scale(kInputBarHeightDip),
            ownerHwnd,
            nullptr,
            hInst,
            this);
        if (!hwnd) {
            m_suppressDeactivate = false;
            return false;
        }
    }

    if (!m_editHwnd || !IsWindow(m_editHwnd)) {
        m_editHwnd = CreateWindowExW(
            0,
            L"EDIT",
            L"",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            0,
            0,
            100,
            20,
            m_hwnd,
            nullptr,
            hInst,
            nullptr);
        if (m_editHwnd && m_font) {
            SendMessageW(m_editHwnd, WM_SETFONT, reinterpret_cast<WPARAM>(m_font.get()), FALSE);
        }
    }

    m_updatingEdit = true;
    m_query = std::move(initialQuery);
    if (m_editHwnd) {
        SetWindowTextW(m_editHwnd, m_query.c_str());
        const int len = static_cast<int>(m_query.size());
        SendMessageW(m_editHwnd, EM_SETSEL, len, len);
    }
    m_updatingEdit = false;

    Refilter();
    UpdateWindowGeometry();
    ShowWindow(m_hwnd, SW_SHOW);
    if (m_editHwnd) {
        SetFocus(m_editHwnd);
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
    m_suppressDeactivate = false;
    return true;
}

void QuickSearchOverlay::AppendItems(std::vector<ViewItemEntry> extraItems) {
    if (extraItems.empty()) {
        return;
    }
    m_items.reserve(m_items.size() + extraItems.size());
    m_itemMeta.reserve(m_items.size() + extraItems.size());
    for (auto& item : extraItems) {
        m_itemMeta.push_back(IndexedItemMeta{
            .lowerName = ToLowerStr(item.displayName),
            .pinyin = BuildPinyinText(item.displayName),
        });
        m_items.push_back(std::move(item));
    }
    if (!m_deepSearchMode && IsOpen()) {
        Refilter();
        UpdateWindowGeometry();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void QuickSearchOverlay::ReleaseMemory() {
    CancelDeepSearch();
    m_deepSearchMode = false;
    std::vector<ViewItemEntry>{}.swap(m_items);
    std::vector<IndexedItemMeta>{}.swap(m_itemMeta);
    std::vector<ViewItemEntry>{}.swap(m_deepItems);
    std::vector<MatchEntry>{}.swap(m_matches);
    {
        std::lock_guard<std::mutex> lock(m_deepMutex);
        std::vector<DeepSearchResult>{}.swap(m_readyDeepResults);
    }
    m_backBuffer.Reset();
}

void QuickSearchOverlay::Hide(bool restoreViewFocus) {
    const bool wasOpen = IsOpen();
    CancelDeepSearch();
    m_suppressDeactivate = true;
    m_trackingMouse = false;
    m_hoverRow = -1;
    m_wheelRemainder = 0;
    if (m_hwnd && IsWindow(m_hwnd) && IsWindowVisible(m_hwnd)) {
        ShowWindow(m_hwnd, SW_HIDE);
    }
    m_suppressDeactivate = false;
    m_backBuffer.Reset();
    if (m_hwnd && IsWindow(m_hwnd)) {
        SetTimer(m_hwnd, kReleaseMemoryTimerId, kReleaseMemoryDelayMs, nullptr);
    }

    if (wasOpen && m_callbacks.onDismissed) {
        auto cb = m_callbacks.onDismissed;
        cb(restoreViewFocus);
    }
}

void QuickSearchOverlay::Reposition(const RECT& viewBoundsScreen, UINT dpi) {
    m_viewBoundsScreen = viewBoundsScreen;
    if (dpi != 0 && m_dpi != dpi) {
        m_dpi = dpi;
        RebuildFonts();
    }
    if (IsOpen()) {
        UpdateWindowGeometry();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

bool QuickSearchOverlay::IsOpen() const noexcept {
    return m_hwnd && IsWindow(m_hwnd) && IsWindowVisible(m_hwnd);
}

void QuickSearchOverlay::SetQueryForTest(const std::wstring& query) {
    if (m_hwnd && IsWindow(m_hwnd)) {
        KillTimer(m_hwnd, kReleaseMemoryTimerId);
    }
    m_query = query;
    if (m_editHwnd && IsWindow(m_editHwnd)) {
        m_updatingEdit = true;
        SetWindowTextW(m_editHwnd, m_query.c_str());
        const int len = static_cast<int>(m_query.size());
        SendMessageW(m_editHwnd, EM_SETSEL, len, len);
        m_updatingEdit = false;
    }
    Refilter();
    UpdateWindowGeometry();
    if (m_hwnd && IsWindow(m_hwnd)) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

std::wstring QuickSearchOverlay::SelectedMatchName() const {
    const auto& src = m_deepSearchMode ? m_deepItems : m_items;
    if (m_selectedIndex < m_matches.size()) {
        if (m_matches[m_selectedIndex].isParentNav) {
            return L"..";
        }
        const size_t idx = m_matches[m_selectedIndex].itemIndex;
        if (idx < src.size()) {
            return src[idx].displayName;
        }
    }
    return {};
}

void QuickSearchOverlay::MoveSelection(int delta) {
    if (m_matches.empty() || delta == 0) {
        return;
    }
    const ptrdiff_t n = static_cast<ptrdiff_t>(m_matches.size());
    ptrdiff_t next = static_cast<ptrdiff_t>(m_selectedIndex) + delta;
    if (next < 0) {
        next = (delta == -1) ? (n - 1) : 0;
    } else if (next >= n) {
        next = (delta == 1) ? 0 : (n - 1);
    }
    m_selectedIndex = static_cast<size_t>(next);

    if (m_selectedIndex < m_scrollOffset) {
        m_scrollOffset = m_selectedIndex;
    } else if (m_selectedIndex >= m_scrollOffset + kMaxVisibleRows) {
        m_scrollOffset = m_selectedIndex - kMaxVisibleRows + 1;
    }

    if (m_hwnd && IsWindow(m_hwnd)) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
    NotifyHighlightChanged();
}

void QuickSearchOverlay::CancelDeepSearch() {
    if (m_hwnd && IsWindow(m_hwnd)) {
        KillTimer(m_hwnd, kDeepSearchDebounceTimerId);
    }
    const uint64_t nextGen = ++m_deepGeneration;
    m_activeDeepGen.store(nextGen, std::memory_order_release);
    m_deepCancel.store(true, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(m_deepMutex);
        m_hasDeepJob = false;
    }
    m_deepSearching = false;
    m_pendingDeepQuery.clear();
}

void QuickSearchOverlay::ScheduleDeepSearch(const std::wstring& deepQuery) {
    CancelDeepSearch();
    m_deepItems.clear();
    m_matches.clear();
    m_selectedIndex = 0;
    m_scrollOffset = 0;

    if (deepQuery.empty()) {
        m_deepSearching = false;
        return;
    }
    m_deepSearching = true;
    m_pendingDeepQuery = deepQuery;
    if (m_hwnd && IsWindow(m_hwnd)) {
        SetTimer(m_hwnd, kDeepSearchDebounceTimerId, 120, nullptr);
    }
}

void QuickSearchOverlay::DeepWorkerLoop() {
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    for (;;) {
        uint64_t gen = 0;
        std::wstring deepQuery;
        std::wstring scope;
        HWND targetHwnd = nullptr;
        {
            std::unique_lock<std::mutex> lock(m_deepMutex);
            m_deepCv.wait(lock, [this]() { return m_deepWorkerStop || m_hasDeepJob; });
            if (m_deepWorkerStop) {
                break;
            }
            m_hasDeepJob = false;
            gen = m_jobGen;
            deepQuery = std::move(m_jobQuery);
            scope = std::move(m_jobScope);
            targetHwnd = m_jobTargetHwnd;
            if (gen == m_activeDeepGen.load(std::memory_order_acquire)) {
                m_deepCancel.store(false, std::memory_order_release);
            }
        }

        if (gen != m_activeDeepGen.load(std::memory_order_acquire)) {
            continue;
        }

        std::vector<DeepSearchResult> results;
        bool usedEv = false;
        if (IsEverythingRunning()) {
            usedEv = QueryEverything(deepQuery, scope, 120, results, 450);
        }
        if (!usedEv && !m_deepCancel.load(std::memory_order_acquire) &&
            gen == m_activeDeepGen.load(std::memory_order_acquire)) {
            results = RecursiveLocalSearch(scope, deepQuery, m_deepCancel, 120, 6);
        }
        if (m_deepCancel.load(std::memory_order_acquire) ||
            gen != m_activeDeepGen.load(std::memory_order_acquire)) {
            continue;
        }
        {
            std::lock_guard<std::mutex> lock(m_deepMutex);
            if (m_deepWorkerStop || gen != m_activeDeepGen.load(std::memory_order_acquire)) {
                continue;
            }
            m_readyDeepGen = gen;
            m_readyUsedEverything = usedEv;
            m_readyDeepResults = std::move(results);
        }
        if (targetHwnd && IsWindow(targetHwnd)) {
            PostMessageW(targetHwnd, kMsgDeepSearchReady, static_cast<WPARAM>(gen), 0);
        }
    }
    if (SUCCEEDED(coHr)) {
        CoUninitialize();
    }
}

void QuickSearchOverlay::StartDeepSearchThread(uint64_t gen, std::wstring deepQuery) {
    m_activeDeepGen.store(gen, std::memory_order_release);
    m_deepCancel.store(true, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(m_deepMutex);
        m_jobGen = gen;
        m_jobQuery = std::move(deepQuery);
        m_jobScope = m_scopeFolderPath;
        m_jobTargetHwnd = m_hwnd;
        m_hasDeepJob = true;
        if (!m_deepWorkerStarted && !m_deepWorkerStop) {
            m_deepWorkerStarted = true;
            m_deepWorker = std::thread([this]() { DeepWorkerLoop(); });
        }
    }
    m_deepCv.notify_one();
}

void QuickSearchOverlay::Refilter() {
    std::wstring deepQuery;
    if (TryParseDeepQuery(m_query, deepQuery)) {
        m_deepSearchMode = true;
        ScheduleDeepSearch(deepQuery);
        return;
    }

    if (m_deepSearchMode) {
        CancelDeepSearch();
        m_deepItems.clear();
        m_deepSearchMode = false;
    }

    m_matches.clear();
    m_selectedIndex = 0;
    m_scrollOffset = 0;

    const bool parentQuery = IsParentDirQuery(m_query);
    const std::wstring queryLower = ToLowerStr(m_query);
    for (size_t i = 0; i < m_items.size(); ++i) {
        const FuzzyMatchResult mr = MatchWithHighlights(
            queryLower,
            m_itemMeta[i].lowerName,
            m_itemMeta[i].pinyin,
            m_items[i].isFolder);
        if (mr.score > 0) {
            m_matches.push_back(MatchEntry{i, mr.score, mr.highlightRanges, false});
        }
    }

    std::stable_sort(m_matches.begin(), m_matches.end(), [&](const MatchEntry& a, const MatchEntry& b) {
        if (a.score != b.score) {
            return a.score > b.score;
        }
        return m_itemMeta[a.itemIndex].lowerName < m_itemMeta[b.itemIndex].lowerName;
    });

    if (parentQuery) {
        m_matches.insert(
            m_matches.begin(),
            MatchEntry{
                .itemIndex = 0,
                .score = 1000000,
                .highlightRanges = {{0, 2}},
                .isParentNav = true,
            });
    }

    NotifyHighlightChanged();
}

void QuickSearchOverlay::NotifyHighlightChanged() {
    if (m_deepSearchMode || m_matches.empty() || m_selectedIndex >= m_matches.size() ||
        m_matches[m_selectedIndex].isParentNav) {
        return;
    }
    const size_t idx = m_matches[m_selectedIndex].itemIndex;
    if (idx < m_items.size() && m_callbacks.onHighlightItem) {
        const bool prevSuppress = m_suppressDeactivate;
        const bool wasOpen = IsOpen();
        const bool editHadFocus = (m_editHwnd && GetFocus() == m_editHwnd);
        m_suppressDeactivate = true;
        m_callbacks.onHighlightItem(m_items[idx]);
        if (wasOpen && IsOpen() && editHadFocus &&
            m_editHwnd && IsWindow(m_editHwnd) && GetFocus() != m_editHwnd) {
            SetFocus(m_editHwnd);
        }
        m_suppressDeactivate = prevSuppress;
    }
}

void QuickSearchOverlay::TriggerSelected(bool locateOnly) {
    if (m_matches.empty() || m_selectedIndex >= m_matches.size()) {
        return;
    }
    if (m_matches[m_selectedIndex].isParentNav) {
        auto cb = m_callbacks.onGoUp;
        Hide(false);
        if (cb) {
            cb();
        }
        return;
    }
    const size_t idx = m_matches[m_selectedIndex].itemIndex;
    const auto& src = m_deepSearchMode ? m_deepItems : m_items;
    if (idx >= src.size()) {
        return;
    }
    ViewItemEntry chosen;
    chosen.displayName = src[idx].displayName;
    chosen.parsingName = src[idx].parsingName;
    chosen.fullPath = src[idx].fullPath;
    chosen.isFolder = src[idx].isFolder;
    if (src[idx].absolutePidl) {
        chosen.absolutePidl = ClonePidl(src[idx].absolutePidl.get());
    }
    if (m_deepSearchMode && locateOnly && !chosen.fullPath.empty()) {
        auto cb = m_callbacks.onDeepLocatePath;
        Hide(false);
        if (cb) {
            cb(chosen.fullPath);
        }
        return;
    }
    auto cb = locateOnly ? m_callbacks.onLocateItem : m_callbacks.onActivateItem;
    Hide(false);
    if (cb) {
        cb(chosen);
    }
}

void QuickSearchOverlay::CopySelectedPath() {
    if (m_matches.empty() || m_selectedIndex >= m_matches.size()) {
        return;
    }
    if (m_matches[m_selectedIndex].isParentNav) {
        ViewItemEntry parentEntry;
        parentEntry.displayName = L"..";
        parentEntry.isFolder = true;
        if (!m_scopeFolderPath.empty()) {
            const std::wstring parentPath = std::filesystem::path(m_scopeFolderPath).parent_path().wstring();
            parentEntry.fullPath = parentPath.empty() ? m_scopeFolderPath : parentPath;
        }
        auto cb = m_callbacks.onCopyItemPath;
        Hide(true);
        if (cb) {
            cb(parentEntry);
        }
        return;
    }
    const size_t idx = m_matches[m_selectedIndex].itemIndex;
    const auto& src = m_deepSearchMode ? m_deepItems : m_items;
    if (idx >= src.size()) {
        return;
    }
    ViewItemEntry chosen;
    chosen.displayName = src[idx].displayName;
    chosen.parsingName = src[idx].parsingName;
    chosen.fullPath = src[idx].fullPath;
    chosen.isFolder = src[idx].isFolder;
    if (src[idx].absolutePidl) {
        chosen.absolutePidl = ClonePidl(src[idx].absolutePidl.get());
    }
    auto cb = m_callbacks.onCopyItemPath;
    Hide(true);
    if (cb) {
        cb(chosen);
    }
}

void QuickSearchOverlay::UpdateWindowGeometry() {
    if (!m_hwnd || !IsWindow(m_hwnd)) {
        return;
    }

    const int basePanelW = m_deepSearchMode ? kDeepPanelWidthDip : kPanelWidthDip;
    const int availW = std::max<int>(Scale(220), m_viewBoundsScreen.right - m_viewBoundsScreen.left - Scale(24));
    const int width = std::min(Scale(basePanelW), availW);
    const int rowH = Scale(kRowHeightDip);
    const int inputH = Scale(kInputBarHeightDip);

    const bool showStatusRow = m_matches.empty() && !m_query.empty();
    const size_t rows = showStatusRow ? 1 : std::min<size_t>(m_matches.size(), kMaxVisibleRows);
    const int listH = rows > 0 ? (Scale(kListPadDip) * 2 + static_cast<int>(rows) * rowH + 1) : 0;
    const int totalH = listH + inputH;

    int right = m_viewBoundsScreen.right - Scale(kRightMarginDip);
    int bottom = m_viewBoundsScreen.bottom - Scale(kBottomMarginDip);
    int left = right - width;
    int top = bottom - totalH;

    HMONITOR mon = MonitorFromRect(&m_viewBoundsScreen, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    if (GetMonitorInfoW(mon, &mi)) {
        const RECT& wa = mi.rcWork;
        if (left < wa.left + 8) left = wa.left + 8;
        if (top < wa.top + 8) top = wa.top + 8;
        if (left + width > wa.right - 8) left = wa.right - 8 - width;
        if (top + totalH > wa.bottom - 8) top = wa.bottom - 8 - totalH;
    }

    m_suppressDeactivate = true;
    SetWindowPos(
        m_hwnd,
        HWND_TOP,
        left,
        top,
        width,
        totalH,
        SWP_NOACTIVATE);

    if (m_editHwnd && IsWindow(m_editHwnd)) {
        const int inputTop = listH;
        const int editLeft = Scale(30);
        const int badgeReserve = Scale(m_deepSearchMode ? 94 : 74);
        const int editW = std::max(Scale(80), width - editLeft - badgeReserve);
        const int editH = Scale(18);
        const int editTop = inputTop + (inputH - editH) / 2;
        SetWindowPos(m_editHwnd, nullptr, editLeft, editTop, editW, editH, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    m_suppressDeactivate = false;
}

int QuickSearchOverlay::HitTestRow(POINT clientPt) const noexcept {
    if (m_matches.empty()) {
        return -1;
    }
    const size_t rows = std::min<size_t>(m_matches.size(), kMaxVisibleRows);
    const int rowH = Scale(kRowHeightDip);
    const int topPad = Scale(kListPadDip);
    const int listBottom = topPad + static_cast<int>(rows) * rowH;
    if (clientPt.y < topPad || clientPt.y >= listBottom) {
        return -1;
    }
    const int relRow = (clientPt.y - topPad) / rowH;
    const size_t idx = m_scrollOffset + static_cast<size_t>(relRow);
    return (idx < m_matches.size()) ? static_cast<int>(idx) : -1;
}

void QuickSearchOverlay::Paint(HDC hdc) {
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) {
        return;
    }

    const ThemePalette& pal = GetThemePalette();

    HDC memDc = m_backBuffer.Begin(hdc, w, h);
    if (!memDc) {
        return;
    }
    HGDIOBJ oldFont = m_font ? SelectObject(memDc, m_font.get()) : nullptr;

    FillSolidRect(memDc, rc, pal.popupBg);

    SetBkMode(memDc, TRANSPARENT);
    const int inputH = Scale(kInputBarHeightDip);
    const int inputTop = h - inputH;

    // Input bar background
    RECT inputRc{1, inputTop, w - 1, h - 1};
    FillSolidRect(memDc, inputRc, pal.popupInputBg);

    const int rowH = Scale(kRowHeightDip);
    const int topPad = Scale(kListPadDip);
    const int iconSize = Scale(16);
    const auto& srcItems = m_deepSearchMode ? m_deepItems : m_items;

    if (m_matches.empty() && !m_query.empty() && inputTop > rowH) {
        RECT emptyRc{Scale(12), topPad, w - Scale(12), topPad + rowH};
        SetTextColor(memDc, pal.textSecondary);
        std::wstring msgText;
        if (m_deepSearchMode) {
            std::wstring dq;
            TryParseDeepQuery(m_query, dq);
            if (dq.empty()) {
                msgText = Tr(L"输入关键词进行深层搜索 (/ 或 ev:)", L"Type keyword for deep search (/ or ev:)");
            } else if (m_deepSearching) {
                msgText = Tr(L"正在搜索子目录...", L"Searching...");
            } else {
                msgText = Tr(L"无匹配项", L"No matches");
            }
        } else {
            msgText = Tr(L"无匹配项", L"No matches");
        }
        DrawTextW(memDc, msgText.c_str(), static_cast<int>(msgText.size()), &emptyRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    } else if (!m_matches.empty()) {
        const size_t rows = std::min<size_t>(m_matches.size() - m_scrollOffset, kMaxVisibleRows);
        for (size_t r = 0; r < rows; ++r) {
            const size_t matchIdx = m_scrollOffset + r;
            const auto& match = m_matches[matchIdx];

            RECT rowRc{
                Scale(4),
                topPad + static_cast<int>(r) * rowH,
                w - Scale(4),
                topPad + static_cast<int>(r + 1) * rowH};

            const bool isSelected = (matchIdx == m_selectedIndex);
            const bool isHover = (static_cast<int>(matchIdx) == m_hoverRow);
            if (isSelected) {
                FillSolidRect(memDc, rowRc, pal.rowSelectBg);
                RECT accentRc{rowRc.left, rowRc.top + Scale(4), rowRc.left + Scale(3), rowRc.bottom - Scale(4)};
                FillSolidRect(memDc, accentRc, pal.accent);
            } else if (isHover) {
                FillSolidRect(memDc, rowRc, pal.rowHoverBg);
            }

            if (match.isParentNav) {
                HICON icon = m_iconCache ? m_iconCache->GetFolderIcon() : nullptr;
                int textLeft = rowRc.left + Scale(8);
                if (icon) {
                    const int iconTop = rowRc.top + (rowH - iconSize) / 2;
                    DrawIconEx(memDc, textLeft, iconTop, icon, iconSize, iconSize, 0, nullptr, DI_NORMAL);
                }
                textLeft += iconSize + Scale(8);

                const int chevLeft = rowRc.right - Scale(18);
                const int hintW = Scale(96);
                RECT nameRc{textLeft, rowRc.top, std::max(textLeft, chevLeft - hintW - Scale(6)), rowRc.bottom};
                DrawHighlightedText(
                    memDc,
                    L"..",
                    nameRc,
                    m_font.get(),
                    m_boldFont.get(),
                    pal.textPrimary,
                    pal.matchHighlightText,
                    pal.matchHighlightBg,
                    Scale(4),
                    match.highlightRanges);

                if (m_badgeFont) SelectObject(memDc, m_badgeFont.get());
                RECT hintRc{std::max(textLeft, chevLeft - hintW), rowRc.top, chevLeft - Scale(4), rowRc.bottom};
                SetTextColor(memDc, pal.textSecondary);
                const wchar_t* parentLabel = Tr(L"上一级目录", L"Parent folder");
                DrawTextW(memDc, parentLabel, -1, &hintRc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

                if (m_font) SelectObject(memDc, m_font.get());
                RECT chevRc{chevLeft, rowRc.top, rowRc.right - Scale(6), rowRc.bottom};
                SetTextColor(memDc, pal.textSecondary);
                DrawTextW(memDc, L"\u203A", 1, &chevRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                continue;
            }

            const size_t itemIdx = match.itemIndex;
            if (itemIdx >= srcItems.size()) continue;
            const auto& item = srcItems[itemIdx];

            HICON icon = nullptr;
            if (m_iconCache) {
                if (!item.fullPath.empty()) {
                    icon = m_iconCache->GetIconOrRequest(item.fullPath, m_hwnd, kMsgIconReady);
                } else if (item.isFolder) {
                    icon = m_iconCache->GetFolderIcon();
                }
            }

            int textLeft = rowRc.left + Scale(8);
            if (icon) {
                const int iconTop = rowRc.top + (rowH - iconSize) / 2;
                DrawIconEx(memDc, textLeft, iconTop, icon, iconSize, iconSize, 0, nullptr, DI_NORMAL);
            }
            textLeft += iconSize + Scale(8);

            if (m_deepSearchMode && !item.parsingName.empty()) {
                const int nameW = std::min<int>(Scale(190), (rowRc.right - textLeft) / 2);
                RECT nameRc{textLeft, rowRc.top, textLeft + nameW, rowRc.bottom};
                DrawHighlightedText(
                    memDc,
                    item.displayName,
                    nameRc,
                    m_font.get(),
                    m_boldFont.get(),
                    pal.textPrimary,
                    pal.matchHighlightText,
                    pal.matchHighlightBg,
                    Scale(4),
                    m_matches[matchIdx].highlightRanges);

                if (m_badgeFont) SelectObject(memDc, m_badgeFont.get());
                RECT subRc{nameRc.right + Scale(8), rowRc.top, rowRc.right - Scale(8), rowRc.bottom};
                SetTextColor(memDc, pal.textSecondary);
                DrawTextW(
                    memDc,
                    item.parsingName.c_str(),
                    static_cast<int>(item.parsingName.size()),
                    &subRc,
                    DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_PATH_ELLIPSIS | DT_NOPREFIX);
            } else {
                const int textRight = item.isFolder ? (rowRc.right - Scale(22)) : (rowRc.right - Scale(8));
                RECT textRc{textLeft, rowRc.top, textRight, rowRc.bottom};
                DrawHighlightedText(
                    memDc,
                    item.displayName,
                    textRc,
                    m_font.get(),
                    m_boldFont.get(),
                    pal.textPrimary,
                    pal.matchHighlightText,
                    pal.matchHighlightBg,
                    Scale(4),
                    m_matches[matchIdx].highlightRanges);
            }

            if (item.isFolder && !m_deepSearchMode) {
                if (m_font) SelectObject(memDc, m_font.get());
                RECT chevRc{rowRc.right - Scale(18), rowRc.top, rowRc.right - Scale(6), rowRc.bottom};
                SetTextColor(memDc, pal.textSecondary);
                DrawTextW(memDc, L"\u203A", 1, &chevRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }
        }
    }

    // Divider between list and input bar
    if (inputTop > 2) {
        DrawLineSolid(memDc, 1, inputTop - 1, w - 1, inputTop - 1, pal.popupDivider);
    }

    // Search icon glyph on left of input bar
    if (m_iconFont) {
        SelectObject(memDc, m_iconFont.get());
    }
    RECT searchIconRc{Scale(6), inputTop, Scale(28), h - 1};
    SetTextColor(memDc, m_deepSearchMode ? pal.accent : pal.textSecondary);
    DrawTextW(memDc, L"\uE721", 1, &searchIconRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    // Match count / Deep mode badge on right of input bar
    if (m_badgeFont) {
        SelectObject(memDc, m_badgeFont.get());
    }
    std::wstring badgeText;
    if (m_deepSearchMode) {
        if (m_deepSearching) {
            badgeText = L"...";
        } else {
            const wchar_t* tag = m_deepUsedEverything ? L"EV " : Tr(L"递归 ", L"Tree ");
            badgeText = std::wstring(tag) + std::to_wstring(m_matches.size());
        }
    } else {
        badgeText = std::to_wstring(m_matches.size()) + L" / " + std::to_wstring(m_items.size());
    }
    RECT badgeRc{w - Scale(m_deepSearchMode ? 90 : 72), inputTop, w - Scale(10), h - 1};
    SetTextColor(memDc, pal.textSecondary);
    DrawTextW(
        memDc,
        badgeText.c_str(),
        static_cast<int>(badgeText.size()),
        &badgeRc,
        DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    // Outer 1px border
    FrameSolidRect(memDc, {0, 0, w, h}, pal.popupBorder);

    m_backBuffer.End(hdc, 0, 0, w, h);

    if (oldFont) {
        SelectObject(memDc, oldFont);
    }
}

bool QuickSearchOverlay::HandleKeyMessage(const MSG& msg) {
    if (!IsOpen()) {
        return false;
    }
    if (msg.message != WM_KEYDOWN && msg.message != WM_SYSKEYDOWN) {
        return false;
    }

    const WPARAM vk = msg.wParam;
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    const bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;

    if (vk == VK_ESCAPE && !ctrl && !alt) {
        Hide(true);
        return true;
    }
    if ((vk == VK_UP && !ctrl && !alt) || (ctrl && !alt && vk == 'P')) {
        MoveSelection(-1);
        return true;
    }
    if ((vk == VK_DOWN && !ctrl && !alt) || (ctrl && !alt && vk == 'N')) {
        MoveSelection(1);
        return true;
    }
    if (vk == VK_PRIOR && !ctrl && !alt) {
        MoveSelection(-kMaxVisibleRows);
        return true;
    }
    if (vk == VK_NEXT && !ctrl && !alt) {
        MoveSelection(kMaxVisibleRows);
        return true;
    }
    if (vk == VK_TAB && !ctrl && !alt) {
        MoveSelection(shift ? -1 : 1);
        return true;
    }
    if (vk == VK_RETURN && !alt) {
        TriggerSelected(ctrl);
        return true;
    }
    if (ctrl && shift && !alt && vk == 'C') {
        CopySelectedPath();
        return true;
    }
    if (vk == VK_BACK && !ctrl && !alt && m_closeOnEmptyBackspace) {
        if (!m_editHwnd || GetWindowTextLengthW(m_editHwnd) == 0) {
            Hide(true);
            return true;
        }
    }
    return false;
}

LRESULT QuickSearchOverlay::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;

    case WM_SETFOCUS:
        if (m_editHwnd && IsWindow(m_editHwnd)) {
            SetFocus(m_editHwnd);
        }
        return 0;

    case WM_DESTROY:
        m_backBuffer.Reset();
        return 0;

    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(m_hwnd, &ps);
        Paint(hdc);
        EndPaint(m_hwnd, &ps);
        return 0;
    }

    case WM_CTLCOLOREDIT: {
        const ThemePalette& pal = GetThemePalette();
        HDC hdcEdit = reinterpret_cast<HDC>(wParam);
        SetTextColor(hdcEdit, pal.textPrimary);
        SetBkColor(hdcEdit, pal.popupInputBg);
        return reinterpret_cast<LRESULT>(m_editBgBrush.get());
    }

    case WM_TIMER:
        if (wParam == kDeepSearchDebounceTimerId) {
            KillTimer(m_hwnd, kDeepSearchDebounceTimerId);
            if (m_deepSearchMode && !m_pendingDeepQuery.empty()) {
                StartDeepSearchThread(++m_deepGeneration, m_pendingDeepQuery);
            }
            return 0;
        }
        if (wParam == kReleaseMemoryTimerId) {
            KillTimer(m_hwnd, kReleaseMemoryTimerId);
            if (!IsOpen()) {
                ReleaseMemory();
            }
            return 0;
        }
        break;

    case kMsgDeepSearchReady: {
        const uint64_t gen = static_cast<uint64_t>(wParam);
        if (gen != m_deepGeneration || !m_deepSearchMode) {
            return 0;
        }
        std::vector<DeepSearchResult> ready;
        bool usedEv = false;
        {
            std::lock_guard<std::mutex> lock(m_deepMutex);
            if (m_readyDeepGen != gen) {
                return 0;
            }
            usedEv = m_readyUsedEverything;
            ready = std::move(m_readyDeepResults);
        }
        m_deepSearching = false;
        m_deepUsedEverything = usedEv;
        m_deepItems.clear();
        m_matches.clear();
        m_selectedIndex = 0;
        m_scrollOffset = 0;

        std::wstring deepQuery;
        TryParseDeepQuery(m_query, deepQuery);
        const std::wstring dqLower = ToLowerStr(deepQuery);

        m_deepItems.reserve(ready.size());
        m_matches.reserve(ready.size());
        for (size_t i = 0; i < ready.size(); ++i) {
            ViewItemEntry entry;
            entry.displayName = std::move(ready[i].name);
            entry.parsingName = std::move(ready[i].parentDir);
            entry.fullPath = std::move(ready[i].fullPath);
            entry.isFolder = ready[i].isFolder;

            const PinyinText py = BuildPinyinText(entry.displayName);
            const FuzzyMatchResult mr = MatchWithHighlights(dqLower, ToLowerStr(entry.displayName), py, entry.isFolder);
            m_matches.push_back(MatchEntry{i, std::max(1, mr.score), mr.highlightRanges});
            m_deepItems.push_back(std::move(entry));
        }

        UpdateWindowGeometry();
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_COMMAND:
        if (HIWORD(wParam) == EN_CHANGE && reinterpret_cast<HWND>(lParam) == m_editHwnd) {
            if (!m_updatingEdit) {
                const int len = GetWindowTextLengthW(m_editHwnd);
                std::wstring text(static_cast<size_t>(std::max(0, len)), L'\0');
                if (len > 0) {
                    const int copied = GetWindowTextW(m_editHwnd, text.data(), len + 1);
                    text.resize(static_cast<size_t>(std::max(0, copied)));
                }
                m_query = std::move(text);
                Refilter();
                UpdateWindowGeometry();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return 0;
        }
        return DefWindowProcW(m_hwnd, msg, wParam, lParam);

    case kMsgIconReady:
        if (IsOpen()) {
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return 0;

    case WM_MOUSEMOVE: {
        if (!m_trackingMouse) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
            TrackMouseEvent(&tme);
            m_trackingMouse = true;
        }
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const int row = HitTestRow(pt);
        if (row != m_hoverRow) {
            const int prevRow = m_hoverRow;
            m_hoverRow = row;
            RECT clientRc{};
            GetClientRect(m_hwnd, &clientRc);
            const int w = clientRc.right - clientRc.left;
            const int rowH = Scale(kRowHeightDip);
            const int topPad = Scale(kListPadDip);
            auto invRow = [&](int matchIdx) {
                if (matchIdx < 0) return;
                const size_t um = static_cast<size_t>(matchIdx);
                if (um < m_scrollOffset || um >= m_scrollOffset + kMaxVisibleRows) return;
                const int rel = static_cast<int>(um - m_scrollOffset);
                RECT r{Scale(4), topPad + rel * rowH, w - Scale(4), topPad + (rel + 1) * rowH};
                InvalidateRect(m_hwnd, &r, FALSE);
            };
            invRow(prevRow);
            invRow(m_hoverRow);
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        m_trackingMouse = false;
        if (m_hoverRow != -1) {
            const int prevRow = m_hoverRow;
            m_hoverRow = -1;
            if (prevRow >= 0) {
                const size_t um = static_cast<size_t>(prevRow);
                if (um >= m_scrollOffset && um < m_scrollOffset + kMaxVisibleRows) {
                    RECT clientRc{};
                    GetClientRect(m_hwnd, &clientRc);
                    const int w = clientRc.right - clientRc.left;
                    const int rowH = Scale(kRowHeightDip);
                    const int topPad = Scale(kListPadDip);
                    const int rel = static_cast<int>(um - m_scrollOffset);
                    RECT r{Scale(4), topPad + rel * rowH, w - Scale(4), topPad + (rel + 1) * rowH};
                    InvalidateRect(m_hwnd, &r, FALSE);
                }
            }
        }
        return 0;

    case WM_LBUTTONDOWN: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const int row = HitTestRow(pt);
        if (row >= 0 && static_cast<size_t>(row) < m_matches.size()) {
            m_selectedIndex = static_cast<size_t>(row);
            const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            TriggerSelected(ctrl);
        } else if (m_editHwnd && IsWindow(m_editHwnd)) {
            SetFocus(m_editHwnd);
        }
        return 0;
    }

    case WM_RBUTTONUP: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const int row = HitTestRow(pt);
        if (row >= 0 && static_cast<size_t>(row) < m_matches.size()) {
            m_selectedIndex = static_cast<size_t>(row);
            TriggerSelected(true);
        }
        return 0;
    }

    case WM_MOUSEWHEEL: {
        if (m_matches.size() > kMaxVisibleRows) {
            m_wheelRemainder += GET_WHEEL_DELTA_WPARAM(wParam);
            const int steps = -m_wheelRemainder / WHEEL_DELTA;
            if (steps != 0) {
                m_wheelRemainder %= WHEEL_DELTA;
                const ptrdiff_t maxOffset = static_cast<ptrdiff_t>(m_matches.size() - kMaxVisibleRows);
                const ptrdiff_t next = std::clamp<ptrdiff_t>(
                    static_cast<ptrdiff_t>(m_scrollOffset) + steps, 0, maxOffset);
                if (static_cast<size_t>(next) != m_scrollOffset) {
                    m_scrollOffset = static_cast<size_t>(next);
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
            }
        }
        return 0;
    }

    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE && !m_suppressDeactivate) {
            Hide(false);
        }
        return 0;

    default:
        break;
    }
    return DefWindowProcW(m_hwnd, msg, wParam, lParam);
}

}  // namespace etab
