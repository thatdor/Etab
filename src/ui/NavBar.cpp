#include "ui/NavBar.h"

#include "app/I18n.h"
#include "ui/Theme.h"

#include <commctrl.h>
#include <windowsx.h>

#include <algorithm>
#include <array>

namespace etab {
namespace {

constexpr wchar_t kNavBarClassName[] = L"EtabNavBar";
constexpr int kBaseHeightDip = 36;
constexpr UINT_PTR kEditSubclassId = 1;

constexpr wchar_t kGlyphBack[] = L"\uE72B";
constexpr wchar_t kGlyphForward[] = L"\uE72A";
constexpr wchar_t kGlyphRecent[] = L"\uE70D";
constexpr wchar_t kGlyphUp[] = L"\uE74A";
constexpr wchar_t kGlyphRefresh[] = L"\uE72C";
constexpr wchar_t kGlyphNewFolder[] = L"\uE8F4";
constexpr wchar_t kGlyphFolderSizes[] = L"\uE9D2";
constexpr wchar_t kGlyphStarOutline[] = L"\uE734";
constexpr wchar_t kGlyphStarSolid[] = L"\uE735";
constexpr wchar_t kGlyphMore[] = L"\uE712";

std::wstring EscapeAmpersands(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size() + 4);
    for (wchar_t ch : s) {
        if (ch == L'&') out.push_back(L'&');
        out.push_back(ch);
    }
    return out;
}

}  // namespace

NavBar::~NavBar() {
    m_autocomplete.ReleaseMemory();
    if (m_editHwnd && IsWindow(m_editHwnd)) {
        RemoveWindowSubclass(m_editHwnd, &NavBar::EditSubclassProc, kEditSubclassId);
    }
    if (m_tooltipHwnd && IsWindow(m_tooltipHwnd)) {
        DestroyWindow(m_tooltipHwnd);
    }
    if (m_hwnd && IsWindow(m_hwnd)) {
        DestroyWindow(m_hwnd);
    }
    m_tooltipHwnd = nullptr;
    m_hwnd = nullptr;
    m_editHwnd = nullptr;
}

int NavBar::Scale(int dip) const noexcept {
    return MulDiv(dip, static_cast<int>(m_dpi), 96);
}

int NavBar::PreferredHeight() const noexcept {
    return Scale(kBaseHeightDip);
}

void NavBar::EnsureClassRegistered(HINSTANCE hInst) {
    static bool s_registered = false;
    if (s_registered) {
        return;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = &NavBar::WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kNavBarClassName;
    if (RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
        s_registered = true;
    }
}

LRESULT CALLBACK NavBar::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        auto* self = static_cast<NavBar*>(cs->lpCreateParams);
        self->m_hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }

    auto* self = reinterpret_cast<NavBar*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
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

