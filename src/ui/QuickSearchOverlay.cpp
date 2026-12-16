#include "ui/QuickSearchOverlay.h"

#include <windowsx.h>

#include <algorithm>
#include <cstdint>
#include <cwctype>

namespace etab {
namespace {

constexpr wchar_t kQuickSearchClassName[] = L"EtabQuickSearchOverlay";
constexpr UINT kMsgIconReady = WM_APP + 24;

constexpr int kPanelWidthDip = 340;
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

bool IsBoundaryChar(wchar_t ch) noexcept {
    return ch == L' ' || ch == L'_' || ch == L'-' || ch == L'.' ||
           ch == L'(' || ch == L'[' || ch == L'/' || ch == L'\\';
}

char Gb2312InitialForChar(wchar_t ch) noexcept {
    if (ch < 0x4E00 || ch > 0x9FFF) {
        return '\0';
    }
    char gb[4]{};
    const int bytes = WideCharToMultiByte(936, 0, &ch, 1, gb, sizeof(gb), nullptr, nullptr);
    if (bytes != 2) {
        return '\0';
    }
    const uint16_t code =
        (static_cast<uint16_t>(static_cast<uint8_t>(gb[0])) << 8) |
        static_cast<uint16_t>(static_cast<uint8_t>(gb[1]));

    struct Boundary {
        uint16_t minCode;
        char letter;
    };
    static constexpr Boundary kBoundaries[] = {
        {0xB0A1, 'a'}, {0xB0C5, 'b'}, {0xB2C1, 'c'}, {0xB4EE, 'd'},
        {0xB6EA, 'e'}, {0xB7A2, 'f'}, {0xB8C1, 'g'}, {0xB9FE, 'h'},
        {0xBBF7, 'j'}, {0xBFA6, 'k'}, {0xC0AC, 'l'}, {0xC2E8, 'm'},
        {0xC4C3, 'n'}, {0xC5B6, 'o'}, {0xC5BE, 'p'}, {0xC6DA, 'q'},
        {0xC8BB, 'r'}, {0xC8F6, 's'}, {0xCBFA, 't'}, {0xCDDA, 'w'},
        {0xCEF4, 'x'}, {0xD1B9, 'y'}, {0xD4D1, 'z'},
    };

    if (code < 0xB0A1 || code > 0xD7F9) {
        return '\0';
    }
    for (size_t i = std::size(kBoundaries); i-- > 0;) {
        if (code >= kBoundaries[i].minCode) {
            return kBoundaries[i].letter;
        }
    }
    return '\0';
}

int ScoreSingleToken(std::wstring_view token, std::wstring_view target) noexcept {
    if (token.empty()) {
        return 1;
    }
    const size_t pos = target.find(token);
    if (pos != std::wstring_view::npos) {
        if (pos == 0) {
            return 1000;
        }
        if (IsBoundaryChar(target[pos - 1])) {
            return 700 - static_cast<int>(std::min<size_t>(pos, 200));
        }
        return 500 - static_cast<int>(std::min<size_t>(pos, 300));
    }

    // Ordered subsequence match
    size_t ti = 0;
    size_t firstIdx = std::wstring_view::npos;
    size_t lastIdx = 0;
    for (size_t i = 0; i < target.size() && ti < token.size(); ++i) {
        if (target[i] == token[ti]) {
            if (firstIdx == std::wstring_view::npos) {
                firstIdx = i;
            }
            lastIdx = i;
            ++ti;
        }
    }
    if (ti == token.size() && firstIdx != std::wstring_view::npos) {
        const size_t span = lastIdx - firstIdx + 1;
        return 250 - static_cast<int>(std::min<size_t>(span, 200));
    }
    return 0;
}

}  // namespace

QuickSearchOverlay::~QuickSearchOverlay() {
    if (m_hwnd && IsWindow(m_hwnd)) {
        DestroyWindow(m_hwnd);
    }
    m_hwnd = nullptr;
    m_editHwnd = nullptr;
}

int QuickSearchOverlay::Scale(int dip) const noexcept {
    return MulDiv(dip, static_cast<int>(m_dpi), 96);
}

std::wstring QuickSearchOverlay::BuildPinyinInitials(std::wstring_view text) {
    std::wstring out;
    out.reserve(text.size());
    for (wchar_t ch : text) {
        if (ch < 0x80) {
            out.push_back(static_cast<wchar_t>(std::towlower(ch)));
            continue;
        }
        const char initial = Gb2312InitialForChar(ch);
        if (initial != '\0') {
            out.push_back(static_cast<wchar_t>(initial));
        } else {
            out.push_back(static_cast<wchar_t>(std::towlower(ch)));
        }
    }
    return out;
}

int QuickSearchOverlay::ScoreMatch(std::wstring_view queryLower,
                                   std::wstring_view nameLower,
                                   std::wstring_view pinyinLower,
                                   bool isFolder) {
    size_t start = 0;
    while (start < queryLower.size() && std::iswspace(queryLower[start])) {
        ++start;
    }
    size_t end = queryLower.size();
    while (end > start && std::iswspace(queryLower[end - 1])) {
        --end;
    }
    if (start >= end) {
        return isFolder ? 2 : 1;
    }

    int totalScore = 0;
    size_t i = start;
    while (i < end) {
        while (i < end && std::iswspace(queryLower[i])) {
            ++i;
        }
        if (i >= end) {
            break;
        }
        size_t j = i;
        while (j < end && !std::iswspace(queryLower[j])) {
            ++j;
        }
        const std::wstring_view token = queryLower.substr(i, j - i);
        const int nameScore = ScoreSingleToken(token, nameLower);
        const int pinyinScore = pinyinLower.empty() ? 0 : ScoreSingleToken(token, pinyinLower);
        const int best = std::max(nameScore, pinyinScore > 0 ? pinyinScore - 10 : 0);
        if (best <= 0) {
            return 0;
        }
        totalScore += best;
        i = j;
    }

    // Gentle tie-breakers: shorter names and folders rank slightly higher.
    totalScore += isFolder ? 8 : 0;
    totalScore -= static_cast<int>(std::min<size_t>(nameLower.size(), 60)) / 4;
    return std::max(1, totalScore);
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
                              QuickSearchCallbacks callbacks) {
    if (!ownerHwnd || !IsWindow(ownerHwnd)) {
        return false;
    }

    m_ownerHwnd = ownerHwnd;
    m_dpi = dpi ? dpi : 96;
    m_viewBoundsScreen = viewBoundsScreen;
    m_iconCache = iconCache;
    m_closeOnEmptyBackspace = closeOnEmptyBackspace;
    m_callbacks = std::move(callbacks);
    m_hoverRow = -1;

    m_items = std::move(items);
    m_itemMeta.clear();
    m_itemMeta.reserve(m_items.size());
    for (const auto& item : m_items) {
        m_itemMeta.push_back(IndexedItemMeta{
            .lowerName = ToLowerStr(item.displayName),
            .pinyinInitials = BuildPinyinInitials(item.displayName),
        });
    }

    const HINSTANCE hInst = GetModuleHandleW(nullptr);
    EnsureClassRegistered(hInst);
    if (!m_editBgBrush) {
        m_editBgBrush.reset(CreateSolidBrush(RGB(249, 250, 252)));
    }
    RebuildFonts();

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

void QuickSearchOverlay::Hide(bool restoreViewFocus) {
    const bool wasOpen = IsOpen();
    m_suppressDeactivate = true;
    m_trackingMouse = false;
    m_hoverRow = -1;
    if (m_hwnd && IsWindow(m_hwnd) && IsWindowVisible(m_hwnd)) {
        ShowWindow(m_hwnd, SW_HIDE);
    }
    m_suppressDeactivate = false;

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
    if (m_selectedIndex < m_matches.size()) {
        const size_t idx = m_matches[m_selectedIndex].itemIndex;
        if (idx < m_items.size()) {
            return m_items[idx].displayName;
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

void QuickSearchOverlay::Refilter() {
    m_matches.clear();
    m_selectedIndex = 0;
    m_scrollOffset = 0;

    const std::wstring queryLower = ToLowerStr(m_query);
    for (size_t i = 0; i < m_items.size(); ++i) {
        const int score = ScoreMatch(
            queryLower,
            m_itemMeta[i].lowerName,
            m_itemMeta[i].pinyinInitials,
            m_items[i].isFolder);
        if (score > 0) {
            m_matches.push_back(MatchEntry{i, score});
        }
    }

    std::stable_sort(m_matches.begin(), m_matches.end(), [&](const MatchEntry& a, const MatchEntry& b) {
        if (a.score != b.score) {
            return a.score > b.score;
        }
        return m_itemMeta[a.itemIndex].lowerName < m_itemMeta[b.itemIndex].lowerName;
    });

    NotifyHighlightChanged();
}

void QuickSearchOverlay::NotifyHighlightChanged() {
    if (m_matches.empty() || m_selectedIndex >= m_matches.size()) {
        return;
    }
    const size_t idx = m_matches[m_selectedIndex].itemIndex;
    if (idx < m_items.size() && m_callbacks.onHighlightItem) {
        m_callbacks.onHighlightItem(m_items[idx]);
    }
}

void QuickSearchOverlay::TriggerSelected(bool locateOnly) {
    if (m_matches.empty() || m_selectedIndex >= m_matches.size()) {
        return;
    }
    const size_t idx = m_matches[m_selectedIndex].itemIndex;
    if (idx >= m_items.size()) {
        return;
    }
    ViewItemEntry chosen = std::move(m_items[idx]);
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
    const size_t idx = m_matches[m_selectedIndex].itemIndex;
    if (idx >= m_items.size()) {
        return;
    }
    ViewItemEntry chosen = std::move(m_items[idx]);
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

    const int availW = std::max<int>(Scale(220), m_viewBoundsScreen.right - m_viewBoundsScreen.left - Scale(24));
    const int width = std::min(Scale(kPanelWidthDip), availW);
    const int rowH = Scale(kRowHeightDip);
    const int inputH = Scale(kInputBarHeightDip);

    const bool showEmptyHint = m_matches.empty() && !m_query.empty();
    const size_t rows = showEmptyHint ? 1 : std::min<size_t>(m_matches.size(), kMaxVisibleRows);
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
        const int badgeReserve = Scale(68);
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

    HDC memDc = CreateCompatibleDC(hdc);
    HBITMAP memBmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ oldBmp = SelectObject(memDc, memBmp);
    HGDIOBJ oldFont = m_font ? SelectObject(memDc, m_font.get()) : nullptr;

    HBRUSH bgBrush = CreateSolidBrush(RGB(255, 255, 255));
    FillRect(memDc, &rc, bgBrush);
    DeleteObject(bgBrush);

    SetBkMode(memDc, TRANSPARENT);
    const int inputH = Scale(kInputBarHeightDip);
    const int inputTop = h - inputH;

    // Input bar background
    RECT inputRc{1, inputTop, w - 1, h - 1};
    HBRUSH inputBg = CreateSolidBrush(RGB(249, 250, 252));
    FillRect(memDc, &inputRc, inputBg);
    DeleteObject(inputBg);

    // Result rows (above input bar)
    const int rowH = Scale(kRowHeightDip);
    const int topPad = Scale(kListPadDip);
    const int iconSize = Scale(16);

    if (m_matches.empty() && !m_query.empty() && inputTop > rowH) {
        RECT emptyRc{Scale(12), topPad, w - Scale(12), topPad + rowH};
        SetTextColor(memDc, RGB(128, 134, 142));
        DrawTextW(memDc, L"无匹配项", -1, &emptyRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    } else if (!m_matches.empty()) {
        const size_t rows = std::min<size_t>(m_matches.size() - m_scrollOffset, kMaxVisibleRows);
        for (size_t r = 0; r < rows; ++r) {
            const size_t matchIdx = m_scrollOffset + r;
            const size_t itemIdx = m_matches[matchIdx].itemIndex;
            const auto& item = m_items[itemIdx];

            RECT rowRc{
                Scale(4),
                topPad + static_cast<int>(r) * rowH,
                w - Scale(4),
                topPad + static_cast<int>(r + 1) * rowH};

            const bool isSelected = (matchIdx == m_selectedIndex);
            const bool isHover = (static_cast<int>(matchIdx) == m_hoverRow);
            if (isSelected) {
                HBRUSH selBr = CreateSolidBrush(RGB(229, 241, 255));
                FillRect(memDc, &rowRc, selBr);
                DeleteObject(selBr);

                RECT accentRc{rowRc.left, rowRc.top + Scale(4), rowRc.left + Scale(3), rowRc.bottom - Scale(4)};
                HBRUSH accBr = CreateSolidBrush(RGB(0, 103, 192));
                FillRect(memDc, &accentRc, accBr);
                DeleteObject(accBr);
            } else if (isHover) {
                HBRUSH hovBr = CreateSolidBrush(RGB(242, 245, 249));
                FillRect(memDc, &rowRc, hovBr);
                DeleteObject(hovBr);
            }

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

            const int textRight = item.isFolder ? (rowRc.right - Scale(22)) : (rowRc.right - Scale(8));
            RECT textRc{textLeft, rowRc.top, textRight, rowRc.bottom};
            SetTextColor(memDc, RGB(32, 33, 36));
            DrawTextW(
                memDc,
                item.displayName.c_str(),
                static_cast<int>(item.displayName.size()),
                &textRc,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

            if (item.isFolder) {
                RECT chevRc{rowRc.right - Scale(18), rowRc.top, rowRc.right - Scale(6), rowRc.bottom};
                SetTextColor(memDc, RGB(128, 134, 142));
                DrawTextW(memDc, L"\u203A", 1, &chevRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }
        }
    }

    // Divider between list and input bar
    if (inputTop > 2) {
        HPEN divPen = CreatePen(PS_SOLID, 1, RGB(224, 227, 232));
        HGDIOBJ prevPen = SelectObject(memDc, divPen);
        MoveToEx(memDc, 1, inputTop - 1, nullptr);
        LineTo(memDc, w - 1, inputTop - 1);
        SelectObject(memDc, prevPen);
        DeleteObject(divPen);
    }

    // Search icon glyph on left of input bar
    if (m_iconFont) {
        SelectObject(memDc, m_iconFont.get());
    }
    RECT searchIconRc{Scale(6), inputTop, Scale(28), h - 1};
    SetTextColor(memDc, RGB(95, 99, 104));
    DrawTextW(memDc, L"\uE721", 1, &searchIconRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    // Match count badge on right of input bar
    if (m_badgeFont) {
        SelectObject(memDc, m_badgeFont.get());
    }
    const std::wstring badgeText =
        std::to_wstring(m_matches.size()) + L" / " + std::to_wstring(m_items.size());
    RECT badgeRc{w - Scale(66), inputTop, w - Scale(10), h - 1};
    SetTextColor(memDc, RGB(128, 134, 142));
    DrawTextW(
        memDc,
        badgeText.c_str(),
        static_cast<int>(badgeText.size()),
        &badgeRc,
        DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    // Outer 1px border
    HPEN borderPen = CreatePen(PS_SOLID, 1, RGB(190, 195, 204));
    HGDIOBJ prevPen = SelectObject(memDc, borderPen);
    HGDIOBJ prevBr = SelectObject(memDc, GetStockObject(NULL_BRUSH));
    Rectangle(memDc, 0, 0, w, h);
    SelectObject(memDc, prevBr);
    SelectObject(memDc, prevPen);
    DeleteObject(borderPen);

    BitBlt(hdc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);

    if (oldFont) {
        SelectObject(memDc, oldFont);
    }
    SelectObject(memDc, oldBmp);
    DeleteObject(memBmp);
    DeleteDC(memDc);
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

    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(m_hwnd, &ps);
        Paint(hdc);
        EndPaint(m_hwnd, &ps);
        return 0;
    }

    case WM_CTLCOLOREDIT: {
        HDC hdcEdit = reinterpret_cast<HDC>(wParam);
        SetTextColor(hdcEdit, RGB(32, 33, 36));
        SetBkColor(hdcEdit, RGB(249, 250, 252));
        return reinterpret_cast<LRESULT>(m_editBgBrush.get());
    }

    case WM_COMMAND:
        if (HIWORD(wParam) == EN_CHANGE && reinterpret_cast<HWND>(lParam) == m_editHwnd) {
            if (!m_updatingEdit) {
                const int len = GetWindowTextLengthW(m_editHwnd);
                std::wstring text(static_cast<size_t>(std::max(0, len)), L'\0');
                if (len > 0) {
                    GetWindowTextW(m_editHwnd, text.data(), len + 1);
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
            m_hoverRow = row;
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        m_trackingMouse = false;
        if (m_hoverRow != -1) {
            m_hoverRow = -1;
            InvalidateRect(m_hwnd, nullptr, FALSE);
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
            const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            const size_t maxOffset = m_matches.size() - kMaxVisibleRows;
            if (delta < 0 && m_scrollOffset < maxOffset) {
                ++m_scrollOffset;
                InvalidateRect(m_hwnd, nullptr, FALSE);
            } else if (delta > 0 && m_scrollOffset > 0) {
                --m_scrollOffset;
                InvalidateRect(m_hwnd, nullptr, FALSE);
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
        return DefWindowProcW(m_hwnd, msg, wParam, lParam);
    }
}

}  // namespace etab
