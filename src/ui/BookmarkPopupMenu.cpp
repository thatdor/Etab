#include "ui/BookmarkPopupMenu.h"

#include <windowsx.h>

#include <algorithm>

namespace etab {
namespace {

constexpr wchar_t kPopupClassName[] = L"EtabBookmarkPopup";
constexpr UINT kMsgIconReady = WM_APP + 21;

}  // namespace

BookmarkPopupMenu::BookmarkPopupMenu(BookmarkMenuController* controller, size_t depth)
    : m_controller(controller), m_depth(depth) {}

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

    m_width = std::clamp(measuredMax, minW, maxW);
    const int rowCount = std::max<int>(1, static_cast<int>(m_items.size()));
    m_height = padY * 2 + rowCount * m_rowHeight;

    HMONITOR mon = MonitorFromPoint(screenPos, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    RECT work{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    if (GetMonitorInfoW(mon, &mi)) {
        work = mi.rcWork;
    }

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
    if (m_hwnd && IsWindow(m_hwnd)) {
        DestroyWindow(m_hwnd);
    }
    m_hwnd = nullptr;
}

void BookmarkPopupMenu::Repaint() {
    if (m_hwnd && IsWindow(m_hwnd)) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

const BookmarkNode* BookmarkPopupMenu::ItemAt(size_t index) const noexcept {
    if (index >= m_items.size()) {
        return nullptr;
    }
    return m_items[index];
}

RECT BookmarkPopupMenu::ItemRect(size_t index) const noexcept {
    const int padY = Scale(4);
    const int top = padY + static_cast<int>(index) * m_rowHeight;
    return RECT{Scale(4), top, m_width - Scale(4), top + m_rowHeight};
}

int BookmarkPopupMenu::HitTestIndex(POINT clientPt) const noexcept {
    if (m_items.empty()) {
        return -1;
    }
    for (size_t i = 0; i < m_items.size(); ++i) {
        RECT r = ItemRect(i);
        if (PtInRect(&r, clientPt)) {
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

    HDC memDc = CreateCompatibleDC(hdc);
    HBITMAP memBmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ oldBmp = SelectObject(memDc, memBmp);
    HGDIOBJ oldFont = m_font ? SelectObject(memDc, m_font.get()) : nullptr;

    HBRUSH bgBrush = CreateSolidBrush(RGB(255, 255, 255));
    FillRect(memDc, &rc, bgBrush);
    DeleteObject(bgBrush);

    HPEN borderPen = CreatePen(PS_SOLID, 1, RGB(205, 209, 214));
    HGDIOBJ oldPen = SelectObject(memDc, borderPen);
    HGDIOBJ oldBr = SelectObject(memDc, GetStockObject(NULL_BRUSH));
    Rectangle(memDc, 0, 0, w, h);
    SelectObject(memDc, oldBr);
    SelectObject(memDc, oldPen);
    DeleteObject(borderPen);

    SetBkMode(memDc, TRANSPARENT);

    if (m_items.empty()) {
        RECT emptyRc{Scale(12), Scale(6), w - Scale(12), h - Scale(6)};
        SetTextColor(memDc, RGB(128, 134, 139));
        DrawTextW(memDc, L"(空文件夹)", -1, &emptyRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    } else {
        const int iconSize = Scale(16);
        for (size_t i = 0; i < m_items.size(); ++i) {
            const BookmarkNode* item = m_items[i];
            if (!item) continue;

            RECT ir = ItemRect(i);
            const bool activeRow = (static_cast<int>(i) == m_hoverIndex || static_cast<int>(i) == m_openChildIndex);
            if (activeRow) {
                HBRUSH hi = CreateSolidBrush(RGB(232, 240, 254));
                FillRect(memDc, &ir, hi);
                DeleteObject(hi);
            }

            HICON icon = nullptr;
            if (m_iconCache) {
                if (item->type == BookmarkNodeType::Folder) {
                    icon = m_iconCache->GetFolderIcon();
                } else {
                    icon = m_iconCache->GetIconOrRequest(item->path, m_hwnd, kMsgIconReady);
                }
            }
            if (icon) {
                const int iy = ir.top + ((ir.bottom - ir.top) - iconSize) / 2;
                DrawIconEx(memDc, ir.left + Scale(6), iy, icon, iconSize, iconSize, 0, nullptr, DI_NORMAL);
            }

            RECT tr{
                ir.left + Scale(28),
                ir.top,
                ir.right - (item->type == BookmarkNodeType::Folder ? Scale(20) : Scale(8)),
                ir.bottom};
            SetTextColor(memDc, RGB(32, 33, 36));
            const std::wstring& label = item->title.empty() ? item->path : item->title;
            DrawTextW(
                memDc,
                label.c_str(),
                static_cast<int>(label.size()),
                &tr,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

            if (item->type == BookmarkNodeType::Folder) {
                RECT ar{ir.right - Scale(18), ir.top, ir.right - Scale(4), ir.bottom};
                SetTextColor(memDc, RGB(95, 99, 104));
                DrawTextW(memDc, L"\u203A", 1, &ar, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }
        }
    }

    BitBlt(hdc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
    if (oldFont) {
        SelectObject(memDc, oldFont);
    }
    SelectObject(memDc, oldBmp);
    DeleteObject(memBmp);
    DeleteDC(memDc);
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

    case WM_LBUTTONUP: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const int hit = HitTestIndex(pt);
        if (hit >= 0) {
            TriggerItemLeftClick(static_cast<size_t>(hit));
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
                                  BookmarkPopupCallbacks callbacks) {
    DismissAll();

    m_ownerHwnd = ownerHwnd;
    m_dpi = dpi ? dpi : 96;
    m_iconCache = iconCache;
    m_closeOnMiddleClick = closeOnMiddleClick;
    m_callbacks = std::move(callbacks);

    auto root = std::make_unique<BookmarkPopupMenu>(this, 0);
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
                                         size_t /*itemIndex*/,
                                         const BookmarkNode* folderNode,
                                         RECT itemScreenRect) {
    if (!folderNode || folderNode->type != BookmarkNodeType::Folder) {
        return;
    }
    DismissFromDepth(parentDepth + 1);

    std::vector<const BookmarkNode*> childItems;
    childItems.reserve(folderNode->children.size());
    for (const auto& c : folderNode->children) {
        childItems.push_back(&c);
    }

    POINT pos{itemScreenRect.right - 2, itemScreenRect.top - 4};
    auto sub = std::make_unique<BookmarkPopupMenu>(this, parentDepth + 1);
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

}  // namespace etab
