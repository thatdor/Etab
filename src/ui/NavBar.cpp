#include "ui/NavBar.h"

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
constexpr wchar_t kGlyphStarOutline[] = L"\uE734";
constexpr wchar_t kGlyphStarSolid[] = L"\uE735";
constexpr wchar_t kGlyphMore[] = L"\uE712";

}  // namespace

NavBar::~NavBar() {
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
    case WM_LBUTTONDOWN:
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
    m_editBrush.reset(CreateSolidBrush(RGB(255, 255, 255)));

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
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void NavBar::SetDpi(UINT dpi) {
    m_dpi = dpi ? dpi : 96;
    RebuildFont();
    LayoutControls();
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

    const int menuBtnSize = Scale(26);
    const int menuGap = Scale(4);
    m_buttonRects[static_cast<size_t>(ButtonId::Menu)] = RECT{
        std::max<int>(curX, clientW - padX - menuBtnSize),
        btnTop,
        clientW - padX,
        btnTop + btnSize};

    const int boxRight = std::max<int>(
        curX + Scale(48),
        static_cast<int>(m_buttonRects[static_cast<size_t>(ButtonId::Menu)].left) - menuGap);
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

    // Virtual shell namespace (e.g. ::{20D04FE0-...})
    if (m_currentPath.rfind(L"::", 0) == 0 || m_currentPath.rfind(L"shell:", 0) == 0) {
        const std::wstring label = m_displayTitle.empty() ? m_currentPath : m_displayTitle;
        m_segments.push_back({label, m_currentPath, {}});
        LayoutBreadcrumbs();
        return;
    }

    std::wstring path = m_currentPath;
    while (path.size() > 3 && (path.back() == L'\\' || path.back() == L'/')) {
        path.pop_back();
    }

    // Drive root path: e.g. C:\ or D:\mycode\Etab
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

    // UNC / WSL path: \\server\share\dir1\dir2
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
    m_sepRects.clear();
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
    const int sepW = Scale(12);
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

    // Fit rightmost segments first if path exceeds address bar width.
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
        m_sepRects.push_back(RECT{curX, top, curX + sepW, bottom});
        curX += sepW;
    }

    for (size_t i = firstVis; i < m_segments.size(); ++i) {
        const int w = std::min<int>(widths[i], std::max<int>(Scale(24), rightEdge - curX));
        m_segments[i].rect = RECT{curX, top, curX + w, bottom};
        curX += w;
        if (i + 1 < m_segments.size() && curX + sepW < rightEdge) {
            m_sepRects.push_back(RECT{curX, top, curX + sepW, bottom});
            curX += sepW;
        }
    }
}

