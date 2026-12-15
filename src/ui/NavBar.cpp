#include "ui/NavBar.h"

#include <windowsx.h>

#include <algorithm>
#include <array>

namespace etab {
namespace {

constexpr wchar_t kNavBarClassName[] = L"EtabNavBar";
constexpr int kBaseHeightDip = 36;
constexpr wchar_t const* kNavGlyphs[] = {L"\u2190", L"\u2192", L"\u2191", L"\u21BB"};

}  // namespace

NavBar::~NavBar() {
    if (m_hwnd && IsWindow(m_hwnd)) {
        DestroyWindow(m_hwnd);
    }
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

bool NavBar::Create(HWND parentHwnd, UINT dpi, NavBarCallbacks callbacks) {
    m_dpi = dpi ? dpi : 96;
    m_callbacks = std::move(callbacks);
    m_editBrush.reset(CreateSolidBrush(RGB(241, 243, 244)));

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
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_LEFT | ES_AUTOHSCROLL,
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
    const int btnTop = std::max(0, (clientH - btnSize) / 2);

    int curX = padX;
    for (int i = 0; i < 4; ++i) {
        m_buttonRects[static_cast<size_t>(i)] = RECT{curX, btnTop, curX + btnSize, btnTop + btnSize};
        curX += btnSize + btnGap;
    }

    curX += Scale(6);
    const int menuBtnSize = Scale(26);
    const int menuGap = Scale(4);
    m_buttonRects[static_cast<size_t>(ButtonId::Menu)] = RECT{
        std::max(curX, clientW - padX - menuBtnSize),
        btnTop,
        clientW - padX,
        btnTop + btnSize};

    const int boxRight = std::max<int>(
        curX + Scale(48),
        static_cast<int>(m_buttonRects[static_cast<size_t>(ButtonId::Menu)].left) - menuGap);
    m_addressBoxRect = RECT{curX, btnTop, boxRight, btnTop + btnSize};

    const int starSize = Scale(24);
    m_buttonRects[static_cast<size_t>(ButtonId::Star)] = RECT{
        std::max(m_addressBoxRect.left, m_addressBoxRect.right - starSize - Scale(2)),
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
}

void NavBar::SetPath(std::wstring_view path) {
    m_currentPath.assign(path);
    if (m_editHwnd && IsWindow(m_editHwnd)) {
        if (GetFocus() != m_editHwnd) {
            SetWindowTextW(m_editHwnd, m_currentPath.c_str());
        }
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

void NavBar::FocusAddressBar() {
    if (!m_editHwnd || !IsWindow(m_editHwnd)) {
        return;
    }
    SetFocus(m_editHwnd);
    SendMessageW(m_editHwnd, EM_SETSEL, 0, -1);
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
        if (m_callbacks.onNavigatePath && !text.empty()) {
            m_callbacks.onNavigatePath(text);
        }
        return true;
    }

    if (msg.wParam == VK_ESCAPE) {
        if (m_editHwnd) {
            SetWindowTextW(m_editHwnd, m_currentPath.c_str());
        }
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
    for (int i = 0; i < 4; ++i) {
        RECT br = m_buttonRects[static_cast<size_t>(i)];
        if (i == m_hoverButton) {
            HBRUSH hoverBrush = CreateSolidBrush(RGB(232, 234, 237));
            FillRect(memDc, &br, hoverBrush);
            DeleteObject(hoverBrush);
        }
        SetTextColor(memDc, RGB(60, 64, 67));
        DrawTextW(memDc, kNavGlyphs[i], -1, &br, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }

    HBRUSH addrBrush = CreateSolidBrush(RGB(241, 243, 244));
    HPEN addrPen = CreatePen(PS_SOLID, 1, RGB(218, 220, 224));
    HGDIOBJ prevBrush = SelectObject(memDc, addrBrush);
    HGDIOBJ prevPen = SelectObject(memDc, addrPen);
    Rectangle(memDc, m_addressBoxRect.left, m_addressBoxRect.top, m_addressBoxRect.right, m_addressBoxRect.bottom);
    SelectObject(memDc, prevPen);
    SelectObject(memDc, prevBrush);
    DeleteObject(addrPen);
    DeleteObject(addrBrush);

    // Bookmark star inside right end of address box
    RECT starRc = m_buttonRects[static_cast<size_t>(ButtonId::Star)];
    if (m_hoverButton == static_cast<int>(ButtonId::Star)) {
        HBRUSH starHover = CreateSolidBrush(RGB(224, 227, 231));
        FillRect(memDc, &starRc, starHover);
        DeleteObject(starHover);
    }
    SetTextColor(memDc, m_bookmarked ? RGB(244, 180, 0) : RGB(95, 99, 104));
    DrawTextW(
        memDc,
        m_bookmarked ? L"\u2605" : L"\u2606",
        1,
        &starRc,
        DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    // Settings menu button ('⋮')
    RECT menuRc = m_buttonRects[static_cast<size_t>(ButtonId::Menu)];
    if (m_hoverButton == static_cast<int>(ButtonId::Menu)) {
        HBRUSH menuHover = CreateSolidBrush(RGB(232, 234, 237));
        FillRect(memDc, &menuRc, menuHover);
        DeleteObject(menuHover);
    }
    SetTextColor(memDc, RGB(60, 64, 67));
    DrawTextW(memDc, L"\u22EE", 1, &menuRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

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
        SetBkColor(editDc, RGB(241, 243, 244));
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
        int hit = HitTestButton(pt);
        if (hit != m_hoverButton) {
            m_hoverButton = hit;
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        m_trackingMouse = false;
        if (m_hoverButton != -1) {
            m_hoverButton = -1;
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return 0;

    case WM_LBUTTONDOWN: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        int hit = HitTestButton(pt);
        switch (static_cast<ButtonId>(hit)) {
        case ButtonId::Back:
            if (m_callbacks.onBack) m_callbacks.onBack();
            break;
        case ButtonId::Forward:
            if (m_callbacks.onForward) m_callbacks.onForward();
            break;
        case ButtonId::Up:
            if (m_callbacks.onUp) m_callbacks.onUp();
            break;
        case ButtonId::Refresh:
            if (m_callbacks.onRefresh) m_callbacks.onRefresh();
            break;
        case ButtonId::Star:
            if (m_callbacks.onToggleBookmark) m_callbacks.onToggleBookmark();
            break;
        case ButtonId::Menu:
            if (m_callbacks.onOpenMenu) {
                const RECT& mr = m_buttonRects[static_cast<size_t>(ButtonId::Menu)];
                POINT screenPt{mr.right, mr.bottom + 2};
                ClientToScreen(m_hwnd, &screenPt);
                m_callbacks.onOpenMenu(screenPt);
            }
            break;
        default:
            break;
        }
        return 0;
    }

    default:
        return DefWindowProcW(m_hwnd, msg, wParam, lParam);
    }
}

}  // namespace etab
