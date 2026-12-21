#include "ui/FolderSizePanel.h"

#include "app/I18n.h"

#include <windowsx.h>

#include <algorithm>
#include <cstdio>

namespace etab {
namespace {

constexpr wchar_t kFolderSizePanelClassName[] = L"EtabFolderSizePanel";
constexpr int kHeaderHeightDip = 48;
constexpr int kRowHeightDip = 38;
constexpr wchar_t kGlyphFolder[] = L"\uE8B7";

}  // namespace

FolderSizePanel::~FolderSizePanel() {
    Destroy();
}

int FolderSizePanel::Scale(int dip) const noexcept {
    return MulDiv(dip, static_cast<int>(m_dpi), 96);
}

int FolderSizePanel::HeaderHeight() const noexcept {
    return Scale(kHeaderHeightDip);
}

int FolderSizePanel::RowHeight() const noexcept {
    return Scale(kRowHeightDip);
}

int FolderSizePanel::MaxVisibleRows(int clientH) const noexcept {
    const int bodyH = std::max(0, clientH - HeaderHeight());
    const int rh = std::max(1, RowHeight());
    return std::max(1, bodyH / rh);
}

RECT FolderSizePanel::CloseButtonRect(int clientW) const noexcept {
    const int sz = Scale(22);
    const int pad = Scale(6);
    return RECT{std::max(0, clientW - pad - sz), pad, std::max(0, clientW - pad), pad + sz};
}

RECT FolderSizePanel::RowRect(int visibleRow, int clientW) const noexcept {
    const int top = HeaderHeight() + visibleRow * RowHeight();
    return RECT{Scale(1), top, std::max(Scale(1), clientW), top + RowHeight()};
}

int FolderSizePanel::HitTestRow(POINT pt) const noexcept {
    if (!m_hwnd || m_unsupported || m_snapshot.entries.empty()) {
        return -1;
    }
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    if (pt.y < HeaderHeight() || pt.y >= rc.bottom) {
        return -1;
    }
    const int vis = (pt.y - HeaderHeight()) / std::max(1, RowHeight());
    const int idx = m_scrollOffset + vis;
    if (idx < 0 || static_cast<size_t>(idx) >= m_snapshot.entries.size()) {
        return -1;
    }
    return idx;
}

void FolderSizePanel::RebuildFonts() {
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
    m_smallFont.reset(CreateFontIndirectW(&lf));

    LOGFONTW iconLf{};
    iconLf.lfHeight = -MulDiv(9, static_cast<int>(m_dpi), 72);
    iconLf.lfWeight = FW_NORMAL;
    iconLf.lfCharSet = DEFAULT_CHARSET;
    iconLf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(iconLf.lfFaceName, L"Segoe MDL2 Assets");
    m_iconFont.reset(CreateFontIndirectW(&iconLf));
}

void FolderSizePanel::EnsureClassRegistered(HINSTANCE hInst) {
    static bool s_registered = false;
    if (s_registered) {
        return;
    }
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = &FolderSizePanel::WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kFolderSizePanelClassName;
    if (RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
        s_registered = true;
    }
}

LRESULT CALLBACK FolderSizePanel::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        auto* self = static_cast<FolderSizePanel*>(cs->lpCreateParams);
        self->m_hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }
    auto* self = reinterpret_cast<FolderSizePanel*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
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

bool FolderSizePanel::Create(HWND parentHwnd, UINT dpi, FolderSizePanelCallbacks callbacks) {
    m_dpi = dpi ? dpi : 96;
    m_callbacks = std::move(callbacks);
    const HINSTANCE hInst = GetModuleHandleW(nullptr);
    EnsureClassRegistered(hInst);
    RebuildFonts();

    HWND hwnd = CreateWindowExW(
        0,
        kFolderSizePanelClassName,
        L"",
        WS_CHILD | WS_CLIPSIBLINGS,
        0,
        0,
        Scale(260),
        Scale(300),
        parentHwnd,
        nullptr,
        hInst,
        this);
    m_visible = false;
    return hwnd != nullptr;
}

void FolderSizePanel::Destroy() {
    m_backBuffer.Reset();
    if (m_hwnd && IsWindow(m_hwnd)) {
        DestroyWindow(m_hwnd);
    }
    m_hwnd = nullptr;
    m_visible = false;
}

