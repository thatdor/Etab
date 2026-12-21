#include "ui/CommandPaletteOverlay.h"

#include "app/I18n.h"
#include "ui/Theme.h"

#include <windowsx.h>

#include <algorithm>
#include <cwctype>

namespace etab {
namespace {

constexpr wchar_t kPaletteClassName[] = L"EtabCommandPalette";
constexpr int kPanelWidthDip = 520;
constexpr int kInputHeightDip = 38;
constexpr int kRowHeightDip = 38;
constexpr int kMaxVisibleRows = 9;
constexpr int kListPadDip = 4;

std::wstring ToLowerStr(std::wstring_view sv) {
    std::wstring out(sv);
    for (auto& ch : out) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    return out;
}

void DrawHighlightedTitle(HDC hdc,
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

CommandPaletteOverlay::~CommandPaletteOverlay() {
    m_backBuffer.Reset();
    if (m_hwnd && IsWindow(m_hwnd)) {
        DestroyWindow(m_hwnd);
    }
    m_hwnd = nullptr;
    m_editHwnd = nullptr;
}

int CommandPaletteOverlay::Scale(int dip) const noexcept {
    return MulDiv(dip, static_cast<int>(m_dpi), 96);
}

void CommandPaletteOverlay::EnsureClassRegistered(HINSTANCE hInst) {
    static bool s_registered = false;
    if (s_registered) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DROPSHADOW | CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = &CommandPaletteOverlay::WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kPaletteClassName;
    if (RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
        s_registered = true;
    }
}

LRESULT CALLBACK CommandPaletteOverlay::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        auto* self = static_cast<CommandPaletteOverlay*>(cs->lpCreateParams);
        self->m_hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }

