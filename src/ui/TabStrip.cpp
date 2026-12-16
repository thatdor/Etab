#include "ui/TabStrip.h"

#include <windowsx.h>

#include <algorithm>
#include <cmath>

namespace etab {
namespace {

constexpr wchar_t kTabStripClassName[] = L"EtabTabStrip";
constexpr int kBaseHeightDip = 30;
constexpr int kPinnedTabWidthDip = 34;
constexpr int kTabMinWidthDip = 72;
constexpr int kTabMaxWidthDip = 220;
constexpr int kNewBtnWidthDip = 28;
constexpr int kCaptionBtnWidthDip = 46;

}  // namespace

TabStrip::~TabStrip() {
    if (m_hwnd && IsWindow(m_hwnd)) {
        DestroyWindow(m_hwnd);
    }
    m_hwnd = nullptr;
}

int TabStrip::Scale(int dip) const noexcept {
    return MulDiv(dip, static_cast<int>(m_dpi), 96);
}

int TabStrip::PreferredHeight() const noexcept {
    return Scale(kBaseHeightDip);
}

void TabStrip::EnsureClassRegistered(HINSTANCE hInst) {
    static bool s_registered = false;
    if (s_registered) {
        return;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = &TabStrip::WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kTabStripClassName;
    if (RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
        s_registered = true;
    }
}

LRESULT CALLBACK TabStrip::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        auto* self = static_cast<TabStrip*>(cs->lpCreateParams);
        self->m_hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }

    auto* self = reinterpret_cast<TabStrip*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) {
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    LRESULT res = self->HandleMessage(msg, wParam, lParam);
    if (msg == WM_NCDESTROY) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        self->m_hwnd = nullptr;
    }
    return res;
}

bool TabStrip::Create(HWND parentHwnd, UINT dpi, TabStripCallbacks callbacks) {
    m_dpi = dpi ? dpi : 96;
    m_callbacks = std::move(callbacks);

    const HINSTANCE hInst = GetModuleHandleW(nullptr);
    EnsureClassRegistered(hInst);
    RebuildFont();

    HWND hwnd = CreateWindowExW(
        0,
        kTabStripClassName,
        L"",
        WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
        0,
        0,
        100,
        PreferredHeight(),
        parentHwnd,
        nullptr,
        hInst,
        this);
    return hwnd != nullptr;
}