void FolderSizePanel::SetBounds(int x, int y, int width, int height) {
    if (!m_hwnd || !IsWindow(m_hwnd)) {
        return;
    }
    SetWindowPos(
        m_hwnd,
        nullptr,
        x,
        y,
        std::max(1, width),
        std::max(1, height),
        SWP_NOZORDER | SWP_NOACTIVATE);
    const int maxRows = MaxVisibleRows(std::max(1, height));
    const int maxScroll = std::max(0, static_cast<int>(m_snapshot.entries.size()) - maxRows);
    m_scrollOffset = std::clamp(m_scrollOffset, 0, maxScroll);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void FolderSizePanel::SetVisible(bool visible) {
    m_visible = visible;
    if (m_hwnd && IsWindow(m_hwnd)) {
        ShowWindow(m_hwnd, visible ? SW_SHOW : SW_HIDE);
        if (!visible) {
            m_backBuffer.Reset();
        }
    }
}

void FolderSizePanel::SetDpi(UINT dpi) {
    m_dpi = dpi ? dpi : 96;
    RebuildFonts();
    if (m_hwnd && IsWindow(m_hwnd)) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void FolderSizePanel::SetSnapshot(const FolderSizeSnapshot& snapshot) {
    const bool rootChanged = (_wcsicmp(m_snapshot.rootPath.c_str(), snapshot.rootPath.c_str()) != 0);
    m_unsupported = false;
    m_unsupportedMsg.clear();
    m_snapshot = snapshot;
    if (rootChanged) {
        m_scrollOffset = 0;
        m_wheelRemainder = 0;
        m_hoverRow = -1;
    }
    if (m_hwnd && IsWindow(m_hwnd)) {
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        const int maxRows = MaxVisibleRows(rc.bottom - rc.top);
        const int maxScroll = std::max(0, static_cast<int>(m_snapshot.entries.size()) - maxRows);
        m_scrollOffset = std::clamp(m_scrollOffset, 0, maxScroll);
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void FolderSizePanel::SetUnsupported(std::wstring_view message) {
    m_unsupported = true;
    m_unsupportedMsg = std::wstring(message);
    m_snapshot = FolderSizeSnapshot{};
    m_scrollOffset = 0;
    m_hoverRow = -1;
    if (m_hwnd && IsWindow(m_hwnd)) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void FolderSizePanel::Paint(HDC hdc) {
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

    FillSolidRect(memDc, rc, pal.barBg);
    DrawLineSolid(memDc, 0, 0, 0, h, pal.barDivider);

    const int hdrH = HeaderHeight();
    FillSolidRect(memDc, RECT{1, 0, w, hdrH}, pal.paneHeaderBg);
    DrawLineSolid(memDc, 1, hdrH - 1, w, hdrH - 1, pal.barDivider);

    SetBkMode(memDc, TRANSPARENT);
    HGDIOBJ oldFont = m_boldFont ? SelectObject(memDc, m_boldFont.get()) : nullptr;

    const RECT closeRc = CloseButtonRect(w);
    if (m_hoverClose) {
        FillSolidRect(memDc, closeRc, pal.btnHoverBg);
    }
    SetTextColor(memDc, pal.textSecondary);
    RECT closeTxt = closeRc;
    DrawTextW(memDc, L"\u00D7", 1, &closeTxt, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    RECT titleRc{Scale(10), Scale(5), std::max<int>(Scale(10), closeRc.left - Scale(4)), Scale(25)};
    SetTextColor(memDc, pal.textPrimary);
    DrawTextW(memDc, Tr(L"子目录大小", L"Folder Sizes"), -1, &titleRc,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

    if (m_smallFont) {
        SelectObject(memDc, m_smallFont.get());
    }
    std::wstring subText;
    if (m_unsupported) {
        subText = m_unsupportedMsg.empty() ? Tr(L"仅支持文件系统目录", L"Filesystem folders only") : m_unsupportedMsg;
    } else if (m_snapshot.scanning) {
        subText = FormatByteSize(m_snapshot.totalBytes) + L" · " + Tr(L"计算中...", L"Scanning...");
    } else {
        wchar_t buf[128]{};
        swprintf_s(buf, L"%ls · %llu %ls · %.1fs",
                   FormatByteSize(m_snapshot.totalBytes).c_str(),
                   static_cast<unsigned long long>(m_snapshot.totalFiles),
                   Tr(L"文件", L"files"),
                   static_cast<double>(m_snapshot.elapsedMs) / 1000.0);
        subText = buf;
    }
    RECT subRc{Scale(10), Scale(25), std::max(Scale(10), w - Scale(8)), hdrH - Scale(3)};
    SetTextColor(memDc, pal.textSecondary);
    DrawTextW(memDc, subText.c_str(), static_cast<int>(subText.size()), &subRc,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

    if (!m_unsupported) {
        if (m_snapshot.entries.empty()) {
            RECT emptyRc{Scale(12), hdrH + Scale(16), w - Scale(12), hdrH + Scale(44)};
            SetTextColor(memDc, pal.textSecondary);
            DrawTextW(memDc,
                      m_snapshot.scanning ? Tr(L"正在扫描目录...", L"Scanning directory...")
                                          : Tr(L"空目录", L"Empty folder"),
                      -1, &emptyRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        } else {
            uint64_t maxBytes = 1;
            for (const auto& e : m_snapshot.entries) {
                if (e.bytes > maxBytes) maxBytes = e.bytes;
            }
            const int maxRows = MaxVisibleRows(h) + 1;
            const bool hasScroll = static_cast<int>(m_snapshot.entries.size()) > MaxVisibleRows(h);
            const int rightScrollPad = hasScroll ? Scale(8) : Scale(10);

            const int savedDc = SaveDC(memDc);
            IntersectClipRect(memDc, 1, hdrH, w, h);

            for (int v = 0; v < maxRows; ++v) {
                const size_t idx = static_cast<size_t>(m_scrollOffset + v);
                if (idx >= m_snapshot.entries.size()) break;
                const auto& entry = m_snapshot.entries[idx];
                const RECT rr = RowRect(v, w);
                if (rr.top >= h) break;

                if (static_cast<int>(idx) == m_hoverRow) {
                    FillSolidRect(memDc, rr, pal.rowHoverBg);
                }

                const std::wstring sizeStr = (!entry.completed && entry.bytes == 0 && m_snapshot.scanning)
                                                 ? std::wstring(L"...")
                                                 : FormatByteSize(entry.bytes);
                if (m_font) SelectObject(memDc, m_font.get());
                RECT sizeCalc{};
                DrawTextW(memDc, sizeStr.c_str(), static_cast<int>(sizeStr.size()), &sizeCalc,
                          DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
                const int sizeW = std::max<int>(Scale(44), sizeCalc.right - sizeCalc.left + Scale(4));

                const int nameLeftBase = Scale(10);
                int nameLeft = nameLeftBase;
                if (!entry.isDirectFilesRow && m_iconFont) {
                    SelectObject(memDc, m_iconFont.get());
                    RECT icRc{nameLeftBase, rr.top + Scale(3), nameLeftBase + Scale(16), rr.top + Scale(22)};
                    SetTextColor(memDc, pal.accent);
                    DrawTextW(memDc, kGlyphFolder, 1, &icRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                    nameLeft += Scale(18);
                }
                if (m_font) SelectObject(memDc, m_font.get());
                const std::wstring& label = entry.isDirectFilesRow
                                                ? std::wstring(Tr(L"(当前目录文件)", L"(Files in folder)"))
                                                : entry.name;
                RECT nameRc{nameLeft, rr.top + Scale(3),
                            std::max(nameLeft, w - rightScrollPad - sizeW - Scale(4)), rr.top + Scale(22)};
                SetTextColor(memDc, pal.textPrimary);
                DrawTextW(memDc, label.c_str(), static_cast<int>(label.size()), &nameRc,
                          DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

                RECT sizeRc{std::max(nameLeft, w - rightScrollPad - sizeW), rr.top + Scale(3),
                            w - rightScrollPad, rr.top + Scale(22)};
                SetTextColor(memDc, entry.completed ? pal.textPrimary : pal.textSecondary);
                DrawTextW(memDc, sizeStr.c_str(), static_cast<int>(sizeStr.size()), &sizeRc,
                          DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

                // Bar track + proportional fill + percentage
                const int pctW = Scale(40);
                const int barTop = rr.top + Scale(26);
                const int barH = std::max(3, Scale(4));
                const int barLeft = Scale(10);
                const int barRight = std::max(barLeft + 10, w - rightScrollPad - pctW - Scale(4));
                FillSolidRect(memDc, RECT{barLeft, barTop, barRight, barTop + barH}, pal.barDivider);
                const int barFullW = barRight - barLeft;
                const int fillW = static_cast<int>(
                    (static_cast<double>(entry.bytes) / static_cast<double>(maxBytes)) * barFullW);
                if (fillW > 0) {
                    FillSolidRect(memDc, RECT{barLeft, barTop, barLeft + std::min(barFullW, fillW), barTop + barH},
                                  entry.isDirectFilesRow ? pal.textSecondary : pal.accent);
                }

                const double pct = (m_snapshot.totalBytes > 0)
                                       ? (static_cast<double>(entry.bytes) * 100.0 /
                                          static_cast<double>(m_snapshot.totalBytes))
                                       : 0.0;
                wchar_t pctBuf[24]{};
                swprintf_s(pctBuf, L"%.1f%%", pct);
                if (m_smallFont) SelectObject(memDc, m_smallFont.get());
                RECT pctRc{w - rightScrollPad - pctW, rr.top + Scale(21), w - rightScrollPad, rr.bottom - Scale(2)};
                SetTextColor(memDc, pal.textSecondary);
                DrawTextW(memDc, pctBuf, -1, &pctRc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

                DrawLineSolid(memDc, Scale(10), rr.bottom - 1, w - rightScrollPad, rr.bottom - 1, pal.popupDivider);
            }

            RestoreDC(memDc, savedDc);

            if (hasScroll) {
                const int visibleCount = MaxVisibleRows(h);
                const int total = static_cast<int>(m_snapshot.entries.size());
                const int trackTop = hdrH + Scale(4);
                const int trackH = std::max(1, h - trackTop - Scale(4));
                const int thumbH = std::max(Scale(18), (trackH * visibleCount) / total);
                const int maxScroll = std::max(1, total - visibleCount);
                const int thumbY = trackTop + ((trackH - thumbH) * m_scrollOffset) / maxScroll;
                FillSolidRect(memDc, RECT{w - Scale(5), thumbY, w - Scale(2), thumbY + thumbH}, pal.popupBorder);
            }
        }
    }

    m_backBuffer.End(hdc, 0, 0, w, h);
    if (oldFont) {
        SelectObject(memDc, oldFont);
    }
}

LRESULT FolderSizePanel::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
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

    case WM_MOUSEMOVE: {
        if (!m_trackingMouse) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
            TrackMouseEvent(&tme);
            m_trackingMouse = true;
        }
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        const RECT closeRc = CloseButtonRect(rc.right - rc.left);
        const bool hovClose = (PtInRect(&closeRc, pt) != FALSE);
        const int hovRow = hovClose ? -1 : HitTestRow(pt);
        if (hovClose != m_hoverClose || hovRow != m_hoverRow) {
            m_hoverClose = hovClose;
            m_hoverRow = hovRow;
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        m_trackingMouse = false;
        if (m_hoverClose || m_hoverRow != -1) {
            m_hoverClose = false;
            m_hoverRow = -1;
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
        return 0;

    case WM_LBUTTONUP: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        const RECT closeRc = CloseButtonRect(rc.right - rc.left);
        if (PtInRect(&closeRc, pt)) {
            if (m_callbacks.onClosePanel) {
                m_callbacks.onClosePanel();
            }
            return 0;
        }
        const int idx = HitTestRow(pt);
        if (idx >= 0 && static_cast<size_t>(idx) < m_snapshot.entries.size()) {
            const auto& e = m_snapshot.entries[static_cast<size_t>(idx)];
            if (!e.isDirectFilesRow && !e.fullPath.empty() && m_callbacks.onSelectFolder) {
                m_callbacks.onSelectFolder(e.fullPath);
            }
        }
        return 0;
    }

    case WM_LBUTTONDBLCLK: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const int idx = HitTestRow(pt);
        if (idx >= 0 && static_cast<size_t>(idx) < m_snapshot.entries.size()) {
            const auto& e = m_snapshot.entries[static_cast<size_t>(idx)];
            if (!e.isDirectFilesRow && !e.fullPath.empty() && m_callbacks.onOpenFolder) {
                m_callbacks.onOpenFolder(e.fullPath);
            }
        }
        return 0;
    }

    case WM_MOUSEWHEEL: {
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        const int vis = MaxVisibleRows(rc.bottom - rc.top);
        const int maxScroll = std::max(0, static_cast<int>(m_snapshot.entries.size()) - vis);
        if (maxScroll > 0) {
            m_wheelRemainder += GET_WHEEL_DELTA_WPARAM(wParam);
            const int steps = -m_wheelRemainder / WHEEL_DELTA;
            if (steps != 0) {
                m_wheelRemainder %= WHEEL_DELTA;
                const int next = std::clamp(m_scrollOffset + steps, 0, maxScroll);
                if (next != m_scrollOffset) {
                    m_scrollOffset = next;
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
            }
        }
        return 0;
    }

    default:
        break;
    }
    return DefWindowProcW(m_hwnd, msg, wParam, lParam);
}

}  // namespace etab