void NavBar::SetPath(std::wstring_view path, std::wstring_view displayTitle) {
    m_currentPath.assign(path);
    m_displayTitle.assign(displayTitle);
    RebuildBreadcrumbs();

    if (m_editHwnd && IsWindow(m_editHwnd)) {
        if (!m_editMode || GetFocus() != m_editHwnd) {
            SetWindowTextW(m_editHwnd, m_currentPath.c_str());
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
            tip = L"后退 (Alt+左箭头)";
            break;
        case ButtonId::Forward:
            tip = L"前进 (Alt+右箭头)";
            break;
        case ButtonId::Recent:
            tip = L"最近访问的位置";
            break;
        case ButtonId::Up:
            tip = L"向上 (Alt+上箭头)";
            break;
        case ButtonId::Refresh:
            tip = L"刷新 (F5)";
            break;
        case ButtonId::NewFolder:
            tip = L"新建文件夹 (Ctrl+Shift+N)";
            break;
        case ButtonId::Star:
            tip = L"收藏当前文件夹";
            break;
        case ButtonId::Menu:
            tip = L"菜单与设置";
            break;
        default:
            break;
        }
    }

    if (tip == m_lastTooltipText) {
        return;
    }
    m_lastTooltipText = std::move(tip);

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
    SetWindowTextW(m_editHwnd, m_currentPath.c_str());
    ShowWindow(m_editHwnd, SW_SHOW);
    SetFocus(m_editHwnd);
    SendMessageW(m_editHwnd, EM_SETSEL, 0, -1);
    if (m_hwnd && IsWindow(m_hwnd)) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void NavBar::ExitEditMode(bool restoreText) {
    if (!m_editMode) {
        return;
    }
    m_editMode = false;
    if (m_editHwnd && IsWindow(m_editHwnd)) {
        if (restoreText) {
            SetWindowTextW(m_editHwnd, m_currentPath.c_str());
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
        AppendMenuW(menu, MF_STRING, static_cast<UINT_PTR>(i + 1), m_segments[i].label.c_str());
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

bool NavBar::HandleEditKey(const MSG& msg) {
    if (msg.message != WM_KEYDOWN) {
        return false;
    }

    if (msg.wParam == VK_RETURN) {
        const std::wstring text = ReadEditText();
        ExitEditMode(false);
        if (m_callbacks.onNavigatePath && !text.empty()) {
            m_callbacks.onNavigatePath(text);
        }
        return true;
    }

    if (msg.wParam == VK_ESCAPE) {
        ExitEditMode(true);
        if (m_callbacks.onEscapeAddressBar) {
            m_callbacks.onEscapeAddressBar();
        }
        return true;
    }

    if (msg.wParam == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) {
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

void NavBar::Paint(HDC hdc) {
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

    HPEN divPen = CreatePen(PS_SOLID, 1, RGB(218, 220, 224));
    HGDIOBJ oldPen = SelectObject(memDc, divPen);
    MoveToEx(memDc, 0, h - 1, nullptr);
    LineTo(memDc, w, h - 1);
    SelectObject(memDc, oldPen);
    DeleteObject(divPen);

    SetBkMode(memDc, TRANSPARENT);
    const COLORREF kEnabledIconColor = RGB(45, 48, 52);
    const COLORREF kDisabledIconColor = RGB(185, 189, 194);

    auto drawIconButton = [&](ButtonId id, const wchar_t* glyph, HFONT font, COLORREF enabledColor) {
        const size_t idx = static_cast<size_t>(id);
        RECT br = m_buttonRects[idx];
        const bool enabled = IsButtonEnabled(id);
        if (enabled && m_hoverButton == static_cast<int>(id)) {
            HBRUSH hoverBrush = CreateSolidBrush(RGB(229, 234, 240));
            FillRect(memDc, &br, hoverBrush);
            DeleteObject(hoverBrush);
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
        HPEN sepPen = CreatePen(PS_SOLID, 1, RGB(218, 220, 224));
        HGDIOBJ prevSepPen = SelectObject(memDc, sepPen);
        MoveToEx(memDc, m_dividerX, refRc.top + Scale(4), nullptr);
        LineTo(memDc, m_dividerX, refRc.bottom - Scale(4));
        SelectObject(memDc, prevSepPen);
        DeleteObject(sepPen);
    }

    drawIconButton(ButtonId::NewFolder, kGlyphNewFolder, mainIconFont, kEnabledIconColor);

    if (m_font) {
        SelectObject(memDc, m_font.get());
    }

    const COLORREF boxFill = m_editMode ? RGB(255, 255, 255) : RGB(241, 243, 244);
    const COLORREF boxBorder = m_editMode ? RGB(26, 115, 232) : RGB(218, 220, 224);
    HBRUSH addrBrush = CreateSolidBrush(boxFill);
    HPEN addrPen = CreatePen(PS_SOLID, 1, boxBorder);
    HGDIOBJ prevBrush = SelectObject(memDc, addrBrush);
    HGDIOBJ prevPen = SelectObject(memDc, addrPen);
    Rectangle(memDc, m_addressBoxRect.left, m_addressBoxRect.top, m_addressBoxRect.right, m_addressBoxRect.bottom);
    SelectObject(memDc, prevPen);
    SelectObject(memDc, prevBrush);
    DeleteObject(addrPen);
    DeleteObject(addrBrush);

    // Breadcrumb segments when not editing
    if (!m_editMode) {
        if (m_hasOverflowSegments && !IsRectEmpty(&m_overflowSegRect)) {
            if (m_hoverOverflowSeg) {
                HBRUSH segHover = CreateSolidBrush(RGB(220, 224, 230));
                FillRect(memDc, &m_overflowSegRect, segHover);
                DeleteObject(segHover);
            }
            RECT ovRc = m_overflowSegRect;
            SetTextColor(memDc, RGB(95, 99, 104));
            DrawTextW(memDc, L"\u00AB", 1, &ovRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }

        for (const auto& sepRc : m_sepRects) {
            RECT sr = sepRc;
            SetTextColor(memDc, RGB(128, 134, 139));
            DrawTextW(memDc, L"\u203A", 1, &sr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }

        for (size_t i = m_firstVisibleSegment; i < m_segments.size(); ++i) {
            const auto& seg = m_segments[i];
            if (IsRectEmpty(&seg.rect)) continue;
            if (static_cast<int>(i) == m_hoverSegment) {
                HBRUSH segHover = CreateSolidBrush(RGB(220, 224, 230));
                FillRect(memDc, &seg.rect, segHover);
                DeleteObject(segHover);
            }
            RECT tr = seg.rect;
            tr.left += Scale(4);
            tr.right -= Scale(4);
            SetTextColor(memDc, (i + 1 == m_segments.size()) ? RGB(32, 33, 36) : RGB(80, 84, 90));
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
        HBRUSH starHover = CreateSolidBrush(RGB(224, 227, 231));
        FillRect(memDc, &starRc, starHover);
        DeleteObject(starHover);
    }
    if (mainIconFont) {
        SelectObject(memDc, mainIconFont);
    }
    SetTextColor(memDc, m_bookmarked ? RGB(244, 180, 0) : RGB(95, 99, 104));
    DrawTextW(
        memDc,
        m_bookmarked ? kGlyphStarSolid : kGlyphStarOutline,
        1,
        &starRc,
        DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    // Settings menu button
    drawIconButton(ButtonId::Menu, kGlyphMore, mainIconFont, kEnabledIconColor);

    BitBlt(hdc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);

    if (oldFont) {
        SelectObject(memDc, oldFont);
    }
    SelectObject(memDc, oldBmp);
    DeleteObject(memBmp);
    DeleteDC(memDc);
}

LRESULT NavBar::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;

    case WM_CTLCOLOREDIT: {
        HDC editDc = reinterpret_cast<HDC>(wParam);
        SetTextColor(editDc, RGB(32, 33, 36));
        SetBkColor(editDc, RGB(255, 255, 255));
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
        const bool hitOv = (!m_editMode && hitBtn < 0 && hitSeg < 0 && m_hasOverflowSegments &&
                            PtInRect(&m_overflowSegRect, pt));
        UpdateTooltip(hitBtn);
        if (hitBtn != m_hoverButton || hitSeg != m_hoverSegment || hitOv != m_hoverOverflowSeg) {
            m_hoverButton = hitBtn;
            m_hoverSegment = hitSeg;
            m_hoverOverflowSeg = hitOv;
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        m_trackingMouse = false;
        UpdateTooltip(-1);
        if (m_hoverButton != -1 || m_hoverSegment != -1 || m_hoverOverflowSeg) {
            m_hoverButton = -1;
            m_hoverSegment = -1;
            m_hoverOverflowSeg = false;
            InvalidateRect(m_hwnd, nullptr, FALSE);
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
            case ButtonId::Star:
                if (m_callbacks.onToggleBookmark) m_callbacks.onToggleBookmark();
                return 0;
            case ButtonId::Menu:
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

    default:
        return DefWindowProcW(m_hwnd, msg, wParam, lParam);
    }
}

}  // namespace etab