void TabStrip::SetBounds(int x, int y, int width, int height) {
    if (!m_hwnd) {
        return;
    }
    SetWindowPos(m_hwnd, nullptr, x, y, std::max(1, width), std::max(1, height), SWP_NOZORDER | SWP_NOACTIVATE);
    RecomputeLayouts();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void TabStrip::SetDpi(UINT dpi) {
    m_dpi = dpi ? dpi : 96;
    RebuildFont();
    RecomputeLayouts();
    if (m_hwnd) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void TabStrip::SetItems(std::vector<TabStripItem> items) {
    m_items = std::move(items);
    RecomputeLayouts();
    if (m_hwnd) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void TabStrip::SetMaximized(bool maximized) {
    if (m_maximized != maximized) {
        m_maximized = maximized;
        if (m_hwnd) {
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
    }
}

void TabStrip::SetWindowActive(bool active) {
    if (m_windowActive != active) {
        m_windowActive = active;
        if (m_hwnd) {
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
    }
}

bool TabStrip::IsCaptionDragPoint(POINT clientPt) const noexcept {
    if (!m_maximized && clientPt.y < Scale(4)) {
        return false;
    }
    return HitTest(clientPt).zone == HitZone::None;
}

void TabStrip::RebuildFont() {
    LOGFONTW lf{};
    lf.lfHeight = -MulDiv(9, static_cast<int>(m_dpi), 72);
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(lf.lfFaceName, L"Segoe UI");
    m_font.reset(CreateFontIndirectW(&lf));
}

void TabStrip::RecomputeLayouts() {
    m_layouts.clear();
    m_newTabRect = {};
    m_minRect = {};
    m_maxRect = {};
    m_closeWinRect = {};
    if (!m_hwnd) {
        return;
    }

    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    const int clientW = rc.right - rc.left;
    const int clientH = rc.bottom - rc.top;
    const int topPad = Scale(4);
    const int leftPad = Scale(6);
    const int gap = Scale(2);
    const int newBtnW = Scale(kNewBtnWidthDip);
    const int closeSize = Scale(16);
    const int capW = Scale(kCaptionBtnWidthDip);
    const int capTotalW = capW * 3;
    const int dragReserve = Scale(24);

    m_closeWinRect = RECT{clientW - capW, 0, clientW, clientH};
    m_maxRect = RECT{clientW - capW * 2, 0, clientW - capW, clientH};
    m_minRect = RECT{clientW - capW * 3, 0, clientW - capW * 2, clientH};

    const int pinnedW = Scale(kPinnedTabWidthDip);
    int pinnedCount = 0;
    int normalCount = 0;
    for (const auto& item : m_items) {
        if (item.pinned) {
            ++pinnedCount;
        } else {
            ++normalCount;
        }
    }

    const int tabsRightLimit = std::max(leftPad, clientW - capTotalW - newBtnW - dragReserve);
    const int pinnedTotalW = pinnedCount * (pinnedW + gap);
    const int availNormalW = std::max(0, tabsRightLimit - leftPad - pinnedTotalW);

    int normalTabW = Scale(kTabMaxWidthDip);
    if (normalCount > 0) {
        const int totalGap = std::max(0, normalCount - 1) * gap;
        const int perTab = (availNormalW - totalGap) / normalCount;
        normalTabW = std::clamp(perTab, Scale(kTabMinWidthDip), Scale(kTabMaxWidthDip));
    }

    int curX = leftPad;
    m_layouts.reserve(m_items.size());
    for (size_t i = 0; i < m_items.size(); ++i) {
        const bool isPinned = m_items[i].pinned;
        const int w = isPinned ? pinnedW : normalTabW;
        if (curX + w > clientW - capTotalW - newBtnW - Scale(6) && i > 0) {
            break;
        }
        TabLayout layout{};
        layout.tabRect = RECT{curX, topPad, curX + w, clientH};
        if (!isPinned) {
            const int closeRight = layout.tabRect.right - Scale(6);
            const int closeTop = topPad + ((clientH - topPad) - closeSize) / 2;
            layout.closeRect = RECT{closeRight - closeSize, closeTop, closeRight, closeTop + closeSize};
        }
        m_layouts.push_back(layout);
        curX += w + gap;
    }

    const int newBtnH = Scale(22);
    const int btnTop = topPad + ((clientH - topPad) - newBtnH) / 2;
    const int btnX = std::min(curX + Scale(4), std::max(leftPad, clientW - capTotalW - newBtnW - Scale(6)));
    m_newTabRect = RECT{btnX, btnTop, btnX + newBtnW, btnTop + newBtnH};
}

TabStrip::HitResult TabStrip::HitTest(POINT pt) const noexcept {
    if (PtInRect(&m_closeWinRect, pt)) {
        return {HitZone::CloseWinButton, 0};
    }
    if (PtInRect(&m_maxRect, pt)) {
        return {HitZone::MaxButton, 0};
    }
    if (PtInRect(&m_minRect, pt)) {
        return {HitZone::MinButton, 0};
    }
    for (size_t i = 0; i < m_layouts.size(); ++i) {
        if (!IsRectEmpty(&m_layouts[i].closeRect) && PtInRect(&m_layouts[i].closeRect, pt)) {
            return {HitZone::CloseButton, i};
        }
        if (PtInRect(&m_layouts[i].tabRect, pt)) {
            return {HitZone::Tab, i};
        }
    }
    if (PtInRect(&m_newTabRect, pt)) {
        return {HitZone::NewTabButton, 0};
    }
    return {HitZone::None, 0};
}

void TabStrip::DrawCaptionGlyph(HDC hdc, HitZone zone, const RECT& rc, COLORREF color) const {
    const int cx = (rc.left + rc.right) / 2;
    const int cy = (rc.top + rc.bottom) / 2;
    const int s = Scale(5);

    HPEN pen = CreatePen(PS_SOLID, std::max(1, Scale(1)), color);
    HGDIOBJ oldPen = SelectObject(hdc, pen);
    HGDIOBJ oldBr = SelectObject(hdc, GetStockObject(NULL_BRUSH));

    if (zone == HitZone::MinButton) {
        MoveToEx(hdc, cx - s, cy, nullptr);
        LineTo(hdc, cx + s + 1, cy);
    } else if (zone == HitZone::MaxButton) {
        if (m_maximized) {
            const int off = Scale(2);
            Rectangle(hdc, cx - s + off, cy - s, cx + s + 1, cy + s - off + 1);
            Rectangle(hdc, cx - s, cy - s + off, cx + s - off + 1, cy + s + 1);
        } else {
            Rectangle(hdc, cx - s, cy - s, cx + s + 1, cy + s + 1);
        }
    } else if (zone == HitZone::CloseWinButton) {
        MoveToEx(hdc, cx - s, cy - s, nullptr);
        LineTo(hdc, cx + s + 1, cy + s + 1);
        MoveToEx(hdc, cx + s, cy - s, nullptr);
        LineTo(hdc, cx - s - 1, cy + s + 1);
    }

    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldPen);
    DeleteObject(pen);
}

void TabStrip::Paint(HDC hdc) {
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

    const COLORREF stripBg = m_windowActive ? RGB(222, 225, 230) : RGB(236, 238, 242);
    HBRUSH bgBrush = CreateSolidBrush(stripBg);
    FillRect(memDc, &rc, bgBrush);
    DeleteObject(bgBrush);

    // Bottom hairline divider
    HPEN divPen = CreatePen(PS_SOLID, 1, RGB(200, 204, 210));
    HGDIOBJ oldPen = SelectObject(memDc, divPen);
    MoveToEx(memDc, 0, h - 1, nullptr);
    LineTo(memDc, w, h - 1);
    SelectObject(memDc, oldPen);
    DeleteObject(divPen);

    SetBkMode(memDc, TRANSPARENT);
    const int iconSize = Scale(16);

    for (size_t i = 0; i < m_layouts.size() && i < m_items.size(); ++i) {
        const auto& item = m_items[i];
        const auto& layout = m_layouts[i];
        const bool isTabHovered =
            (m_hover.zone == HitZone::Tab || m_hover.zone == HitZone::CloseButton) &&
            m_hover.index == i;

        COLORREF fillColor = stripBg;
        if (item.active) {
            fillColor = RGB(255, 255, 255);
        } else if (isTabHovered) {
            fillColor = RGB(238, 240, 244);
        }

        HBRUSH tabBrush = CreateSolidBrush(fillColor);
        FillRect(memDc, &layout.tabRect, tabBrush);
        DeleteObject(tabBrush);

        if (item.active) {
            HPEN borderPen = CreatePen(PS_SOLID, 1, RGB(200, 204, 210));
            HGDIOBJ prevPen = SelectObject(memDc, borderPen);
            MoveToEx(memDc, layout.tabRect.left, layout.tabRect.bottom - 1, nullptr);
            LineTo(memDc, layout.tabRect.left, layout.tabRect.top);
            LineTo(memDc, layout.tabRect.right - 1, layout.tabRect.top);
            LineTo(memDc, layout.tabRect.right - 1, layout.tabRect.bottom);
            SelectObject(memDc, prevPen);
            DeleteObject(borderPen);
        } else {
            HPEN sepPen = CreatePen(PS_SOLID, 1, RGB(194, 198, 204));
            HGDIOBJ prevPen = SelectObject(memDc, sepPen);
            MoveToEx(memDc, layout.tabRect.right, layout.tabRect.top + Scale(4), nullptr);
            LineTo(memDc, layout.tabRect.right, layout.tabRect.bottom - Scale(5));
            SelectObject(memDc, prevPen);
            DeleteObject(sepPen);
        }

        if (item.pinned) {
            if (item.icon) {
                const int iconX = layout.tabRect.left + ((layout.tabRect.right - layout.tabRect.left) - iconSize) / 2;
                const int iconY = layout.tabRect.top + ((layout.tabRect.bottom - layout.tabRect.top) - iconSize) / 2;
                DrawIconEx(memDc, iconX, iconY, item.icon, iconSize, iconSize, 0, nullptr, DI_NORMAL);
            }
        } else {
            int textLeft = layout.tabRect.left + Scale(8);
            if (item.icon) {
                const int iconTop = layout.tabRect.top + ((layout.tabRect.bottom - layout.tabRect.top) - iconSize) / 2;
                DrawIconEx(memDc, textLeft, iconTop, item.icon, iconSize, iconSize, 0, nullptr, DI_NORMAL);
                textLeft += iconSize + Scale(6);
            }

            RECT textRect{
                textLeft,
                layout.tabRect.top,
                layout.closeRect.left - Scale(4),
                layout.tabRect.bottom};
            SetTextColor(memDc, item.active ? RGB(32, 33, 36) : RGB(75, 78, 84));
            DrawTextW(
                memDc,
                item.title.c_str(),
                static_cast<int>(item.title.size()),
                &textRect,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

            const bool isCloseHover = m_hover.zone == HitZone::CloseButton && m_hover.index == i;
            if (isCloseHover) {
                HBRUSH closeBg = CreateSolidBrush(RGB(210, 214, 220));
                FillRect(memDc, &layout.closeRect, closeBg);
                DeleteObject(closeBg);
            }
            RECT closeRc = layout.closeRect;
            SetTextColor(memDc, isCloseHover ? RGB(20, 20, 20) : RGB(105, 110, 118));
            DrawTextW(memDc, L"\u00D7", 1, &closeRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
    }

    // '+' New Tab button
    if (m_hover.zone == HitZone::NewTabButton) {
        HBRUSH plusBg = CreateSolidBrush(RGB(205, 209, 216));
        FillRect(memDc, &m_newTabRect, plusBg);
        DeleteObject(plusBg);
    }
    RECT plusRc = m_newTabRect;
    SetTextColor(memDc, RGB(60, 64, 67));
    DrawTextW(memDc, L"+", 1, &plusRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    // Caption buttons (Minimize, Maximize/Restore, Close)
    const COLORREF capGlyphColor = m_windowActive ? RGB(32, 33, 36) : RGB(115, 120, 128);
    auto paintCapBtn = [&](HitZone zone, const RECT& r, bool isClose) {
        const bool hov = (m_hover.zone == zone);
        if (hov) {
            HBRUSH br = CreateSolidBrush(isClose ? RGB(232, 17, 35) : RGB(205, 209, 216));
            FillRect(memDc, &r, br);
            DeleteObject(br);
        }
        DrawCaptionGlyph(memDc, zone, r, (hov && isClose) ? RGB(255, 255, 255) : capGlyphColor);
    };
    paintCapBtn(HitZone::MinButton, m_minRect, false);
    paintCapBtn(HitZone::MaxButton, m_maxRect, false);
    paintCapBtn(HitZone::CloseWinButton, m_closeWinRect, true);

    BitBlt(hdc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);

    if (oldFont) {
        SelectObject(memDc, oldFont);
    }
    SelectObject(memDc, oldBmp);
    DeleteObject(memBmp);
    DeleteDC(memDc);
}

LRESULT TabStrip::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;

    case WM_NCHITTEST: {
        POINT screenPt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        POINT pt = screenPt;
        ScreenToClient(m_hwnd, &pt);
        if (!m_maximized && pt.y < Scale(4)) {
            return HTTRANSPARENT;
        }
        if (HitTest(pt).zone == HitZone::None) {
            return HTTRANSPARENT;
        }
        return HTCLIENT;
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

        if (m_mouseDownOnTab && (wParam & MK_LBUTTON)) {
            if (!m_draggingTab) {
                const int dragThresh = std::max(4, GetSystemMetrics(SM_CXDRAG));
                if (std::abs(pt.x - m_dragStartPt.x) >= dragThresh ||
                    std::abs(pt.y - m_dragStartPt.y) >= dragThresh) {
                    m_draggingTab = true;
                    SetCapture(m_hwnd);
                }
            }
            if (m_draggingTab && m_dragTabIndex < m_layouts.size()) {
                RECT stripRc{};
                GetClientRect(m_hwnd, &stripRc);
                if (pt.y >= -Scale(12) && pt.y <= stripRc.bottom + Scale(12)) {
                    for (size_t i = 0; i < m_layouts.size(); ++i) {
                        if (i == m_dragTabIndex) continue;
                        const RECT& r = m_layouts[i].tabRect;
                        const int mid = (r.left + r.right) / 2;
                        const bool moveRight = (i > m_dragTabIndex && pt.x > mid);
                        const bool moveLeft = (i < m_dragTabIndex && pt.x < mid);
                        if ((moveRight || moveLeft) && m_items[i].pinned == m_items[m_dragTabIndex].pinned) {
                            const size_t from = m_dragTabIndex;
                            m_dragTabIndex = i;
                            if (m_callbacks.onReorderTab) {
                                m_callbacks.onReorderTab(from, i);
                            }
                            break;
                        }
                    }
                }
                if (m_callbacks.onTabDragMove) {
                    POINT screenPt = pt;
                    ClientToScreen(m_hwnd, &screenPt);
                    m_callbacks.onTabDragMove(m_dragTabIndex, screenPt);
                }
                return 0;
            }
        }

        HitResult hit = HitTest(pt);
        if (hit.zone != m_hover.zone || hit.index != m_hover.index) {
            m_hover = hit;
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        m_trackingMouse = false;
        if (m_hover.zone != HitZone::None) {
            m_hover = {};
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return 0;

    case WM_LBUTTONDOWN: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        HitResult hit = HitTest(pt);
        if (hit.zone == HitZone::CloseButton && m_callbacks.onCloseTab) {
            m_callbacks.onCloseTab(hit.index);
        } else if (hit.zone == HitZone::Tab) {
            m_mouseDownOnTab = true;
            m_draggingTab = false;
            m_dragTabIndex = hit.index;
            m_dragStartPt = pt;
            if (m_callbacks.onSelectTab) {
                m_callbacks.onSelectTab(hit.index);
            }
        } else if (hit.zone == HitZone::NewTabButton && m_callbacks.onNewTab) {
            m_callbacks.onNewTab();
        } else if (hit.zone == HitZone::MinButton && m_callbacks.onMinimize) {
            m_callbacks.onMinimize();
        } else if (hit.zone == HitZone::MaxButton && m_callbacks.onMaximizeRestore) {
            m_callbacks.onMaximizeRestore();
        } else if (hit.zone == HitZone::CloseWinButton && m_callbacks.onCloseWindow) {
            m_callbacks.onCloseWindow();
        }
        return 0;
    }

    case WM_LBUTTONUP: {
        const bool wasDragging = m_draggingTab;
        const size_t draggedIdx = m_dragTabIndex;
        m_mouseDownOnTab = false;
        m_draggingTab = false;
        if (wasDragging) {
            ReleaseCapture();
            if (m_callbacks.onTabDragEnd) {
                POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                ClientToScreen(m_hwnd, &pt);
                m_callbacks.onTabDragEnd(draggedIdx, pt);
            }
        }
        return 0;
    }

    case WM_CAPTURECHANGED:
        if (m_draggingTab && m_callbacks.onTabDragCancel) {
            m_callbacks.onTabDragCancel();
        }
        m_mouseDownOnTab = false;
        m_draggingTab = false;
        return 0;

    case WM_MBUTTONDOWN: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        HitResult hit = HitTest(pt);
        if ((hit.zone == HitZone::Tab || hit.zone == HitZone::CloseButton) && m_callbacks.onCloseTab) {
            m_callbacks.onCloseTab(hit.index);
        }
        return 0;
    }

    case WM_RBUTTONUP: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        HitResult hit = HitTest(pt);
        if ((hit.zone == HitZone::Tab || hit.zone == HitZone::CloseButton) && m_callbacks.onTabContextMenu) {
            POINT screenPt = pt;
            ClientToScreen(m_hwnd, &screenPt);
            m_callbacks.onTabContextMenu(hit.index, screenPt);
        }
        return 0;
    }

    case WM_LBUTTONDBLCLK: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        HitResult hit = HitTest(pt);
        if (hit.zone == HitZone::None && m_callbacks.onNewTab) {
            m_callbacks.onNewTab();
        }
        return 0;
    }

    default:
        return DefWindowProcW(m_hwnd, msg, wParam, lParam);
    }
}

}  // namespace etab
