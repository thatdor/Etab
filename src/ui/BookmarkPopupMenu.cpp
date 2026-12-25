#include "ui/BookmarkPopupMenu.h"

#include "app/I18n.h"
#include "ui/Theme.h"

#include <windowsx.h>

#include <algorithm>
#include <cmath>

namespace etab {
namespace {

constexpr wchar_t kPopupClassName[] = L"EtabBookmarkPopup";
constexpr UINT kMsgIconReady = WM_APP + 21;

}  // namespace

BookmarkPopupMenu::BookmarkPopupMenu(BookmarkMenuController* controller,
                                     size_t depth,
                                     std::string parentFolderId,
                                     size_t indexOffset)
    : m_controller(controller),
      m_depth(depth),
      m_parentFolderId(std::move(parentFolderId)),
      m_indexOffset(indexOffset) {}

BookmarkPopupMenu::~BookmarkPopupMenu() {
    Destroy();
}

int BookmarkPopupMenu::Scale(int dip) const noexcept {
    return MulDiv(dip, static_cast<int>(m_dpi), 96);
}

void BookmarkPopupMenu::EnsureClassRegistered(HINSTANCE hInst) {
    static bool s_registered = false;
    if (s_registered) {
        return;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DROPSHADOW;
    wc.lpfnWndProc = &BookmarkPopupMenu::WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kPopupClassName;
    if (RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
        s_registered = true;
    }
}

LRESULT CALLBACK BookmarkPopupMenu::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        auto* self = static_cast<BookmarkPopupMenu*>(cs->lpCreateParams);
        self->m_hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }

