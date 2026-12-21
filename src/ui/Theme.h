#pragma once

#include <windows.h>

namespace etab {

struct ThemePalette {
    // TabStrip
    COLORREF stripBgActive = 0;
    COLORREF stripBgInactive = 0;
    COLORREF stripBorder = 0;
    COLORREF tabActiveBg = 0;
    COLORREF tabHoverBg = 0;
    COLORREF tabTextActive = 0;
    COLORREF tabTextInactive = 0;
    COLORREF tabSep = 0;
    COLORREF closeHoverBg = 0;
    COLORREF closeIcon = 0;
    COLORREF closeIconHover = 0;
    COLORREF captionGlyph = 0;
    COLORREF captionGlyphInactive = 0;
    COLORREF captionHoverBg = 0;
    COLORREF captionCloseHoverBg = 0;
    COLORREF dropTargetHighlight = 0;

    // NavBar / BookmarkBar
    COLORREF barBg = 0;
    COLORREF barDivider = 0;
    COLORREF iconEnabled = 0;
    COLORREF iconDisabled = 0;
    COLORREF btnHoverBg = 0;
    COLORREF addrBg = 0;
    COLORREF addrEditBg = 0;
    COLORREF addrBorder = 0;
    COLORREF addrFocusBorder = 0;
    COLORREF textPrimary = 0;
    COLORREF textSecondary = 0;
    COLORREF accent = 0;
    COLORREF accentFill = 0;
    COLORREF starActive = 0;

    // Popup / Overlay
    COLORREF popupBg = 0;
    COLORREF popupInputBg = 0;
    COLORREF popupBorder = 0;
    COLORREF popupDivider = 0;
    COLORREF rowSelectBg = 0;
    COLORREF rowHoverBg = 0;
    COLORREF matchHighlightText = 0;
    COLORREF matchHighlightBg = 0;

    // Dual-pane splitter / header
    COLORREF paneHeaderBg = 0;
    COLORREF paneHeaderActiveBg = 0;
    COLORREF splitterBg = 0;
    COLORREF splitterHoverBg = 0;
};

const ThemePalette& GetThemePalette() noexcept;

inline void FillSolidRect(HDC hdc, const RECT& rc, COLORREF color) noexcept {
    if (!hdc || rc.right <= rc.left || rc.bottom <= rc.top) {
        return;
    }
    const COLORREF prev = SetBkColor(hdc, color);
    ExtTextOutW(hdc, 0, 0, ETO_OPAQUE, &rc, nullptr, 0, nullptr);
    if (prev != CLR_INVALID) {
        SetBkColor(hdc, prev);
    }
}

inline void DrawRoundRectSolid(HDC hdc,
                               const RECT& rc,
                               int radius,
                               COLORREF fill,
                               COLORREF border) noexcept {
    if (!hdc || rc.right <= rc.left || rc.bottom <= rc.top) {
        return;
    }
    HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(DC_BRUSH));
    HGDIOBJ oldPen = SelectObject(hdc, GetStockObject(DC_PEN));
    const COLORREF prevBrush = SetDCBrushColor(hdc, fill);
    const COLORREF prevPen = SetDCPenColor(hdc, border);
    RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, radius, radius);
    if (prevBrush != CLR_INVALID) {
        SetDCBrushColor(hdc, prevBrush);
    }
    if (prevPen != CLR_INVALID) {
        SetDCPenColor(hdc, prevPen);
    }
    SelectObject(hdc, oldPen);
    SelectObject(hdc, oldBrush);
}

inline void DrawLineSolid(HDC hdc, int x1, int y1, int x2, int y2, COLORREF color) noexcept {
    if (!hdc) {
        return;
    }
    HGDIOBJ oldPen = SelectObject(hdc, GetStockObject(DC_PEN));
    const COLORREF prevPen = SetDCPenColor(hdc, color);
    MoveToEx(hdc, x1, y1, nullptr);
    LineTo(hdc, x2, y2);
    if (prevPen != CLR_INVALID) {
        SetDCPenColor(hdc, prevPen);
    }
    SelectObject(hdc, oldPen);
}

inline void FrameSolidRect(HDC hdc, const RECT& rc, COLORREF color) noexcept {
    if (!hdc || rc.right <= rc.left || rc.bottom <= rc.top) {
        return;
    }
    HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(NULL_BRUSH));
    HGDIOBJ oldPen = SelectObject(hdc, GetStockObject(DC_PEN));
    const COLORREF prevPen = SetDCPenColor(hdc, color);
    Rectangle(hdc, rc.left, rc.top, rc.right, rc.bottom);
    if (prevPen != CLR_INVALID) {
        SetDCPenColor(hdc, prevPen);
    }
    SelectObject(hdc, oldPen);
    SelectObject(hdc, oldBrush);
}

inline void DrawBookmarkRibbonIcon(HDC hdc,
                                   const RECT& iconRc,
                                   COLORREF accentColor,
                                   COLORREF fillColor) noexcept {
    if (!hdc || iconRc.right <= iconRc.left || iconRc.bottom <= iconRc.top) {
        return;
    }
    const int w = iconRc.right - iconRc.left;
    const int h = iconRc.bottom - iconRc.top;
    const int left = iconRc.left + (w * 3) / 16;
    const int right = iconRc.right - (w * 3) / 16;
    const int top = iconRc.top + (h * 2) / 16;
    const int bottom = iconRc.bottom - (h * 2) / 16;
    const int midX = (left + right) / 2;
    const int notchY = bottom - (h * 4) / 16;
    const POINT pts[5] = {
        {left, top},
        {right, top},
        {right, bottom},
        {midX, notchY},
        {left, bottom},
    };
    HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(DC_BRUSH));
    HGDIOBJ oldPen = SelectObject(hdc, GetStockObject(DC_PEN));
    const COLORREF prevBrush = SetDCBrushColor(hdc, fillColor);
    const COLORREF prevPen = SetDCPenColor(hdc, accentColor);
    Polygon(hdc, pts, 5);
    if (prevBrush != CLR_INVALID) {
        SetDCBrushColor(hdc, prevBrush);
    }
    if (prevPen != CLR_INVALID) {
        SetDCPenColor(hdc, prevPen);
    }
    SelectObject(hdc, oldPen);
    SelectObject(hdc, oldBrush);
}

class GdiBackBuffer {
public:
    GdiBackBuffer() = default;
    ~GdiBackBuffer();

    GdiBackBuffer(const GdiBackBuffer&) = delete;
    GdiBackBuffer& operator=(const GdiBackBuffer&) = delete;

    HDC Begin(HDC targetDc, int width, int height) noexcept;
    void End(HDC targetDc, int x, int y, int width, int height, int srcX = 0, int srcY = 0) noexcept;
    void Reset() noexcept;
    bool HasBuffer() const noexcept { return m_bmp != nullptr; }

private:
    HDC m_dc = nullptr;
    HBITMAP m_bmp = nullptr;
    HGDIOBJ m_oldBmp = nullptr;
    int m_width = 0;
    int m_height = 0;
    int m_capWidth = 0;
    int m_capHeight = 0;
};

}  // namespace etab