LRESULT CALLBACK NavBar::EditSubclassProc(
    HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR uIdSubclass, DWORD_PTR dwRefData) {
    auto* self = reinterpret_cast<NavBar*>(dwRefData);

    switch (msg) {
    case WM_IME_STARTCOMPOSITION:
        if (self) {
            self->m_inImeComposition = true;
            self->m_hasInlinePreview = false;
        }
        break;

    case WM_IME_ENDCOMPOSITION:
        if (self) {
            self->m_inImeComposition = false;
        }
        break;

    case WM_KEYDOWN:
        if (self) {
            const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            if (wParam == VK_BACK || wParam == VK_DELETE ||
                (ctrl && (wParam == 'X' || wParam == 'Z' || wParam == 'V'))) {
                self->m_suppressInlineAppend = true;
                self->m_hasInlinePreview = false;
            } else if (wParam == VK_RIGHT || wParam == VK_END || wParam == VK_LEFT || wParam == VK_HOME) {
                const bool wasPreview = self->m_hasInlinePreview;
                self->m_hasInlinePreview = false;
                LRESULT res = DefSubclassProc(hwnd, msg, wParam, lParam);
                if (wasPreview) {
                    self->m_userTypedText = self->ReadEditText();
                }
                return res;
            }
        }
        break;

    case WM_CHAR:
        if (self && wParam >= 0x20 && wParam != 0x7F) {
            self->m_suppressInlineAppend = false;
        }
        break;

    case WM_LBUTTONDOWN:
        if (self) {
            self->m_hasInlinePreview = false;
        }
        if (GetFocus() != hwnd) {
            SetFocus(hwnd);
            PostMessageW(hwnd, EM_SETSEL, 0, -1);
            return 0;
        }
        break;

    case WM_KILLFOCUS:
        if (self) {
            self->ExitEditMode(true);
        }
        break;

    case WM_NCDESTROY:
        RemoveWindowSubclass(hwnd, &NavBar::EditSubclassProc, uIdSubclass);
        break;

    default:
        break;
    }

    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

bool NavBar::Create(HWND parentHwnd, UINT dpi, NavBarCallbacks callbacks) {
    m_dpi = dpi ? dpi : 96;
    m_callbacks = std::move(callbacks);
    m_editBrush.reset(CreateSolidBrush(GetThemePalette().addrEditBg));

    const HINSTANCE hInst = GetModuleHandleW(nullptr);
    EnsureClassRegistered(hInst);

    HWND hwnd = CreateWindowExW(
        0,
        kNavBarClassName,
        L"",
        WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
        0,
        0,
        100,
        PreferredHeight(),
        parentHwnd,
        nullptr,
        hInst,
        this);
    if (!hwnd) {
        return false;
    }

    m_editHwnd = CreateWindowExW(
        0,
        L"EDIT",
        L"",
        WS_CHILD | WS_TABSTOP | ES_LEFT | ES_AUTOHSCROLL,
        0,
        0,
        100,
        20,
        m_hwnd,
        nullptr,
        hInst,
        nullptr);
    if (!m_editHwnd) {
        return false;
    }

    SetWindowSubclass(m_editHwnd, &NavBar::EditSubclassProc, kEditSubclassId, reinterpret_cast<DWORD_PTR>(this));

    m_tooltipHwnd = CreateWindowExW(
        WS_EX_TOPMOST,
        TOOLTIPS_CLASSW,
        nullptr,
        WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        m_hwnd,
        nullptr,
        hInst,
        nullptr);
    if (m_tooltipHwnd) {
        TOOLINFOW ti{};
        ti.cbSize = sizeof(ti);
        ti.uFlags = TTF_SUBCLASS | TTF_IDISHWND;
        ti.hwnd = m_hwnd;
        ti.uId = reinterpret_cast<UINT_PTR>(m_hwnd);
        ti.lpszText = const_cast<LPWSTR>(L"");
        SendMessageW(m_tooltipHwnd, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
    }

    RebuildFont();
    LayoutControls();
    return true;
}

void NavBar::RebuildFont() {
    LOGFONTW lf{};
    lf.lfHeight = -MulDiv(9, static_cast<int>(m_dpi), 72);
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(lf.lfFaceName, L"Segoe UI");
    m_font.reset(CreateFontIndirectW(&lf));

    LOGFONTW iconLf{};
    iconLf.lfHeight = -MulDiv(11, static_cast<int>(m_dpi), 72);
    iconLf.lfWeight = FW_NORMAL;
    iconLf.lfCharSet = DEFAULT_CHARSET;
    iconLf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(iconLf.lfFaceName, L"Segoe MDL2 Assets");
    m_iconFont.reset(CreateFontIndirectW(&iconLf));

    LOGFONTW smallIconLf{};
    smallIconLf.lfHeight = -MulDiv(7, static_cast<int>(m_dpi), 72);
    smallIconLf.lfWeight = FW_NORMAL;
    smallIconLf.lfCharSet = DEFAULT_CHARSET;
    smallIconLf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(smallIconLf.lfFaceName, L"Segoe MDL2 Assets");
    m_smallIconFont.reset(CreateFontIndirectW(&smallIconLf));

    if (m_editHwnd && m_font) {
        SendMessageW(m_editHwnd, WM_SETFONT, reinterpret_cast<WPARAM>(m_font.get()), TRUE);
    }
}

void NavBar::SetBounds(int x, int y, int width, int height) {
    if (!m_hwnd) {
        return;
    }
    SetWindowPos(m_hwnd, nullptr, x, y, std::max(1, width), std::max(1, height), SWP_NOZORDER | SWP_NOACTIVATE);
    LayoutControls();
    if (m_autocomplete.IsOpen()) {
        RepositionAutocomplete();
    }
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NavBar::SetDpi(UINT dpi) {
    m_dpi = dpi ? dpi : 96;
    RebuildFont();
    LayoutControls();
    if (m_autocomplete.IsOpen()) {
        RepositionAutocomplete();
    }
    if (m_hwnd) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void NavBar::LayoutControls() {
    if (!m_hwnd) {
        return;
    }

    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    const int clientW = rc.right - rc.left;
    const int clientH = rc.bottom - rc.top;

    const int padX = Scale(6);
    const int btnSize = Scale(26);
    const int btnGap = Scale(2);
    const int recentW = Scale(16);
    const int btnTop = std::max<int>(0, (clientH - btnSize) / 2);

    int curX = padX;
    m_buttonRects[static_cast<size_t>(ButtonId::Back)] = RECT{curX, btnTop, curX + btnSize, btnTop + btnSize};
    curX += btnSize + btnGap;

    m_buttonRects[static_cast<size_t>(ButtonId::Forward)] = RECT{curX, btnTop, curX + btnSize, btnTop + btnSize};
    curX += btnSize + Scale(1);

    m_buttonRects[static_cast<size_t>(ButtonId::Recent)] = RECT{curX, btnTop, curX + recentW, btnTop + btnSize};
    curX += recentW + Scale(4);

    m_buttonRects[static_cast<size_t>(ButtonId::Up)] = RECT{curX, btnTop, curX + btnSize, btnTop + btnSize};
    curX += btnSize + btnGap;

    m_buttonRects[static_cast<size_t>(ButtonId::Refresh)] = RECT{curX, btnTop, curX + btnSize, btnTop + btnSize};
    curX += btnSize + Scale(4);

    m_dividerX = curX;
    curX += Scale(5);

    m_buttonRects[static_cast<size_t>(ButtonId::NewFolder)] = RECT{curX, btnTop, curX + btnSize, btnTop + btnSize};
    curX += btnSize + Scale(6);

    const int rightBtnSize = Scale(26);
    const int rightGap = Scale(3);
    m_buttonRects[static_cast<size_t>(ButtonId::Menu)] = RECT{
        std::max<int>(curX, clientW - padX - rightBtnSize),
        btnTop,
        clientW - padX,
        btnTop + btnSize};

    m_buttonRects[static_cast<size_t>(ButtonId::SplitView)] = RECT{
        std::max<int>(curX, static_cast<int>(m_buttonRects[static_cast<size_t>(ButtonId::Menu)].left) - rightGap - rightBtnSize),
        btnTop,
        std::max<int>(curX, static_cast<int>(m_buttonRects[static_cast<size_t>(ButtonId::Menu)].left) - rightGap),
        btnTop + btnSize};

    m_buttonRects[static_cast<size_t>(ButtonId::FolderSizes)] = RECT{
        std::max<int>(curX, static_cast<int>(m_buttonRects[static_cast<size_t>(ButtonId::SplitView)].left) - rightGap - rightBtnSize),
        btnTop,
        std::max<int>(curX, static_cast<int>(m_buttonRects[static_cast<size_t>(ButtonId::SplitView)].left) - rightGap),
        btnTop + btnSize};

    const int boxRight = std::max<int>(
        curX + Scale(48),
        static_cast<int>(m_buttonRects[static_cast<size_t>(ButtonId::FolderSizes)].left) - Scale(4));
    m_addressBoxRect = RECT{curX, btnTop, boxRight, btnTop + btnSize};

    const int starSize = Scale(24);
    m_buttonRects[static_cast<size_t>(ButtonId::Star)] = RECT{
        std::max<int>(m_addressBoxRect.left, m_addressBoxRect.right - starSize - Scale(2)),
        btnTop + Scale(1),
        m_addressBoxRect.right - Scale(2),
        btnTop + btnSize - Scale(1)};

    if (m_editHwnd) {
        const int editH = Scale(18);
        const int editTop = m_addressBoxRect.top + std::max(1, (btnSize - editH) / 2);
        const int editPadX = Scale(8);
        const int editRight = m_buttonRects[static_cast<size_t>(ButtonId::Star)].left - Scale(4);
        const int editW = std::max<int>(20, editRight - (m_addressBoxRect.left + editPadX));
        SetWindowPos(
            m_editHwnd,
            nullptr,
            m_addressBoxRect.left + editPadX,
            editTop,
            editW,
            editH,
            SWP_NOZORDER | SWP_NOACTIVATE);
    }

    LayoutBreadcrumbs();
}

void NavBar::RebuildBreadcrumbs() {
    m_segments.clear();
    if (m_currentPath.empty()) {
        if (!m_displayTitle.empty()) {
            m_segments.push_back({m_displayTitle, L"", {}});
        }
        LayoutBreadcrumbs();
        return;
    }

    if (m_currentPath.rfind(L"::", 0) == 0 ||
        (m_currentPath.size() >= 6 && _wcsnicmp(m_currentPath.c_str(), L"shell:", 6) == 0)) {
        const std::wstring label = m_displayTitle.empty() ? m_currentPath : m_displayTitle;
        m_segments.push_back({label, m_currentPath, {}});
        LayoutBreadcrumbs();
        return;
    }

    std::wstring path = m_currentPath;
    while (path.size() > 3 && (path.back() == L'\\' || path.back() == L'/')) {
        path.pop_back();
    }

    if (path.size() >= 2 && path[1] == L':') {
        std::wstring root = path.substr(0, 2) + L"\\";
        m_segments.push_back({root, root, {}});

        size_t pos = (path.size() > 2 && (path[2] == L'\\' || path[2] == L'/')) ? 3 : 2;
        std::wstring accum = root;
        while (pos < path.size()) {
            size_t next = path.find_first_of(L"\\/", pos);
            std::wstring part = (next == std::wstring::npos)
                                    ? path.substr(pos)
                                    : path.substr(pos, next - pos);
            if (!part.empty()) {
                if (accum.back() != L'\\') accum.push_back(L'\\');
                accum += part;
                m_segments.push_back({part, accum, {}});
            }
            if (next == std::wstring::npos) break;
            pos = next + 1;
        }
        LayoutBreadcrumbs();
        return;
    }

    if (path.size() > 2 && path[0] == L'\\' && path[1] == L'\\') {
        size_t s1 = path.find(L'\\', 2);
        if (s1 != std::wstring::npos) {
            size_t s2 = path.find(L'\\', s1 + 1);
            std::wstring uncRoot = (s2 == std::wstring::npos) ? path : path.substr(0, s2);
            m_segments.push_back({uncRoot, uncRoot, {}});
            if (s2 != std::wstring::npos) {
                size_t pos = s2 + 1;
                std::wstring accum = uncRoot;
                while (pos < path.size()) {
                    size_t next = path.find(L'\\', pos);
                    std::wstring part = (next == std::wstring::npos)
                                            ? path.substr(pos)
                                            : path.substr(pos, next - pos);
                    if (!part.empty()) {
                        accum.push_back(L'\\');
                        accum += part;
                        m_segments.push_back({part, accum, {}});
                    }
                    if (next == std::wstring::npos) break;
                    pos = next + 1;
                }
            }
            LayoutBreadcrumbs();
            return;
        }
    }

    m_segments.push_back({m_displayTitle.empty() ? path : m_displayTitle, path, {}});
    LayoutBreadcrumbs();
}

void NavBar::LayoutBreadcrumbs() {
    m_seps.clear();
    m_firstVisibleSegment = 0;
    m_hasOverflowSegments = false;
    m_overflowSegRect = {};

    for (auto& seg : m_segments) {
        seg.rect = {};
    }
    if (!m_hwnd || m_segments.empty()) {
        return;
    }

    const int leftEdge = m_addressBoxRect.left + Scale(4);
    const int rightEdge = m_buttonRects[static_cast<size_t>(ButtonId::Star)].left - Scale(6);
    const int availW = std::max(0, rightEdge - leftEdge);
    if (availW <= Scale(24)) {
        return;
    }

    const int top = m_addressBoxRect.top + Scale(2);
    const int bottom = m_addressBoxRect.bottom - Scale(2);
    const int segPadX = Scale(6);
    const int sepW = Scale(14);
    const int overflowW = Scale(20);

    HDC hdc = GetDC(m_hwnd);
    HGDIOBJ oldFont = (hdc && m_font) ? SelectObject(hdc, m_font.get()) : nullptr;

    std::vector<int> widths(m_segments.size(), Scale(36));
    for (size_t i = 0; i < m_segments.size(); ++i) {
        if (hdc && !m_segments[i].label.empty()) {
            RECT tr{};
            DrawTextW(
                hdc,
                m_segments[i].label.c_str(),
                static_cast<int>(m_segments[i].label.size()),
                &tr,
                DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
            widths[i] = std::min<int>(Scale(180), (tr.right - tr.left) + segPadX * 2);
        }
    }

    if (hdc && oldFont) {
        SelectObject(hdc, oldFont);
    }
    if (hdc) {
        ReleaseDC(m_hwnd, hdc);
    }

    int totalW = 0;
    size_t firstVis = m_segments.size();
    for (size_t i = m_segments.size(); i-- > 0;) {
        const int extraSep = (firstVis < m_segments.size()) ? sepW : 0;
        const int overflowReserve = (i > 0) ? (overflowW + sepW) : 0;
        if (totalW + widths[i] + extraSep + overflowReserve > availW && firstVis < m_segments.size()) {
            break;
        }
        totalW += widths[i] + extraSep;
        firstVis = i;
    }

    m_firstVisibleSegment = firstVis;
    m_hasOverflowSegments = (firstVis > 0);

    int curX = leftEdge;
    if (m_hasOverflowSegments) {
        m_overflowSegRect = RECT{curX, top, curX + overflowW, bottom};
        curX += overflowW;
        m_seps.push_back(BreadcrumbSep{RECT{curX, top, curX + sepW, bottom}, firstVis - 1});
        curX += sepW;
    }

    for (size_t i = firstVis; i < m_segments.size(); ++i) {
        const int avail = std::max(0, rightEdge - curX);
        if (avail <= 0) {
            break;
        }
        const int w = std::min<int>(widths[i], avail);
        m_segments[i].rect = RECT{curX, top, curX + w, bottom};
        curX += w;
        if (curX + sepW < rightEdge &&
            (i + 1 < m_segments.size() || !m_segments[i].targetPath.empty())) {
            m_seps.push_back(BreadcrumbSep{RECT{curX, top, curX + sepW, bottom}, i});
            curX += sepW;
        }
    }
}

void NavBar::SetPath(std::wstring_view path, std::wstring_view displayTitle) {
    m_currentPath.assign(path);
    m_displayTitle.assign(displayTitle);
    m_hoverSegment = -1;
    m_hoverSep = -1;
    m_hoverOverflowSeg = false;
    RebuildBreadcrumbs();

    if (m_editHwnd && IsWindow(m_editHwnd)) {
        if (!m_editMode || GetFocus() != m_editHwnd) {
            SetEditTextProgrammatic(m_currentPath, 0, 0);
        }
    }
    if (m_hwnd && IsWindow(m_hwnd)) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void NavBar::SetBookmarked(bool bookmarked) {
    if (m_bookmarked != bookmarked) {
        m_bookmarked = bookmarked;
        if (m_hwnd && IsWindow(m_hwnd)) {
            InvalidateRect(m_hwnd, &m_buttonRects[static_cast<size_t>(ButtonId::Star)], FALSE);
        }
    }
}

void NavBar::SetSplitViewActive(bool active) {
    if (m_splitViewActive != active) {
        m_splitViewActive = active;
        if (m_hwnd && IsWindow(m_hwnd)) {
            InvalidateRect(m_hwnd, &m_buttonRects[static_cast<size_t>(ButtonId::SplitView)], FALSE);
        }
    }
}

void NavBar::SetFolderSizesActive(bool active) {
    if (m_folderSizesActive != active) {
        m_folderSizesActive = active;
        if (m_hwnd && IsWindow(m_hwnd)) {
            InvalidateRect(m_hwnd, &m_buttonRects[static_cast<size_t>(ButtonId::FolderSizes)], FALSE);
        }
    }
}

void NavBar::SetNavigationState(bool canBack, bool canForward, bool hasRecent, bool canCreateFolder) {
    if (m_canBack == canBack &&
        m_canForward == canForward &&
        m_hasRecent == hasRecent &&
        m_canCreateFolder == canCreateFolder) {
        return;
    }
    m_canBack = canBack;
    m_canForward = canForward;
    m_hasRecent = hasRecent;
    m_canCreateFolder = canCreateFolder;
    if (m_hwnd && IsWindow(m_hwnd)) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

bool NavBar::IsButtonEnabled(ButtonId id) const noexcept {
    switch (id) {
    case ButtonId::Back:
        return m_canBack;
    case ButtonId::Forward:
        return m_canForward;
    case ButtonId::Recent:
        return m_hasRecent;
    case ButtonId::NewFolder:
        return m_canCreateFolder;
    default:
        return true;
    }
}

void NavBar::UpdateTooltip(int hoverBtn) {
    if (!m_tooltipHwnd || !m_hwnd) {
        return;
    }
    std::wstring tip;
    if (hoverBtn >= 0 && hoverBtn < static_cast<int>(ButtonId::Count)) {
        switch (static_cast<ButtonId>(hoverBtn)) {
        case ButtonId::Back:
            tip = Tr(L"后退 (Alt+左箭头)", L"Back (Alt+Left)");
            break;
        case ButtonId::Forward:
            tip = Tr(L"前进 (Alt+右箭头)", L"Forward (Alt+Right)");
            break;
        case ButtonId::Recent:
            tip = Tr(L"最近访问的位置", L"Recent Locations");
            break;
        case ButtonId::Up:
            tip = Tr(L"向上 (Alt+上箭头)", L"Up (Alt+Up)");
            break;
        case ButtonId::Refresh:
            tip = Tr(L"刷新 (F5)", L"Refresh (F5)");
            break;
        case ButtonId::NewFolder:
            tip = Tr(L"新建文件夹 (Ctrl+Shift+N)", L"New Folder (Ctrl+Shift+N)");
            break;
        case ButtonId::FolderSizes:
            tip = Tr(L"计算当前标签子目录大小 (Alt+Shift+Z)", L"Calculate Subfolder Sizes (Alt+Shift+Z)");
            break;
        case ButtonId::SplitView:
            tip = Tr(L"双栏分屏视图 (F3)", L"Toggle Split View (F3)");
            break;
        case ButtonId::Star:
            tip = Tr(L"收藏当前文件夹", L"Bookmark This Folder");
            break;
        case ButtonId::Menu:
            tip = Tr(L"菜单与设置", L"Menu & Settings");
            break;
        default:
            break;
        }
    }

    if (tip == m_lastTooltipText) {
        return;
    }
    m_lastTooltipText = std::move(tip);

    SendMessageW(m_tooltipHwnd, TTM_POP, 0, 0);
    TOOLINFOW ti{};
    ti.cbSize = sizeof(ti);
    ti.hwnd = m_hwnd;
    ti.uId = reinterpret_cast<UINT_PTR>(m_hwnd);
    ti.lpszText = const_cast<LPWSTR>(m_lastTooltipText.c_str());
    SendMessageW(m_tooltipHwnd, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&ti));
}

void NavBar::EnterEditMode() {
    if (!m_editHwnd || !IsWindow(m_editHwnd)) {
        return;
    }
    m_editMode = true;
    m_hasInlinePreview = false;
    m_suppressInlineAppend = false;
    m_inImeComposition = false;
    m_userTypedText = m_currentPath;
    m_autocomplete.Hide();
    SetEditTextProgrammatic(m_currentPath, 0, -1);
    ShowWindow(m_editHwnd, SW_SHOW);
    SetFocus(m_editHwnd);
    if (m_hwnd && IsWindow(m_hwnd)) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void NavBar::ExitEditMode(bool restoreText) {
    m_autocomplete.ReleaseMemory();
    m_hasInlinePreview = false;
    m_suppressInlineAppend = false;
    m_inImeComposition = false;
    m_userTypedText.clear();
    if (!m_editMode) {
        return;
    }
    m_editMode = false;
    if (m_editHwnd && IsWindow(m_editHwnd)) {
        if (restoreText) {
            SetEditTextProgrammatic(m_currentPath, 0, 0);
        }
        ShowWindow(m_editHwnd, SW_HIDE);
    }
    if (m_hwnd && IsWindow(m_hwnd)) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void NavBar::FocusAddressBar() {
    EnterEditMode();
}

void NavBar::ShowOverflowBreadcrumbsMenu() {
    if (!m_hasOverflowSegments || m_firstVisibleSegment == 0) {
        return;
    }
    HMENU menu = CreatePopupMenu();
    if (!menu) {
        return;
    }
    for (size_t i = 0; i < m_firstVisibleSegment; ++i) {
        AppendMenuW(menu, MF_STRING, static_cast<UINT_PTR>(i + 1), EscapeAmpersands(m_segments[i].label).c_str());
    }
    POINT pt{m_overflowSegRect.left, m_overflowSegRect.bottom + 2};
    ClientToScreen(m_hwnd, &pt);
    const UINT cmd = TrackPopupMenu(
        menu,
        TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTBUTTON,
        pt.x,
        pt.y,
        0,
        m_hwnd,
        nullptr);
    DestroyMenu(menu);

    if (cmd > 0 && cmd <= m_firstVisibleSegment) {
        const std::wstring& target = m_segments[cmd - 1].targetPath;
        if (!target.empty() && m_callbacks.onNavigatePath) {
            m_callbacks.onNavigatePath(target);
        }
    }
}

void NavBar::ShowSubfoldersMenu(size_t sepIndex) {
    if (sepIndex >= m_seps.size()) {
        return;
    }
    const size_t segIdx = m_seps[sepIndex].parentSegmentIndex;
    if (segIdx >= m_segments.size()) {
        return;
    }
    const std::wstring& parentPath = m_segments[segIdx].targetPath;
    if (parentPath.empty()) {
        return;
    }

    struct Entry {
        std::wstring label;
        std::wstring path;
    };
    std::vector<Entry> entries;

    if (parentPath.rfind(L"::", 0) == 0 || parentPath.rfind(L"shell:", 0) == 0) {
        wchar_t drives[512]{};
        const DWORD len = GetLogicalDriveStringsW(static_cast<DWORD>(std::size(drives)) - 1, drives);
        for (const wchar_t* p = drives; len > 0 && *p != L'\0'; p += wcslen(p) + 1) {
            entries.push_back({p, p});
        }
    } else {
        std::wstring pattern = parentPath;
        if (!pattern.empty() && pattern.back() != L'\\' && pattern.back() != L'/') {
            pattern.push_back(L'\\');
        }
        pattern.push_back(L'*');

        std::wstring baseDir = parentPath;
        if (!baseDir.empty() && baseDir.back() != L'\\' && baseDir.back() != L'/') {
            baseDir.push_back(L'\\');
        }

        WIN32_FIND_DATAW ffd{};
        HANDLE hFind = FindFirstFileExW(
            pattern.c_str(),
            FindExInfoBasic,
            &ffd,
            FindExSearchLimitToDirectories,
            nullptr,
            FIND_FIRST_EX_LARGE_FETCH);
        if (hFind != INVALID_HANDLE_VALUE) {
            do {
                if ((ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
                    continue;
                }
                if (wcscmp(ffd.cFileName, L".") == 0 || wcscmp(ffd.cFileName, L"..") == 0) {
                    continue;
                }
                std::wstring name(ffd.cFileName);
                std::wstring full = baseDir + name;
                entries.push_back({std::move(name), std::move(full)});
                if (entries.size() >= 120) {
                    break;
                }
            } while (FindNextFileW(hFind, &ffd));
            FindClose(hFind);
        }
    }

    if (entries.empty()) {
        return;
    }

    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        return _wcsicmp(a.label.c_str(), b.label.c_str()) < 0;
    });

    const std::wstring nextPath = (segIdx + 1 < m_segments.size()) ? m_segments[segIdx + 1].targetPath : L"";

    HMENU menu = CreatePopupMenu();
    if (!menu) {
        return;
    }
    for (size_t i = 0; i < entries.size(); ++i) {
        UINT flags = MF_STRING;
        if (!nextPath.empty() && _wcsicmp(entries[i].path.c_str(), nextPath.c_str()) == 0) {
            flags |= MF_CHECKED;
        }
        AppendMenuW(menu, flags, static_cast<UINT_PTR>(i + 1), EscapeAmpersands(entries[i].label).c_str());
    }

    POINT pt{m_seps[sepIndex].rect.left, m_seps[sepIndex].rect.bottom + 2};
    ClientToScreen(m_hwnd, &pt);
    const UINT cmd = TrackPopupMenu(
        menu,
        TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTBUTTON,
        pt.x,
        pt.y,
        0,
        m_hwnd,
        nullptr);
    DestroyMenu(menu);

    if (cmd > 0 && cmd <= entries.size() && m_callbacks.onNavigatePath) {
        m_callbacks.onNavigatePath(entries[cmd - 1].path);
    }
}

std::wstring NavBar::ReadEditText() const {
    if (!m_editHwnd || !IsWindow(m_editHwnd)) {
        return {};
    }
    const int len = GetWindowTextLengthW(m_editHwnd);
    if (len <= 0) {
        return {};
    }
    std::wstring text(static_cast<size_t>(len) + 1, L'\0');
    const int copied = GetWindowTextW(m_editHwnd, text.data(), len + 1);
    text.resize(static_cast<size_t>(std::max(0, copied)));
    return text;
}

void NavBar::SetEditTextProgrammatic(std::wstring_view text, int selStart, int selEnd) {
    if (!m_editHwnd || !IsWindow(m_editHwnd)) {
        return;
    }
    m_updatingEditText = true;
    std::wstring buf(text);
    SetWindowTextW(m_editHwnd, buf.c_str());
    SendMessageW(m_editHwnd, EM_SETSEL, static_cast<WPARAM>(selStart), static_cast<LPARAM>(selEnd));
    m_updatingEditText = false;
}

RECT NavBar::AddressBoxScreenRect() const noexcept {
    RECT rc = m_addressBoxRect;
    if (m_hwnd && IsWindow(m_hwnd)) {
        MapWindowPoints(m_hwnd, nullptr, reinterpret_cast<LPPOINT>(&rc), 2);
    }
    return rc;
}

void NavBar::DismissAutocomplete() {
    m_autocomplete.Hide();
    m_hasInlinePreview = false;
}

void NavBar::RepositionAutocomplete() {
    if (m_autocomplete.IsOpen()) {
        m_autocomplete.Reposition(AddressBoxScreenRect(), m_dpi);
    }
}

void NavBar::UpdateAutocompleteFromEdit(bool allowInlinePreview) {
    if (!m_editMode || !m_editHwnd || !IsWindow(m_editHwnd)) {
        DismissAutocomplete();
        return;
    }

    const std::wstring rawText = ReadEditText();
    DWORD selStart = 0;
    DWORD selEnd = 0;
    SendMessageW(m_editHwnd, EM_GETSEL, reinterpret_cast<WPARAM>(&selStart), reinterpret_cast<LPARAM>(&selEnd));

    m_userTypedText = rawText;

    std::vector<AddressSuggestion> items = m_autocomplete.QuerySuggestions(rawText);
    if (items.empty()) {
        m_autocomplete.Hide();
        m_hasInlinePreview = false;
        return;
    }

    const bool caretAtEnd = (selStart == rawText.size() && selEnd == rawText.size());
    const bool endsWithSlash = !rawText.empty() && (rawText.back() == L'\\' || rawText.back() == L'/');
    const bool canInline = allowInlinePreview &&
                           !m_suppressInlineAppend &&
                           !m_inImeComposition &&
                           caretAtEnd &&
                           !endsWithSlash &&
                           items[0].isPrefixMatch &&
                           items[0].displayText.size() > rawText.size();

    int selectedIdx = -1;
    if (canInline) {
        SetEditTextProgrammatic(
            items[0].displayText,
            static_cast<int>(rawText.size()),
            static_cast<int>(items[0].displayText.size()));
        m_hasInlinePreview = true;
        selectedIdx = 0;
    } else {
        m_hasInlinePreview = false;
    }

    m_autocomplete.Show(
        m_hwnd,
        AddressBoxScreenRect(),
        m_dpi,
        std::move(items),
        selectedIdx,
        [this](const AddressSuggestion& suggestion) { CommitAutocompleteSuggestion(suggestion); });
}

void NavBar::CommitAutocompleteSuggestion(const AddressSuggestion& suggestion) {
    m_autocomplete.Hide();
    m_autocomplete.ClearCache();
    m_hasInlinePreview = false;
    ExitEditMode(false);
    if (m_callbacks.onNavigatePath && !suggestion.navigatePath.empty()) {
        m_callbacks.onNavigatePath(suggestion.navigatePath);
    }
}

void NavBar::ApplyAutocompleteSelectionToEdit(int idx) {
    const auto& items = m_autocomplete.Items();
    m_autocomplete.SetSelectedIndex(idx);
    m_hasInlinePreview = false;
    const std::wstring& targetText =
        (idx >= 0 && static_cast<size_t>(idx) < items.size())
            ? items[static_cast<size_t>(idx)].displayText
            : m_userTypedText;
    const int len = static_cast<int>(targetText.size());
    SetEditTextProgrammatic(targetText, len, len);
}

void NavBar::SimulateEditInputForTest(std::wstring_view text, bool suppressInline) {
    if (!m_editMode) {
        EnterEditMode();
    }
    m_suppressInlineAppend = suppressInline;
    m_hasInlinePreview = false;
    m_inImeComposition = false;
    const int len = static_cast<int>(text.size());
    SetEditTextProgrammatic(text, len, len);
    UpdateAutocompleteFromEdit(!suppressInline);
}

bool NavBar::HandleEditKey(const MSG& msg) {
    if (msg.message != WM_KEYDOWN || m_inImeComposition) {
        return false;
    }

    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;

    if (msg.wParam == VK_RETURN && !ctrl && !alt) {
        std::wstring targetText;
        if (m_autocomplete.IsOpen()) {
            const int sel = m_autocomplete.SelectedIndex();
            const auto& items = m_autocomplete.Items();
            if (sel >= 0 && static_cast<size_t>(sel) < items.size()) {
                targetText = items[static_cast<size_t>(sel)].navigatePath;
            }
        }
        if (targetText.empty()) {
            targetText = ReadEditText();
        }
        DismissAutocomplete();
        m_autocomplete.ClearCache();
        ExitEditMode(false);
        if (m_callbacks.onNavigatePath && !targetText.empty()) {
            m_callbacks.onNavigatePath(targetText);
        }
        return true;
    }

    if (msg.wParam == VK_TAB && !ctrl && !alt) {
        if (!m_autocomplete.IsOpen()) {
            UpdateAutocompleteFromEdit(false);
        }
        const auto& items = m_autocomplete.Items();
        if (m_autocomplete.IsOpen() && !items.empty()) {
            const int n = static_cast<int>(items.size());
            const int sel = m_autocomplete.SelectedIndex();
            if (GetKeyState(VK_SHIFT) & 0x8000) {
                const int newIdx = (sel < 0) ? (n - 1) : (sel > 0 ? sel - 1 : -1);
                ApplyAutocompleteSelectionToEdit(newIdx);
            } else {
                const size_t idx = (sel >= 0 && sel < n) ? static_cast<size_t>(sel) : 0;
                std::wstring accepted = items[idx].displayText;
                if (!accepted.empty() && accepted.back() != L'\\' && accepted.back() != L'/') {
                    accepted.push_back(AddressAutocompletePopup::PreferredSlashForText(accepted));
                }
                const int len = static_cast<int>(accepted.size());
                SetEditTextProgrammatic(accepted, len, len);
                m_hasInlinePreview = false;
                m_suppressInlineAppend = true;
                m_userTypedText = accepted;
                UpdateAutocompleteFromEdit(false);
            }
        }
        return true;
    }

    if ((msg.wParam == VK_DOWN || msg.wParam == VK_UP) && !ctrl && !alt) {
        const bool isDown = (msg.wParam == VK_DOWN);
        if (!m_autocomplete.IsOpen()) {
            if (!isDown) {
                return false;
            }
            UpdateAutocompleteFromEdit(false);
            if (m_autocomplete.IsOpen() && !m_autocomplete.Items().empty()) {
                ApplyAutocompleteSelectionToEdit(0);
            }
            return true;
        }
        const auto& items = m_autocomplete.Items();
        const int n = static_cast<int>(items.size());
        if (n > 0) {
            const int sel = m_autocomplete.SelectedIndex();
            int newIdx = -1;
            if (isDown) {
                newIdx = (sel < 0) ? 0 : ((sel + 1 < n) ? (sel + 1) : -1);
            } else {
                newIdx = (sel < 0) ? (n - 1) : ((sel > 0) ? (sel - 1) : -1);
            }
            ApplyAutocompleteSelectionToEdit(newIdx);
        }
        return true;
    }

    if (msg.wParam == VK_ESCAPE && !ctrl && !alt) {
        if (m_autocomplete.IsOpen()) {
            const bool hadInline = m_hasInlinePreview;
            m_autocomplete.Hide();
            m_hasInlinePreview = false;
            if (hadInline) {
                const int len = static_cast<int>(m_userTypedText.size());
                SetEditTextProgrammatic(m_userTypedText, len, len);
            }
            return true;
        }
        ExitEditMode(true);
        if (m_callbacks.onEscapeAddressBar) {
            m_callbacks.onEscapeAddressBar();
        }
        return true;
    }

    if (msg.wParam == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) {
        m_hasInlinePreview = false;
        if (m_editHwnd) {
            SendMessageW(m_editHwnd, EM_SETSEL, 0, -1);
        }
        return true;
    }

    return false;
}

int NavBar::HitTestButton(POINT pt) const noexcept {
    for (size_t i = 0; i < m_buttonRects.size(); ++i) {
        if (PtInRect(&m_buttonRects[i], pt)) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

int NavBar::HitTestSegment(POINT pt) const noexcept {
    if (m_editMode) {
        return -1;
    }
    for (size_t i = m_firstVisibleSegment; i < m_segments.size(); ++i) {
        if (!IsRectEmpty(&m_segments[i].rect) && PtInRect(&m_segments[i].rect, pt)) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

int NavBar::HitTestSeparator(POINT pt) const noexcept {
    if (m_editMode) {
        return -1;
    }
    for (size_t i = 0; i < m_seps.size(); ++i) {
        if (PtInRect(&m_seps[i].rect, pt)) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void NavBar::Paint(HDC hdc) {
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

    FillSolidRect(memDc, rc, pal.barBg);
    DrawLineSolid(memDc, 0, h - 1, w, h - 1, pal.barDivider);

    SetBkMode(memDc, TRANSPARENT);
    const COLORREF kEnabledIconColor = pal.iconEnabled;
    const COLORREF kDisabledIconColor = pal.iconDisabled;

    auto drawIconButton = [&](ButtonId id, const wchar_t* glyph, HFONT font, COLORREF enabledColor) {
        const size_t idx = static_cast<size_t>(id);
        RECT br = m_buttonRects[idx];
        const bool enabled = IsButtonEnabled(id);
        if (enabled && m_hoverButton == static_cast<int>(id)) {
            FillSolidRect(memDc, br, pal.btnHoverBg);
        }
        if (font) {
            SelectObject(memDc, font);
        }
        SetTextColor(memDc, enabled ? enabledColor : kDisabledIconColor);
        DrawTextW(memDc, glyph, -1, &br, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    };

    HFONT mainIconFont = m_iconFont ? m_iconFont.get() : m_font.get();
    HFONT smallIconFont = m_smallIconFont ? m_smallIconFont.get() : mainIconFont;

    drawIconButton(ButtonId::Back, kGlyphBack, mainIconFont, kEnabledIconColor);
    drawIconButton(ButtonId::Forward, kGlyphForward, mainIconFont, kEnabledIconColor);
    drawIconButton(ButtonId::Recent, kGlyphRecent, smallIconFont, kEnabledIconColor);
    drawIconButton(ButtonId::Up, kGlyphUp, mainIconFont, kEnabledIconColor);
    drawIconButton(ButtonId::Refresh, kGlyphRefresh, mainIconFont, kEnabledIconColor);

    if (m_dividerX > 0) {
        const RECT& refRc = m_buttonRects[static_cast<size_t>(ButtonId::Refresh)];
        DrawLineSolid(memDc, m_dividerX, refRc.top + Scale(4), m_dividerX, refRc.bottom - Scale(4), pal.barDivider);
    }

    drawIconButton(ButtonId::NewFolder, kGlyphNewFolder, mainIconFont, kEnabledIconColor);

    if (m_font) {
        SelectObject(memDc, m_font.get());
    }

    const COLORREF boxFill = m_editMode ? pal.addrEditBg : pal.addrBg;
    const COLORREF boxBorder = m_editMode ? pal.addrFocusBorder : pal.addrBorder;
    FillSolidRect(memDc, m_addressBoxRect, boxFill);
    FrameSolidRect(memDc, m_addressBoxRect, boxBorder);

    // Breadcrumb segments when not editing
    if (!m_editMode) {
        if (m_hasOverflowSegments && !IsRectEmpty(&m_overflowSegRect)) {
            if (m_hoverOverflowSeg) {
                FillSolidRect(memDc, m_overflowSegRect, pal.btnHoverBg);
            }
            RECT ovRc = m_overflowSegRect;
            SetTextColor(memDc, pal.textSecondary);
            DrawTextW(memDc, L"\u00AB", 1, &ovRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }

        for (size_t s = 0; s < m_seps.size(); ++s) {
            RECT sr = m_seps[s].rect;
            if (static_cast<int>(s) == m_hoverSep) {
                FillSolidRect(memDc, sr, pal.btnHoverBg);
            }
            SetTextColor(memDc, pal.textSecondary);
            DrawTextW(memDc, L"\u203A", 1, &sr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }

        for (size_t i = m_firstVisibleSegment; i < m_segments.size(); ++i) {
            const auto& seg = m_segments[i];
            if (IsRectEmpty(&seg.rect)) continue;
            if (static_cast<int>(i) == m_hoverSegment) {
                FillSolidRect(memDc, seg.rect, pal.btnHoverBg);
            }
            RECT tr = seg.rect;
            tr.left += Scale(4);
            tr.right -= Scale(4);
            SetTextColor(memDc, (i + 1 == m_segments.size()) ? pal.textPrimary : pal.textSecondary);
            DrawTextW(
                memDc,
                seg.label.c_str(),
                static_cast<int>(seg.label.size()),
                &tr,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        }
    }

    // Bookmark star inside right end of address box
    RECT starRc = m_buttonRects[static_cast<size_t>(ButtonId::Star)];
    if (m_hoverButton == static_cast<int>(ButtonId::Star)) {
        FillSolidRect(memDc, starRc, pal.btnHoverBg);
    }
    if (mainIconFont) {
        SelectObject(memDc, mainIconFont);
    }
    SetTextColor(memDc, m_bookmarked ? pal.starActive : pal.textSecondary);
    DrawTextW(
        memDc,
        m_bookmarked ? kGlyphStarSolid : kGlyphStarOutline,
        1,
        &starRc,
        DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    // Folder Sizes button (per-tab recursive subfolder size calculator)
    {
        const RECT& fsRc = m_buttonRects[static_cast<size_t>(ButtonId::FolderSizes)];
        const bool hov = (m_hoverButton == static_cast<int>(ButtonId::FolderSizes));
        if (m_folderSizesActive) {
            FillSolidRect(memDc, fsRc, pal.accentFill);
        } else if (hov) {
            FillSolidRect(memDc, fsRc, pal.btnHoverBg);
        }
        if (mainIconFont) {
            SelectObject(memDc, mainIconFont);
        }
        SetTextColor(memDc, m_folderSizesActive ? pal.accent : kEnabledIconColor);
        RECT icRc = fsRc;
        DrawTextW(memDc, kGlyphFolderSizes, 1, &icRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }

    // Split View button (custom crisp 2-pane vector icon)
    {
        const RECT& splitRc = m_buttonRects[static_cast<size_t>(ButtonId::SplitView)];
        const bool hov = (m_hoverButton == static_cast<int>(ButtonId::SplitView));
        if (m_splitViewActive) {
            FillSolidRect(memDc, splitRc, pal.accentFill);
        } else if (hov) {
            FillSolidRect(memDc, splitRc, pal.btnHoverBg);
        }
        const int cx = (splitRc.left + splitRc.right) / 2;
        const int cy = (splitRc.top + splitRc.bottom) / 2;
        const int hw = Scale(7);
        const int hh = Scale(5);
        const RECT iconRc{cx - hw, cy - hh, cx + hw + 1, cy + hh + 1};
        const COLORREF spColor = m_splitViewActive ? pal.accent : kEnabledIconColor;
        FrameSolidRect(memDc, iconRc, spColor);
        DrawLineSolid(memDc, cx, cy - hh, cx, cy + hh + 1, spColor);
    }

    // Settings menu button
    drawIconButton(ButtonId::Menu, kGlyphMore, mainIconFont, kEnabledIconColor);

    m_backBuffer.End(hdc, 0, 0, w, h);

    if (oldFont) {
        SelectObject(memDc, oldFont);
    }
}

LRESULT NavBar::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;

    case WM_DESTROY:
        m_autocomplete.ReleaseMemory();
        m_backBuffer.Reset();
        return 0;

    case WM_COMMAND:
        if (HIWORD(wParam) == EN_CHANGE &&
            reinterpret_cast<HWND>(lParam) == m_editHwnd &&
            m_editMode &&
            !m_updatingEditText) {
            UpdateAutocompleteFromEdit(true);
        }
        return 0;

    case WM_CTLCOLOREDIT: {
        const ThemePalette& pal = GetThemePalette();
        HDC editDc = reinterpret_cast<HDC>(wParam);
        SetTextColor(editDc, pal.textPrimary);
        SetBkColor(editDc, pal.addrEditBg);
        return reinterpret_cast<LRESULT>(m_editBrush.get());
    }

    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(m_hwnd, &ps);
        Paint(hdc);
        EndPaint(m_hwnd, &ps);
        return 0;
    }

    case WM_MOUSEMOVE: {
        if (!m_trackingMouse) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
            TrackMouseEvent(&tme);
            m_trackingMouse = true;
        }
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const int hitBtn = HitTestButton(pt);
        const int hitSeg = (hitBtn < 0) ? HitTestSegment(pt) : -1;
        const int hitSep = (hitBtn < 0 && hitSeg < 0) ? HitTestSeparator(pt) : -1;
        const bool hitOv = (!m_editMode && hitBtn < 0 && hitSeg < 0 && hitSep < 0 &&
                            m_hasOverflowSegments && PtInRect(&m_overflowSegRect, pt));
        UpdateTooltip(hitBtn);
        if (hitBtn != m_hoverButton || hitSeg != m_hoverSegment ||
            hitSep != m_hoverSep || hitOv != m_hoverOverflowSeg) {
            auto invIf = [this](const RECT& r) {
                if (!IsRectEmpty(&r)) InvalidateRect(m_hwnd, &r, FALSE);
            };
            if (hitBtn != m_hoverButton) {
                if (m_hoverButton >= 0 && m_hoverButton < static_cast<int>(m_buttonRects.size())) {
                    invIf(m_buttonRects[static_cast<size_t>(m_hoverButton)]);
                }
                if (hitBtn >= 0 && hitBtn < static_cast<int>(m_buttonRects.size())) {
                    invIf(m_buttonRects[static_cast<size_t>(hitBtn)]);
                }
            }
            if (hitSeg != m_hoverSegment) {
                if (m_hoverSegment >= 0 && static_cast<size_t>(m_hoverSegment) < m_segments.size()) {
                    invIf(m_segments[static_cast<size_t>(m_hoverSegment)].rect);
                }
                if (hitSeg >= 0 && static_cast<size_t>(hitSeg) < m_segments.size()) {
                    invIf(m_segments[static_cast<size_t>(hitSeg)].rect);
                }
            }
            if (hitSep != m_hoverSep) {
                if (m_hoverSep >= 0 && static_cast<size_t>(m_hoverSep) < m_seps.size()) {
                    invIf(m_seps[static_cast<size_t>(m_hoverSep)].rect);
                }
                if (hitSep >= 0 && static_cast<size_t>(hitSep) < m_seps.size()) {
                    invIf(m_seps[static_cast<size_t>(hitSep)].rect);
                }
            }
            if (hitOv != m_hoverOverflowSeg) {
                invIf(m_overflowSegRect);
            }
            m_hoverButton = hitBtn;
            m_hoverSegment = hitSeg;
            m_hoverSep = hitSep;
            m_hoverOverflowSeg = hitOv;
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        m_trackingMouse = false;
        UpdateTooltip(-1);
        if (m_hoverButton != -1 || m_hoverSegment != -1 || m_hoverSep != -1 || m_hoverOverflowSeg) {
            auto invIf = [this](const RECT& r) {
                if (!IsRectEmpty(&r)) InvalidateRect(m_hwnd, &r, FALSE);
            };
            if (m_hoverButton >= 0 && m_hoverButton < static_cast<int>(m_buttonRects.size())) {
                invIf(m_buttonRects[static_cast<size_t>(m_hoverButton)]);
            }
            if (m_hoverSegment >= 0 && static_cast<size_t>(m_hoverSegment) < m_segments.size()) {
                invIf(m_segments[static_cast<size_t>(m_hoverSegment)].rect);
            }
            if (m_hoverSep >= 0 && static_cast<size_t>(m_hoverSep) < m_seps.size()) {
                invIf(m_seps[static_cast<size_t>(m_hoverSep)].rect);
            }
            if (m_hoverOverflowSeg) {
                invIf(m_overflowSegRect);
            }
            m_hoverButton = -1;
            m_hoverSegment = -1;
            m_hoverSep = -1;
            m_hoverOverflowSeg = false;
        }
        return 0;

    case WM_LBUTTONDOWN: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const int hitBtn = HitTestButton(pt);
        if (hitBtn >= 0) {
            const auto btnId = static_cast<ButtonId>(hitBtn);
            if (!IsButtonEnabled(btnId)) {
                return 0;
            }
            switch (btnId) {
            case ButtonId::Back:
                ExitEditMode(false);
                if (m_callbacks.onBack) m_callbacks.onBack();
                return 0;
            case ButtonId::Forward:
                ExitEditMode(false);
                if (m_callbacks.onForward) m_callbacks.onForward();
                return 0;
            case ButtonId::Recent:
                ExitEditMode(false);
                if (m_callbacks.onShowRecentLocations) {
                    const RECT& rr = m_buttonRects[static_cast<size_t>(ButtonId::Back)];
                    const RECT& recentRc = m_buttonRects[static_cast<size_t>(ButtonId::Recent)];
                    POINT screenPt{rr.left, recentRc.bottom + 2};
                    ClientToScreen(m_hwnd, &screenPt);
                    m_callbacks.onShowRecentLocations(screenPt);
                }
                return 0;
            case ButtonId::Up:
                ExitEditMode(false);
                if (m_callbacks.onUp) m_callbacks.onUp();
                return 0;
            case ButtonId::Refresh:
                ExitEditMode(false);
                if (m_callbacks.onRefresh) m_callbacks.onRefresh();
                return 0;
            case ButtonId::NewFolder:
                ExitEditMode(false);
                if (m_callbacks.onNewFolder) m_callbacks.onNewFolder();
                return 0;
            case ButtonId::FolderSizes:
                ExitEditMode(false);
                if (m_callbacks.onToggleFolderSizes) m_callbacks.onToggleFolderSizes();
                return 0;
            case ButtonId::SplitView:
                ExitEditMode(false);
                if (m_callbacks.onToggleSplitView) m_callbacks.onToggleSplitView();
                return 0;
            case ButtonId::Star:
                DismissAutocomplete();
                if (m_callbacks.onToggleBookmark) m_callbacks.onToggleBookmark();
                return 0;
            case ButtonId::Menu:
                DismissAutocomplete();
                if (m_callbacks.onOpenMenu) {
                    const RECT& mr = m_buttonRects[static_cast<size_t>(ButtonId::Menu)];
                    POINT screenPt{mr.right, mr.bottom + 2};
                    ClientToScreen(m_hwnd, &screenPt);
                    m_callbacks.onOpenMenu(screenPt);
                }
                return 0;
            default:
                break;
            }
        }

        if (!m_editMode && PtInRect(&m_addressBoxRect, pt)) {
            if (m_hasOverflowSegments && PtInRect(&m_overflowSegRect, pt)) {
                ShowOverflowBreadcrumbsMenu();
                return 0;
            }
            const int sepIdx = HitTestSeparator(pt);
            if (sepIdx >= 0) {
                ShowSubfoldersMenu(static_cast<size_t>(sepIdx));
                return 0;
            }
            const int segIdx = HitTestSegment(pt);
            if (segIdx >= 0 && static_cast<size_t>(segIdx) < m_segments.size()) {
                const std::wstring target = m_segments[static_cast<size_t>(segIdx)].targetPath;
                if (!target.empty() && m_callbacks.onNavigatePath) {
                    m_callbacks.onNavigatePath(target);
                }
                return 0;
            }
            EnterEditMode();
            return 0;
        }
        return 0;
    }

    case WM_MBUTTONDOWN: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const int hitBtn = HitTestButton(pt);
        if (hitBtn >= 0) {
            const auto btnId = static_cast<ButtonId>(hitBtn);
            if (!IsButtonEnabled(btnId)) {
                return 0;
            }
            if (btnId == ButtonId::Back && m_callbacks.onBackBackground) {
                m_callbacks.onBackBackground();
            } else if (btnId == ButtonId::Forward && m_callbacks.onForwardBackground) {
                m_callbacks.onForwardBackground();
            } else if (btnId == ButtonId::Up && m_callbacks.onUpBackground) {
                m_callbacks.onUpBackground();
            }
            return 0;
        }
        if (!m_editMode && PtInRect(&m_addressBoxRect, pt)) {
            const int segIdx = HitTestSegment(pt);
            if (segIdx >= 0 && static_cast<size_t>(segIdx) < m_segments.size()) {
                const std::wstring target = m_segments[static_cast<size_t>(segIdx)].targetPath;
                if (!target.empty() && m_callbacks.onOpenPathBackground) {
                    m_callbacks.onOpenPathBackground(target);
                }
            }
        }
        return 0;
    }

    default:
        return DefWindowProcW(m_hwnd, msg, wParam, lParam);
    }
}

}  // namespace etab