    auto* self = reinterpret_cast<BookmarkPopupMenu*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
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

void BookmarkPopupMenu::RebuildFont() {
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
}

void BookmarkPopupMenu::ComputeGeometry(POINT screenPos, const RECT* anchorRect, RECT& outRect) {
    m_rowHeight = Scale(28);
    const int padY = Scale(4);
    const int iconArea = Scale(34);
    const int arrowArea = Scale(22);
    const int minW = Scale(180);
    const int maxW = Scale(340);

    int measuredMax = minW;
    HDC screenDc = GetDC(nullptr);
    HGDIOBJ oldFont = (screenDc && m_font) ? SelectObject(screenDc, m_font.get()) : nullptr;
    for (const auto* item : m_items) {
        if (!item) continue;
        RECT tr{};
        const std::wstring& txt = item->title.empty() ? item->path : item->title;
        if (screenDc && !txt.empty()) {
            DrawTextW(screenDc, txt.c_str(), static_cast<int>(txt.size()), &tr, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
            measuredMax = std::max<int>(measuredMax, iconArea + (tr.right - tr.left) + arrowArea + Scale(16));
        }
    }
    if (screenDc && oldFont) {
        SelectObject(screenDc, oldFont);
    }
    if (screenDc) {
        ReleaseDC(nullptr, screenDc);
    }

    HMONITOR mon = MonitorFromPoint(screenPos, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    RECT work{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    if (GetMonitorInfoW(mon, &mi)) {
        work = mi.rcWork;
    }

    const int maxPopupH = std::max(m_rowHeight + padY * 2, static_cast<int>(work.bottom - work.top) - Scale(16));
    m_maxVisibleRows = std::max(1, (maxPopupH - padY * 2) / m_rowHeight);
    const int rowCount = std::max<int>(1, static_cast<int>(m_items.size()));
    const int visibleRows = std::clamp(rowCount, 1, m_maxVisibleRows);
    const bool hasScroll = static_cast<int>(m_items.size()) > m_maxVisibleRows;
    if (hasScroll) {
        measuredMax += Scale(6);
    }
    const int maxScroll = std::max(0, static_cast<int>(m_items.size()) - m_maxVisibleRows);
    m_scrollOffset = std::clamp(m_scrollOffset, 0, maxScroll);

    m_width = std::clamp(measuredMax, minW, maxW);
    m_height = padY * 2 + visibleRows * m_rowHeight;

    int x = screenPos.x;
    int y = screenPos.y;
    if (x + m_width > work.right) {
        if (anchorRect) {
            x = anchorRect->left - m_width + Scale(2);
        } else {
            x = work.right - m_width;
        }
    }
    if (x < work.left) {
        x = work.left;
    }
    if (y + m_height > work.bottom) {
        y = std::max<int>(work.top, work.bottom - m_height);
    }

    outRect = RECT{x, y, x + m_width, y + m_height};
}

bool BookmarkPopupMenu::Create(HWND ownerHwnd,
                               POINT screenPos,
                               const RECT* anchorRect,
                               UINT dpi,
                               std::vector<const BookmarkNode*> items,
                               IconCache* iconCache) {
    m_dpi = dpi ? dpi : 96;
    m_items = std::move(items);
    m_iconCache = iconCache;

    const HINSTANCE hInst = GetModuleHandleW(nullptr);
    EnsureClassRegistered(hInst);
    RebuildFont();

    RECT rc{};
    ComputeGeometry(screenPos, anchorRect, rc);

    HWND hwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
        kPopupClassName,
        L"",
        WS_POPUP | WS_CLIPSIBLINGS,
        rc.left,
        rc.top,
        rc.right - rc.left,
        rc.bottom - rc.top,
        ownerHwnd,
        nullptr,
        hInst,
        this);
    if (!hwnd) {
        return false;
    }

    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    UpdateWindow(hwnd);
    return true;
}

void BookmarkPopupMenu::Destroy() {
    if (m_controller && m_controller->m_dragSourceMenu == this) {
        m_controller->m_dragSourceMenu = nullptr;
    }
    if (m_hwnd && IsWindow(m_hwnd)) {
        DestroyWindow(m_hwnd);
    }
    m_backBuffer.Reset();
    m_hwnd = nullptr;
}

void BookmarkPopupMenu::RebindItems(std::vector<const BookmarkNode*> items) {
    m_items = std::move(items);
    m_hoverIndex = -1;
    m_openChildIndex = -1;
    m_wheelRemainder = 0;
    const int maxScroll = std::max(0, static_cast<int>(m_items.size()) - m_maxVisibleRows);
    m_scrollOffset = std::clamp(m_scrollOffset, 0, maxScroll);
    if (m_hwnd && IsWindow(m_hwnd)) {
        RECT winRc{};
        GetWindowRect(m_hwnd, &winRc);
        RECT newRc{};
        ComputeGeometry(POINT{winRc.left, winRc.top}, nullptr, newRc);
        SetWindowPos(
            m_hwnd,
            nullptr,
            newRc.left,
            newRc.top,
            newRc.right - newRc.left,
            newRc.bottom - newRc.top,
            SWP_NOZORDER | SWP_NOACTIVATE);
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void BookmarkPopupMenu::Repaint() {
    if (m_hwnd && IsWindow(m_hwnd)) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void BookmarkPopupMenu::ClearDragFeedback() {
    const bool hadFeedback = (m_dropLineY >= 0 || m_dropHighlightRow >= 0 || m_dropIntoEmpty);
    m_dropLineY = -1;
    m_dropHighlightRow = -1;
    m_dropInsertIndex = -1;
    m_dropTargetFolderId.clear();
    m_dropIntoEmpty = false;
    if (hadFeedback) {
        Repaint();
    }
}

const BookmarkNode* BookmarkPopupMenu::ItemAt(size_t index) const noexcept {
    if (index >= m_items.size()) {
        return nullptr;
    }
    return m_items[index];
}

RECT BookmarkPopupMenu::ItemRect(size_t index) const noexcept {
    if (index >= m_items.size()) {
        return {};
    }
    const int visRow = static_cast<int>(index) - m_scrollOffset;
    if (visRow < 0 || visRow >= m_maxVisibleRows) {
        return {};
    }
    const bool hasScroll = static_cast<int>(m_items.size()) > m_maxVisibleRows;
    const int scrollReserve = hasScroll ? Scale(6) : 0;
    const int padY = Scale(4);
    const int top = padY + visRow * m_rowHeight;
    return RECT{Scale(4), top, std::max(Scale(4), m_width - Scale(4) - scrollReserve), top + m_rowHeight};
}

int BookmarkPopupMenu::HitTestIndex(POINT clientPt) const noexcept {
    if (m_items.empty()) {
        return -1;
    }
    const size_t start = static_cast<size_t>(std::max(0, m_scrollOffset));
    const size_t end = std::min(m_items.size(), start + static_cast<size_t>(std::max(1, m_maxVisibleRows)));
    for (size_t i = start; i < end; ++i) {
        RECT r = ItemRect(i);
        if (!IsRectEmpty(&r) && PtInRect(&r, clientPt)) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void BookmarkPopupMenu::Paint(HDC hdc) {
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

    FillSolidRect(memDc, rc, m_dropIntoEmpty ? pal.accentFill : pal.popupBg);
    FrameSolidRect(memDc, {0, 0, w, h}, pal.popupBorder);

    SetBkMode(memDc, TRANSPARENT);

    if (m_items.empty()) {
        RECT emptyRc{Scale(12), Scale(6), w - Scale(12), h - Scale(6)};
        SetTextColor(memDc, pal.textSecondary);
        DrawTextW(memDc, Tr(L"(空文件夹)", L"(Empty)"), -1, &emptyRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    } else {
        const int iconSize = Scale(16);
        const size_t start = static_cast<size_t>(std::max(0, m_scrollOffset));
        const size_t end = std::min(m_items.size(), start + static_cast<size_t>(std::max(1, m_maxVisibleRows)));
        for (size_t i = start; i < end; ++i) {
            const BookmarkNode* item = m_items[i];
            if (!item) continue;

            RECT ir = ItemRect(i);
            if (IsRectEmpty(&ir)) continue;
            const bool isDropTargetRow = (static_cast<int>(i) == m_dropHighlightRow);
            const bool activeRow = (static_cast<int>(i) == m_hoverIndex || static_cast<int>(i) == m_openChildIndex);
            COLORREF rowBg = pal.popupBg;
            if (isDropTargetRow) {
                rowBg = pal.accentFill;
                FillSolidRect(memDc, ir, rowBg);
            } else if (activeRow) {
                rowBg = pal.rowSelectBg;
                FillSolidRect(memDc, ir, rowBg);
            }

            const int iy = ir.top + ((ir.bottom - ir.top) - iconSize) / 2;
            const RECT iconRc{ir.left + Scale(6), iy, ir.left + Scale(6) + iconSize, iy + iconSize};
            if (item->type == BookmarkNodeType::Folder) {
                DrawBookmarkFolderIcon(memDc, iconRc, m_folderIconStyle, m_iconCache,
                                       m_iconFont.get(), m_font.get(), pal, rowBg);
            } else {
                HICON icon = m_iconCache ? m_iconCache->GetIconOrRequest(item->path, m_hwnd, kMsgIconReady) : nullptr;
                if (icon) {
                    DrawIconEx(memDc, iconRc.left, iconRc.top, icon, iconSize, iconSize, 0, nullptr, DI_NORMAL);
                }
            }

            RECT tr{
                ir.left + Scale(28),
                ir.top,
                ir.right - (item->type == BookmarkNodeType::Folder ? Scale(20) : Scale(8)),
                ir.bottom};
            SetTextColor(memDc, pal.textPrimary);
            const std::wstring& label = item->title.empty() ? item->path : item->title;
            DrawTextW(
                memDc,
                label.c_str(),
                static_cast<int>(label.size()),
                &tr,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

            if (item->type == BookmarkNodeType::Folder) {
                RECT ar{ir.right - Scale(18), ir.top, ir.right - Scale(4), ir.bottom};
                SetTextColor(memDc, pal.textSecondary);
                DrawTextW(memDc, L"\u203A", 1, &ar, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }
        }
    }

    if (static_cast<int>(m_items.size()) > m_maxVisibleRows) {
        const int padY = Scale(4);
        const int trackH = std::max(1, h - padY * 2);
        const int total = static_cast<int>(m_items.size());
        const int thumbH = std::max(Scale(16), (trackH * m_maxVisibleRows) / total);
        const int maxScroll = std::max(1, total - m_maxVisibleRows);
        const int thumbY = padY + ((trackH - thumbH) * m_scrollOffset) / maxScroll;
        const RECT thumbRc{w - Scale(5), thumbY, w - Scale(2), thumbY + thumbH};
        FillSolidRect(memDc, thumbRc, pal.popupBorder);
    }

    if (m_dropLineY >= 0) {
        const int lw = std::max(2, Scale(2));
        RECT lineRc{Scale(6), m_dropLineY - lw / 2, w - Scale(6), m_dropLineY - lw / 2 + lw};
        FillSolidRect(memDc, lineRc, pal.dropTargetHighlight);
    }

    m_backBuffer.End(hdc, 0, 0, w, h);
    if (oldFont) {
        SelectObject(memDc, oldFont);
    }
}

void BookmarkPopupMenu::TriggerItemLeftClick(size_t index) {
    const BookmarkNode* item = ItemAt(index);
    if (!item || !m_controller) {
        return;
    }
    if (item->type == BookmarkNodeType::Folder) {
        RECT r = ItemRect(index);
        MapWindowPoints(m_hwnd, nullptr, reinterpret_cast<POINT*>(&r), 2);
        m_openChildIndex = static_cast<int>(index);
        Repaint();
        m_controller->OpenSubmenu(m_depth, index, item, r);
        return;
    }

    const std::wstring path = item->path;
    auto cb = m_controller->m_callbacks.onOpenCurrentTab;
    m_controller->DismissAll();
    if (cb && !path.empty()) {
        cb(path);
    }
}

void BookmarkPopupMenu::TriggerItemMiddleClick(size_t index) {
    const BookmarkNode* item = ItemAt(index);
    if (!item || !m_controller) {
        return;
    }
    if (item->type != BookmarkNodeType::Bookmark || item->path.empty()) {
        return;
    }
    const std::wstring path = item->path;
    auto cb = m_controller->m_callbacks.onOpenNewTabBackground;
    const bool closeMenu = m_controller->m_closeOnMiddleClick;
    if (closeMenu) {
        m_controller->DismissAll();
    }
    if (cb) {
        cb(path);
    }
}

LRESULT BookmarkPopupMenu::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;

    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;

    case kMsgIconReady:
        Repaint();
        return 0;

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

        if (m_mouseDownIndex >= 0 && (wParam & MK_LBUTTON) && !m_dragNodeId.empty() && m_controller) {
            if (!m_dragging) {
                const int thresh = std::max(5, GetSystemMetrics(SM_CYDRAG));
                if (std::abs(pt.x - m_dragStartPt.x) >= thresh ||
                    std::abs(pt.y - m_dragStartPt.y) >= thresh) {
                    m_dragging = true;
                    m_controller->m_dragSourceMenu = this;
                    SetCapture(m_hwnd);
                }
            }
            if (m_dragging) {
                POINT screenPt = pt;
                ClientToScreen(m_hwnd, &screenPt);
                const std::string safeDragId = m_dragNodeId;
                m_controller->HandleDragMove(safeDragId, screenPt);
                return 0;
            }
        }

        const int hit = HitTestIndex(pt);
        if (hit != m_hoverIndex) {
            m_hoverIndex = hit;
            if (m_controller) {
                if (hit >= 0) {
                    const BookmarkNode* item = ItemAt(static_cast<size_t>(hit));
                    if (item && item->type == BookmarkNodeType::Folder) {
                        if (m_openChildIndex != hit) {
                            m_openChildIndex = hit;
                            RECT r = ItemRect(static_cast<size_t>(hit));
                            MapWindowPoints(m_hwnd, nullptr, reinterpret_cast<POINT*>(&r), 2);
                            m_controller->OpenSubmenu(m_depth, static_cast<size_t>(hit), item, r);
                        }
                    } else {
                        m_openChildIndex = -1;
                        m_controller->DismissFromDepth(m_depth + 1);
                    }
                } else {
                    m_openChildIndex = -1;
                    m_controller->DismissFromDepth(m_depth + 1);
                }
            }
            Repaint();
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        m_trackingMouse = false;
        if (m_hoverIndex != -1) {
            m_hoverIndex = -1;
            Repaint();
        }
        return 0;

    case WM_LBUTTONDOWN: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const int hit = HitTestIndex(pt);
        if (hit >= 0) {
            if (const BookmarkNode* item = ItemAt(static_cast<size_t>(hit))) {
                m_mouseDownIndex = hit;
                m_dragging = false;
                m_dragNodeId = item->id;
                m_dragStartPt = pt;
            }
        }
        return 0;
    }

    case WM_LBUTTONUP: {
        const bool wasDragging = m_dragging;
        const int downIdx = m_mouseDownIndex;
        const std::string dragId = std::move(m_dragNodeId);
        m_mouseDownIndex = -1;
        m_dragging = false;
        m_dragNodeId.clear();

        if (wasDragging) {
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ClientToScreen(m_hwnd, &pt);
            if (m_controller && m_controller->m_dragSourceMenu == this) {
                m_controller->m_dragSourceMenu = nullptr;
            }
            ReleaseCapture();
            if (m_controller) {
                m_controller->HandleDragDrop(dragId, pt);
            }
            return 0;
        }

        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const int hit = HitTestIndex(pt);
        if (hit >= 0 && hit == downIdx) {
            TriggerItemLeftClick(static_cast<size_t>(hit));
        }
        return 0;
    }

    case WM_CAPTURECHANGED:
        m_mouseDownIndex = -1;
        m_dragging = false;
        m_dragNodeId.clear();
        if (m_controller) {
            if (m_controller->m_dragSourceMenu == this) {
                m_controller->m_dragSourceMenu = nullptr;
            }
            m_controller->ClearAllDragFeedback();
        }
        return 0;

    case WM_MOUSEWHEEL: {
        if (static_cast<int>(m_items.size()) > m_maxVisibleRows) {
            m_wheelRemainder += GET_WHEEL_DELTA_WPARAM(wParam);
            const int steps = -m_wheelRemainder / WHEEL_DELTA;
            if (steps != 0) {
                m_wheelRemainder %= WHEEL_DELTA;
                const int maxScroll = std::max(0, static_cast<int>(m_items.size()) - m_maxVisibleRows);
                const int next = std::clamp(m_scrollOffset + steps, 0, maxScroll);
                if (next != m_scrollOffset) {
                    m_scrollOffset = next;
                    Repaint();
                }
            }
        }
        return 0;
    }

    case WM_MBUTTONUP: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const int hit = HitTestIndex(pt);
        if (hit >= 0) {
            TriggerItemMiddleClick(static_cast<size_t>(hit));
        }
        return 0;
    }

    case WM_RBUTTONUP: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const int hit = HitTestIndex(pt);
        if (hit >= 0 && m_controller && m_controller->m_callbacks.onContextMenu) {
            const BookmarkNode* item = ItemAt(static_cast<size_t>(hit));
            if (item) {
                POINT screenPt = pt;
                ClientToScreen(m_hwnd, &screenPt);
                const std::string nodeId = item->id;
                auto cb = m_controller->m_callbacks.onContextMenu;
                m_controller->DismissAll();
                cb(nodeId, screenPt);
            }
        }
        return 0;
    }

    default:
        return DefWindowProcW(m_hwnd, msg, wParam, lParam);
    }
}

BookmarkMenuController::~BookmarkMenuController() {
    DismissAll();
}

bool BookmarkMenuController::Show(HWND ownerHwnd,
                                  POINT screenPos,
                                  const RECT* anchorRect,
                                  UINT dpi,
                                  std::vector<const BookmarkNode*> items,
                                  IconCache* iconCache,
                                  bool closeOnMiddleClick,
                                  BookmarkPopupCallbacks callbacks,
                                  std::string parentFolderId,
                                  size_t indexOffset) {
    DismissAll();

    m_ownerHwnd = ownerHwnd;
    m_dpi = dpi ? dpi : 96;
    m_iconCache = iconCache;
    m_closeOnMiddleClick = closeOnMiddleClick;
    m_callbacks = std::move(callbacks);

    auto root = std::make_unique<BookmarkPopupMenu>(
        this, 0, std::move(parentFolderId), indexOffset);
    root->m_folderIconStyle = m_folderIconStyle;
    if (!root->Create(ownerHwnd, screenPos, anchorRect, m_dpi, std::move(items), iconCache)) {
        return false;
    }
    m_menus.push_back(std::move(root));
    return true;
}

void BookmarkMenuController::DismissAll() {
    while (!m_menus.empty()) {
        m_menus.back()->Destroy();
        m_menus.pop_back();
    }
}

void BookmarkMenuController::DismissFromDepth(size_t depth) {
    while (m_menus.size() > depth) {
        m_menus.back()->Destroy();
        m_menus.pop_back();
    }
}

void BookmarkMenuController::OpenSubmenu(size_t parentDepth,
                                         size_t itemIndex,
                                         const BookmarkNode* folderNode,
                                         RECT itemScreenRect) {
    if (!folderNode || folderNode->type != BookmarkNodeType::Folder) {
        return;
    }
    DismissFromDepth(parentDepth + 1);
    if (parentDepth < m_menus.size() && m_menus[parentDepth]) {
        m_menus[parentDepth]->m_openChildIndex = static_cast<int>(itemIndex);
    }

    std::vector<const BookmarkNode*> childItems;
    childItems.reserve(folderNode->children.size());
    for (const auto& c : folderNode->children) {
        childItems.push_back(&c);
    }

    POINT pos{itemScreenRect.right - 2, itemScreenRect.top - 4};
    auto sub = std::make_unique<BookmarkPopupMenu>(this, parentDepth + 1, folderNode->id, 0);
    sub->m_folderIconStyle = m_folderIconStyle;
    if (sub->Create(m_ownerHwnd, pos, &itemScreenRect, m_dpi, std::move(childItems), m_iconCache)) {
        m_menus.push_back(std::move(sub));
    }
}

bool BookmarkMenuController::IsMenuHwnd(HWND hwnd) const noexcept {
    if (!hwnd) {
        return false;
    }
    for (const auto& m : m_menus) {
        if (m && m->Hwnd() == hwnd) {
            return true;
        }
    }
    return false;
}

bool BookmarkMenuController::IsPointInAnyMenu(POINT screenPt) const noexcept {
    for (const auto& m : m_menus) {
        if (!m || !m->Hwnd()) continue;
        RECT rc{};
        if (GetWindowRect(m->Hwnd(), &rc) && PtInRect(&rc, screenPt)) {
            return true;
        }
    }
    return false;
}

void BookmarkMenuController::ClearAllDragFeedback() {
    for (auto& m : m_menus) {
        if (m) {
            m->ClearDragFeedback();
        }
    }
    if (m_callbacks.onExternalDragCancel) {
        m_callbacks.onExternalDragCancel();
    }
}

bool BookmarkMenuController::UpdateDragOver(std::string dragNodeId, POINT screenPt) {
    int targetDepth = -1;
    for (size_t i = m_menus.size(); i-- > 0;) {
        if (!m_menus[i] || !m_menus[i]->Hwnd()) continue;
        RECT rc{};
        if (GetWindowRect(m_menus[i]->Hwnd(), &rc) && PtInRect(&rc, screenPt)) {
            targetDepth = static_cast<int>(i);
            break;
        }
    }

    if (targetDepth < 0) {
        for (auto& m : m_menus) {
            if (m) m->ClearDragFeedback();
        }
        return false;
    }

    for (size_t i = 0; i < m_menus.size(); ++i) {
        if (static_cast<int>(i) != targetDepth && m_menus[i]) {
            m_menus[i]->ClearDragFeedback();
        }
    }

    BookmarkPopupMenu* menu = m_menus[static_cast<size_t>(targetDepth)].get();
    if (!menu || !menu->Hwnd()) {
        return false;
    }

    POINT clientPt = screenPt;
    ScreenToClient(menu->Hwnd(), &clientPt);

    menu->m_dropLineY = -1;
    menu->m_dropHighlightRow = -1;
    menu->m_dropIntoEmpty = false;

    if (menu->m_items.empty()) {
        menu->m_dropTargetFolderId = menu->m_parentFolderId;
        menu->m_dropInsertIndex = 0;
        menu->m_dropIntoEmpty = true;
        menu->Repaint();
        return true;
    }

    int row = menu->HitTestIndex(clientPt);
    if (row < 0) {
        const int visStart = std::max(0, menu->m_scrollOffset);
        const int visEnd = std::min(static_cast<int>(menu->m_items.size()) - 1,
                                    visStart + std::max(1, menu->m_maxVisibleRows) - 1);
        const RECT firstRc = menu->ItemRect(static_cast<size_t>(visStart));
        row = (clientPt.y < firstRc.top) ? visStart : visEnd;
    }

    const RECT ir = menu->ItemRect(static_cast<size_t>(row));
    const BookmarkNode* item = menu->ItemAt(static_cast<size_t>(row));
    const int relY = clientPt.y - ir.top;
    const int rowH = std::max<int>(1, ir.bottom - ir.top);

    bool canDropInto = false;
    if (item && item->type == BookmarkNodeType::Folder && !dragNodeId.empty()) {
        canDropInto = !(m_callbacks.isDescendantOrSelf && m_callbacks.isDescendantOrSelf(dragNodeId, item->id));
    }

    if (canDropInto && relY >= rowH / 4 && relY <= (rowH * 3) / 4) {
        menu->m_dropHighlightRow = row;
        menu->m_dropTargetFolderId = item->id;
        menu->m_dropInsertIndex = -1;
        menu->Repaint();

        // Auto-expand hovered subfolder during drag so user can drop into nested folders.
        // Never dismiss an ancestor menu while a descendant submenu holds mouse capture.
        const bool canExpandWithoutKillingSource =
            !m_dragSourceMenu || static_cast<size_t>(targetDepth) >= m_dragSourceMenu->m_depth;
        if (canExpandWithoutKillingSource && menu->m_openChildIndex != row) {
            RECT itemScreenRc = ir;
            MapWindowPoints(menu->Hwnd(), nullptr, reinterpret_cast<POINT*>(&itemScreenRc), 2);
            OpenSubmenu(static_cast<size_t>(targetDepth), static_cast<size_t>(row), item, itemScreenRc);
        }
        return true;
    }

    if (relY < rowH / 2) {
        menu->m_dropLineY = ir.top;
        menu->m_dropTargetFolderId = menu->m_parentFolderId;
        menu->m_dropInsertIndex = static_cast<int>(menu->m_indexOffset) + row;
    } else {
        menu->m_dropLineY = ir.bottom;
        menu->m_dropTargetFolderId = menu->m_parentFolderId;
        menu->m_dropInsertIndex = static_cast<int>(menu->m_indexOffset) + row + 1;
    }
    menu->Repaint();
    return true;
}

bool BookmarkMenuController::CommitDragDrop(std::string dragNodeId, POINT screenPt) {
    if (!UpdateDragOver(dragNodeId, screenPt)) {
        return false;
    }

    for (size_t i = m_menus.size(); i-- > 0;) {
        BookmarkPopupMenu* menu = m_menus[i].get();
        if (!menu || !menu->Hwnd()) continue;
        RECT rc{};
        if (!GetWindowRect(menu->Hwnd(), &rc) || !PtInRect(&rc, screenPt)) continue;

        if (menu->m_dropLineY >= 0 || menu->m_dropHighlightRow >= 0 || menu->m_dropIntoEmpty) {
            const std::string targetFolderId = menu->m_dropTargetFolderId;
            const int targetIndex = menu->m_dropInsertIndex;
            for (auto& m : m_menus) {
                if (m) m->ClearDragFeedback();
            }
            if (m_callbacks.onMoveNode) {
                return m_callbacks.onMoveNode(dragNodeId, targetFolderId, targetIndex);
            }
            return false;
        }
    }
    return false;
}

void BookmarkMenuController::HandleDragMove(std::string dragNodeId, POINT screenPt) {
    if (UpdateDragOver(dragNodeId, screenPt)) {
        if (m_callbacks.onExternalDragCancel) {
            m_callbacks.onExternalDragCancel();
        }
        return;
    }
    if (m_callbacks.onExternalDragMove) {
        m_callbacks.onExternalDragMove(dragNodeId, screenPt);
    }
}

void BookmarkMenuController::HandleDragDrop(std::string dragNodeId, POINT screenPt) {
    if (CommitDragDrop(dragNodeId, screenPt)) {
        if (m_callbacks.onExternalDragCancel) {
            m_callbacks.onExternalDragCancel();
        }
        return;
    }
    ClearAllDragFeedback();
    if (m_callbacks.onExternalDragDrop) {
        m_callbacks.onExternalDragDrop(dragNodeId, screenPt);
    }
}

void BookmarkMenuController::RefreshFromModel(const BookmarkModel* model) {
    if (!model) {
        DismissAll();
        return;
    }
    for (size_t i = 0; i < m_menus.size(); ++i) {
        BookmarkPopupMenu* menu = m_menus[i].get();
        if (!menu) {
            DismissFromDepth(i);
            break;
        }
        std::vector<const BookmarkNode*> items;
        if (menu->m_parentFolderId.empty()) {
            const auto& roots = model->Roots();
            const size_t start = std::min(menu->m_indexOffset, roots.size());
            for (size_t r = start; r < roots.size(); ++r) {
                items.push_back(&roots[r]);
            }
        } else {
            const BookmarkNode* folder = model->FindNode(menu->m_parentFolderId);
            if (!folder || folder->type != BookmarkNodeType::Folder) {
                DismissFromDepth(i);
                break;
            }
            for (const auto& c : folder->children) {
                items.push_back(&c);
            }
        }
        menu->RebindItems(std::move(items));
    }
}

void BookmarkMenuController::NotifyIconsUpdated() {
    for (const auto& m : m_menus) {
        if (m) {
            m->Repaint();
        }
    }
}

bool BookmarkMenuController::SimulateMiddleClickItem(size_t depth, size_t itemIndex) {
    if (depth >= m_menus.size() || !m_menus[depth]) {
        return false;
    }
    if (itemIndex >= m_menus[depth]->ItemCount()) {
        return false;
    }
    m_menus[depth]->TriggerItemMiddleClick(itemIndex);
    return true;
}

bool BookmarkMenuController::SimulateHoverOpenSubmenu(size_t depth, size_t itemIndex) {
    if (depth >= m_menus.size() || !m_menus[depth]) {
        return false;
    }
    const BookmarkNode* node = m_menus[depth]->ItemAt(itemIndex);
    if (!node || node->type != BookmarkNodeType::Folder) {
        return false;
    }
    RECT r = m_menus[depth]->ItemRect(itemIndex);
    MapWindowPoints(m_menus[depth]->Hwnd(), nullptr, reinterpret_cast<POINT*>(&r), 2);
    OpenSubmenu(depth, itemIndex, node, r);
    return m_menus.size() > depth + 1;
}

void DrawBookmarkFolderIcon(HDC hdc,
                            const RECT& iconRc,
                            BookmarkFolderIconStyle style,
                            IconCache* iconCache,
                            HFONT iconFont,
                            HFONT restoreFont,
                            const ThemePalette& pal,
                            COLORREF bgColor) noexcept {
    if (!hdc) return;
    const int iconW = iconRc.right - iconRc.left;
    const int iconH = iconRc.bottom - iconRc.top;
    if (iconW <= 0 || iconH <= 0) return;

    const wchar_t* outlineGlyph = nullptr;
    switch (style) {
    case BookmarkFolderIconStyle::OutlineOpenFolder:
        outlineGlyph = L"\uE838";
        break;
    case BookmarkFolderIconStyle::OutlineFolder:
        outlineGlyph = L"\uE8B7";
        break;
    case BookmarkFolderIconStyle::OutlineLibrary:
        outlineGlyph = L"\uE8F1";
        break;
    default:
        break;
    }

    if (outlineGlyph && iconFont) {
        SelectObject(hdc, iconFont);
        SetTextColor(hdc, pal.iconEnabled);
        RECT glyphRc = iconRc;
        DrawTextW(hdc, outlineGlyph, 1, &glyphRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        if (restoreFont) {
            SelectObject(hdc, restoreFont);
        }
        return;
    }

    HICON icon = nullptr;
    if (iconCache) {
        switch (style) {
        case BookmarkFolderIconStyle::NativeStuffedFolder:
            icon = iconCache->GetStuffedFolderIcon();
            break;
        case BookmarkFolderIconStyle::NativeLibraryFolder:
            icon = iconCache->GetLibraryFolderIcon();
            break;
        case BookmarkFolderIconStyle::NativeWithBadge:
            icon = iconCache->GetFolderIcon();
            break;
        case BookmarkFolderIconStyle::NativeOpenFolder:
        default:
            icon = iconCache->GetOpenFolderIcon();
            break;
        }
    }
    if (icon) {
        DrawIconEx(hdc, iconRc.left, iconRc.top, icon, iconW, iconH, 0, nullptr, DI_NORMAL);
    }
    if (style == BookmarkFolderIconStyle::NativeWithBadge) {
        DrawFolderCornerBadge(hdc, iconRc, pal.accent, bgColor);
    }
}

}  // namespace etab