    auto* self = reinterpret_cast<CommandPaletteOverlay*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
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

void CommandPaletteOverlay::RebuildFonts() {
    LOGFONTW lf{};
    lf.lfHeight = -MulDiv(10, static_cast<int>(m_dpi), 72);
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(lf.lfFaceName, L"Segoe UI");
    m_font.reset(CreateFontIndirectW(&lf));

    lf.lfWeight = FW_SEMIBOLD;
    m_boldFont.reset(CreateFontIndirectW(&lf));

    lf.lfWeight = FW_NORMAL;
    lf.lfHeight = -MulDiv(8, static_cast<int>(m_dpi), 72);
    m_subFont.reset(CreateFontIndirectW(&lf));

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

bool CommandPaletteOverlay::Show(HWND ownerHwnd,
                                 const RECT& mainWindowScreenRect,
                                 UINT dpi,
                                 bool commandMode,
                                 std::vector<PaletteItem> jumpItems,
                                 std::vector<PaletteItem> commandItems,
                                 std::function<void(bool restoreFocus)> onDismissed) {
    if (!ownerHwnd || !IsWindow(ownerHwnd)) {
        return false;
    }

    m_ownerHwnd = ownerHwnd;
    m_anchorScreenRect = mainWindowScreenRect;
    const UINT effectiveDpi = dpi ? dpi : 96;
    const bool dpiChanged = (m_dpi != effectiveDpi);
    m_dpi = effectiveDpi;
    m_startInCommandMode = commandMode;
    m_onDismissed = std::move(onDismissed);
    m_hoverRow = -1;

    auto indexList = [](std::vector<PaletteItem>& items, std::vector<IndexedEntry>& out) {
        out.clear();
        out.reserve(items.size());
        for (auto& it : items) {
            IndexedEntry e;
            e.titleLower = ToLowerStr(it.title);
            e.subtitleLower = ToLowerStr(it.subtitle);
            e.keywordsLower = ToLowerStr(it.keywords);
            e.titlePinyin = BuildPinyinText(it.title);
            e.subtitlePinyin = BuildPinyinText(it.subtitle);
            e.item = std::move(it);
            out.push_back(std::move(e));
        }
    };
    indexList(jumpItems, m_jumpEntries);
    indexList(commandItems, m_cmdEntries);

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
            kPaletteClassName,
            L"",
            WS_POPUP | WS_CLIPSIBLINGS | WS_CLIPCHILDREN,
            0,
            0,
            Scale(kPanelWidthDip),
            Scale(kInputHeightDip),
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
    m_query = commandMode ? L">" : L"";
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

void CommandPaletteOverlay::Hide(bool restoreFocus) {
    const bool wasOpen = IsOpen();
    m_suppressDeactivate = true;
    m_trackingMouse = false;
    m_hoverRow = -1;
    m_wheelRemainder = 0;
    if (m_hwnd && IsWindow(m_hwnd) && IsWindowVisible(m_hwnd)) {
        ShowWindow(m_hwnd, SW_HIDE);
    }
    m_suppressDeactivate = false;
    std::vector<IndexedEntry>{}.swap(m_jumpEntries);
    std::vector<IndexedEntry>{}.swap(m_cmdEntries);
    std::vector<MatchEntry>{}.swap(m_matches);
    m_backBuffer.Reset();

    if (wasOpen && m_onDismissed) {
        auto cb = m_onDismissed;
        cb(restoreFocus);
    }
}

void CommandPaletteOverlay::Reposition(const RECT& mainWindowScreenRect, UINT dpi) {
    m_anchorScreenRect = mainWindowScreenRect;
    if (dpi != 0 && m_dpi != dpi) {
        m_dpi = dpi;
        RebuildFonts();
    }
    if (IsOpen()) {
        UpdateWindowGeometry();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

bool CommandPaletteOverlay::IsOpen() const noexcept {
    return m_hwnd && IsWindow(m_hwnd) && IsWindowVisible(m_hwnd);
}

void CommandPaletteOverlay::SetQueryForTest(const std::wstring& query) {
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

std::wstring CommandPaletteOverlay::SelectedTitle() const {
    const auto& src = m_activeCommandMode ? m_cmdEntries : m_jumpEntries;
    if (m_selectedIndex < m_matches.size()) {
        const size_t idx = m_matches[m_selectedIndex].entryIdx;
        if (idx < src.size()) {
            return src[idx].item.title;
        }
    }
    return {};
}

void CommandPaletteOverlay::Refilter() {
    m_matches.clear();
    m_selectedIndex = 0;
    m_scrollOffset = 0;

    std::wstring effectiveQuery = m_query;
    size_t lead = 0;
    while (lead < effectiveQuery.size() && std::iswspace(effectiveQuery[lead])) {
        ++lead;
    }
    if (lead < effectiveQuery.size() && effectiveQuery[lead] == L'>') {
        m_activeCommandMode = true;
        effectiveQuery = effectiveQuery.substr(lead + 1);
    } else {
        m_activeCommandMode = m_startInCommandMode && m_query.empty();
    }

    const auto& src = m_activeCommandMode ? m_cmdEntries : m_jumpEntries;
    const std::wstring qLower = ToLowerStr(effectiveQuery);

    for (size_t i = 0; i < src.size(); ++i) {
        const auto& e = src[i];
        const FuzzyMatchResult titleMatch = MatchWithHighlights(qLower, e.titleLower, e.titlePinyin, false);
        if (titleMatch.score > 0) {
            m_matches.push_back(MatchEntry{i, titleMatch.score + 20, titleMatch.highlightRanges});
            continue;
        }
        if (!e.subtitleLower.empty()) {
            const FuzzyMatchResult subMatch = MatchWithHighlights(qLower, e.subtitleLower, e.subtitlePinyin, false);
            if (subMatch.score > 0) {
                m_matches.push_back(MatchEntry{i, std::max(1, subMatch.score / 2), {}});
                continue;
            }
        }
        if (!e.keywordsLower.empty()) {
            const int kwScore = ScoreFuzzyMatch(qLower, e.keywordsLower, L"", false);
            if (kwScore > 0) {
                m_matches.push_back(MatchEntry{i, std::max(1, kwScore / 2), {}});
            }
        }
    }

    if (!qLower.empty()) {
        std::stable_sort(m_matches.begin(), m_matches.end(), [&](const MatchEntry& a, const MatchEntry& b) {
            if (a.score != b.score) {
                return a.score > b.score;
            }
            return src[a.entryIdx].titleLower < src[b.entryIdx].titleLower;
        });
    }
}

void CommandPaletteOverlay::UpdateWindowGeometry() {
    if (!m_hwnd || !IsWindow(m_hwnd)) {
        return;
    }

    const int anchorW = std::max<int>(Scale(320), m_anchorScreenRect.right - m_anchorScreenRect.left);
    const int width = std::min(Scale(kPanelWidthDip), anchorW - Scale(32));
    const int inputH = Scale(kInputHeightDip);
    const int rowH = Scale(kRowHeightDip);

    const bool showEmpty = m_matches.empty();
    const size_t rows = showEmpty ? 1 : std::min<size_t>(m_matches.size(), kMaxVisibleRows);
    const int listH = Scale(kListPadDip) * 2 + static_cast<int>(rows) * rowH + 1;
    const int totalH = inputH + listH;

    int left = m_anchorScreenRect.left + (anchorW - width) / 2;
    int top = m_anchorScreenRect.top + Scale(44);

    HMONITOR mon = MonitorFromRect(&m_anchorScreenRect, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    if (GetMonitorInfoW(mon, &mi)) {
        const RECT& wa = mi.rcWork;
        if (left < wa.left + 8) left = wa.left + 8;
        if (top < wa.top + 8) top = wa.top + 8;
        if (left + width > wa.right - 8) left = wa.right - 8 - width;
        if (top + totalH > wa.bottom - 8) top = wa.bottom - 8 - totalH;
    }

    m_suppressDeactivate = true;
    SetWindowPos(m_hwnd, HWND_TOP, left, top, width, totalH, SWP_NOACTIVATE);

    if (m_editHwnd && IsWindow(m_editHwnd)) {
        const int editLeft = Scale(34);
        const int badgeReserve = Scale(88);
        const int editW = std::max(Scale(80), width - editLeft - badgeReserve);
        const int editH = Scale(20);
        const int editTop = (inputH - editH) / 2;
        SetWindowPos(m_editHwnd, nullptr, editLeft, editTop, editW, editH, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    m_suppressDeactivate = false;
}

void CommandPaletteOverlay::MoveSelection(int delta) {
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
}

void CommandPaletteOverlay::TriggerSelected() {
    if (m_matches.empty() || m_selectedIndex >= m_matches.size()) {
        return;
    }
    const auto& src = m_activeCommandMode ? m_cmdEntries : m_jumpEntries;
    const size_t idx = m_matches[m_selectedIndex].entryIdx;
    if (idx >= src.size()) {
        return;
    }
    auto action = src[idx].item.action;
    Hide(false);
    if (action) {
        action();
    }
}

int CommandPaletteOverlay::HitTestRow(POINT clientPt) const noexcept {
    if (m_matches.empty()) {
        return -1;
    }
    const int listTop = Scale(kInputHeightDip) + Scale(kListPadDip);
    const int rowH = Scale(kRowHeightDip);
    const size_t rows = std::min<size_t>(m_matches.size(), kMaxVisibleRows);
    const int listBottom = listTop + static_cast<int>(rows) * rowH;
    if (clientPt.y < listTop || clientPt.y >= listBottom) {
        return -1;
    }
    const int rel = (clientPt.y - listTop) / rowH;
    const size_t idx = m_scrollOffset + static_cast<size_t>(rel);
    return (idx < m_matches.size()) ? static_cast<int>(idx) : -1;
}

void CommandPaletteOverlay::Paint(HDC hdc) {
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
    const int inputH = Scale(kInputHeightDip);

    // Top input bar
    RECT inputRc{1, 1, w - 1, inputH};
    FillSolidRect(memDc, inputRc, pal.popupInputBg);

    if (m_iconFont) SelectObject(memDc, m_iconFont.get());
    RECT iconRc{Scale(8), 1, Scale(30), inputH};
    SetTextColor(memDc, pal.accent);
    DrawTextW(memDc, m_activeCommandMode ? L"\uE756" : L"\uE721", 1, &iconRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    if (m_subFont) SelectObject(memDc, m_subFont.get());
    const wchar_t* modeLabel = m_activeCommandMode ? Tr(L"命令模式", L"Commands") : Tr(L"快速跳转", L"Quick Jump");
    RECT modeRc{w - Scale(86), 1, w - Scale(10), inputH};
    SetTextColor(memDc, pal.textSecondary);
    DrawTextW(memDc, modeLabel, -1, &modeRc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    DrawLineSolid(memDc, 1, inputH, w - 1, inputH, pal.popupDivider);

    const int listTop = inputH + Scale(kListPadDip);
    const int rowH = Scale(kRowHeightDip);
    const auto& src = m_activeCommandMode ? m_cmdEntries : m_jumpEntries;

    if (m_matches.empty()) {
        if (m_font) SelectObject(memDc, m_font.get());
        RECT emptyRc{Scale(14), listTop, w - Scale(14), listTop + rowH};
        SetTextColor(memDc, pal.textSecondary);
        DrawTextW(memDc, Tr(L"无匹配项", L"No matching items"), -1, &emptyRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    } else {
        const size_t rows = std::min<size_t>(m_matches.size() - m_scrollOffset, kMaxVisibleRows);
        for (size_t r = 0; r < rows; ++r) {
            const size_t matchIdx = m_scrollOffset + r;
            const size_t entryIdx = m_matches[matchIdx].entryIdx;
            if (entryIdx >= src.size()) continue;
            const auto& item = src[entryIdx].item;

            RECT rowRc{
                Scale(4),
                listTop + static_cast<int>(r) * rowH,
                w - Scale(4),
                listTop + static_cast<int>(r + 1) * rowH};

            const bool isSelected = (matchIdx == m_selectedIndex);
            const bool isHover = (static_cast<int>(matchIdx) == m_hoverRow);
            if (isSelected) {
                FillSolidRect(memDc, rowRc, pal.rowSelectBg);
                RECT accRc{rowRc.left, rowRc.top + Scale(5), rowRc.left + Scale(3), rowRc.bottom - Scale(5)};
                FillSolidRect(memDc, accRc, pal.accent);
            } else if (isHover) {
                FillSolidRect(memDc, rowRc, pal.rowHoverBg);
            }

            // Category badge on left
            int textLeft = rowRc.left + Scale(10);
            if (!item.category.empty()) {
                if (m_subFont) SelectObject(memDc, m_subFont.get());
                RECT catCalc{};
                DrawTextW(memDc, item.category.c_str(), static_cast<int>(item.category.size()), &catCalc,
                          DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
                const int catW = std::max(Scale(44), static_cast<int>(catCalc.right - catCalc.left) + Scale(12));
                RECT catRc{textLeft, rowRc.top + Scale(8), textLeft + catW, rowRc.bottom - Scale(8)};
                FillSolidRect(memDc, catRc, pal.addrBg);
                SetTextColor(memDc, pal.accent);
                DrawTextW(memDc, item.category.c_str(), static_cast<int>(item.category.size()), &catRc,
                          DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                textLeft = catRc.right + Scale(8);
            }

            int textRight = rowRc.right - Scale(10);
            if (!item.shortcut.empty()) {
                if (m_subFont) SelectObject(memDc, m_subFont.get());
                RECT scCalc{};
                DrawTextW(memDc, item.shortcut.c_str(), static_cast<int>(item.shortcut.size()), &scCalc,
                          DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
                const int scW = (scCalc.right - scCalc.left) + Scale(12);
                RECT scRc{textRight - scW, rowRc.top + Scale(8), textRight, rowRc.bottom - Scale(8)};
                FillSolidRect(memDc, scRc, pal.addrBg);
                SetTextColor(memDc, pal.textSecondary);
                DrawTextW(memDc, item.shortcut.c_str(), static_cast<int>(item.shortcut.size()), &scRc,
                          DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                textRight = scRc.left - Scale(8);
            }

            if (item.subtitle.empty()) {
                RECT titleRc{textLeft, rowRc.top, textRight, rowRc.bottom};
                DrawHighlightedTitle(
                    memDc, item.title, titleRc, m_font.get(), m_boldFont.get(),
                    pal.textPrimary, pal.matchHighlightText, pal.matchHighlightBg,
                    Scale(2),
                    m_matches[matchIdx].highlightRanges);
            } else {
                const int midY = rowRc.top + Scale(20);
                RECT titleRc{textLeft, rowRc.top + Scale(2), textRight, midY};
                DrawHighlightedTitle(
                    memDc, item.title, titleRc, m_font.get(), m_boldFont.get(),
                    pal.textPrimary, pal.matchHighlightText, pal.matchHighlightBg,
                    Scale(2),
                    m_matches[matchIdx].highlightRanges);

                if (m_subFont) SelectObject(memDc, m_subFont.get());
                RECT subRc{textLeft, midY, textRight, rowRc.bottom - Scale(2)};
                SetTextColor(memDc, pal.textSecondary);
                DrawTextW(memDc, item.subtitle.c_str(), static_cast<int>(item.subtitle.size()), &subRc,
                          DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_PATH_ELLIPSIS | DT_NOPREFIX);
            }
        }
    }

    FrameSolidRect(memDc, {0, 0, w, h}, pal.popupBorder);

    m_backBuffer.End(hdc, 0, 0, w, h);
    if (oldFont) SelectObject(memDc, oldFont);
}

bool CommandPaletteOverlay::HandleKeyMessage(const MSG& msg) {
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
    if ((vk == VK_UP && !ctrl && !alt) || (ctrl && !alt && vk == 'P' && !shift)) {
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
    if (vk == VK_RETURN && !ctrl && !alt) {
        TriggerSelected();
        return true;
    }
    return false;
}

LRESULT CommandPaletteOverlay::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;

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
        break;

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
            const int listTop = Scale(kInputHeightDip) + Scale(kListPadDip);
            const int rowH = Scale(kRowHeightDip);
            auto invRow = [&](int matchIdx) {
                if (matchIdx < 0) return;
                const size_t um = static_cast<size_t>(matchIdx);
                if (um < m_scrollOffset || um >= m_scrollOffset + kMaxVisibleRows) return;
                const int rel = static_cast<int>(um - m_scrollOffset);
                RECT r{Scale(4), listTop + rel * rowH, w - Scale(4), listTop + (rel + 1) * rowH};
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
                    const int listTop = Scale(kInputHeightDip) + Scale(kListPadDip);
                    const int rowH = Scale(kRowHeightDip);
                    const int rel = static_cast<int>(um - m_scrollOffset);
                    RECT r{Scale(4), listTop + rel * rowH, w - Scale(4), listTop + (rel + 1) * rowH};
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
            TriggerSelected();
        } else if (m_editHwnd && IsWindow(m_editHwnd)) {
            SetFocus(m_editHwnd);
        }
        return 0;
    }

    case WM_MOUSEWHEEL:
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
