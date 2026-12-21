#include "ui/Theme.h"

namespace etab {
namespace {

const ThemePalette kLightPalette{
    // TabStrip
    .stripBgActive = RGB(222, 225, 230),
    .stripBgInactive = RGB(236, 238, 242),
    .stripBorder = RGB(200, 204, 210),
    .tabActiveBg = RGB(255, 255, 255),
    .tabHoverBg = RGB(238, 240, 244),
    .tabTextActive = RGB(32, 33, 36),
    .tabTextInactive = RGB(75, 78, 84),
    .tabSep = RGB(194, 198, 204),
    .closeHoverBg = RGB(210, 214, 220),
    .closeIcon = RGB(105, 110, 118),
    .closeIconHover = RGB(20, 20, 20),
    .captionGlyph = RGB(32, 33, 36),
    .captionGlyphInactive = RGB(115, 120, 128),
    .captionHoverBg = RGB(205, 209, 216),
    .captionCloseHoverBg = RGB(232, 17, 35),
    .dropTargetHighlight = RGB(26, 115, 232),

    // NavBar / BookmarkBar
    .barBg = RGB(255, 255, 255),
    .barDivider = RGB(218, 220, 224),
    .iconEnabled = RGB(45, 48, 52),
    .iconDisabled = RGB(185, 189, 194),
    .btnHoverBg = RGB(229, 234, 240),
    .addrBg = RGB(241, 243, 244),
    .addrEditBg = RGB(255, 255, 255),
    .addrBorder = RGB(218, 220, 224),
    .addrFocusBorder = RGB(26, 115, 232),
    .textPrimary = RGB(32, 33, 36),
    .textSecondary = RGB(128, 134, 142),
    .accent = RGB(0, 103, 192),
    .accentFill = RGB(229, 241, 255),
    .starActive = RGB(245, 166, 35),

    // Popup / Overlay
    .popupBg = RGB(255, 255, 255),
    .popupInputBg = RGB(249, 250, 252),
    .popupBorder = RGB(190, 195, 204),
    .popupDivider = RGB(224, 227, 232),
    .rowSelectBg = RGB(229, 241, 255),
    .rowHoverBg = RGB(242, 245, 249),
    .matchHighlightText = RGB(0, 90, 176),
    .matchHighlightBg = RGB(214, 234, 255),

    // Dual-pane splitter / header
    .paneHeaderBg = RGB(244, 246, 248),
    .paneHeaderActiveBg = RGB(255, 255, 255),
    .splitterBg = RGB(218, 222, 228),
    .splitterHoverBg = RGB(0, 103, 192),
};

}  // namespace

const ThemePalette& GetThemePalette() noexcept {
    return kLightPalette;
}

GdiBackBuffer::~GdiBackBuffer() {
    Reset();
}

HDC GdiBackBuffer::Begin(HDC targetDc, int width, int height) noexcept {
    if (!targetDc || width <= 0 || height <= 0) {
        return nullptr;
    }
    if (!m_dc) {
        m_dc = CreateCompatibleDC(targetDc);
        if (!m_dc) {
            return nullptr;
        }
    }
    const bool needAlloc = !m_bmp ||
                           width > m_capWidth ||
                           height > m_capHeight ||
                           width * 2 < m_capWidth ||
                           height * 2 < m_capHeight;
    if (needAlloc) {
        if (m_bmp) {
            if (m_oldBmp) {
                SelectObject(m_dc, m_oldBmp);
                m_oldBmp = nullptr;
            }
            DeleteObject(m_bmp);
            m_bmp = nullptr;
        }
        m_bmp = CreateCompatibleBitmap(targetDc, width, height);
        if (!m_bmp) {
            m_width = 0;
            m_height = 0;
            m_capWidth = 0;
            m_capHeight = 0;
            return nullptr;
        }
        m_oldBmp = SelectObject(m_dc, m_bmp);
        m_capWidth = width;
        m_capHeight = height;
    }
    m_width = width;
    m_height = height;
    return m_dc;
}

void GdiBackBuffer::End(HDC targetDc, int x, int y, int width, int height, int srcX, int srcY) noexcept {
    if (!targetDc || !m_dc || !m_bmp || width <= 0 || height <= 0) {
        return;
    }
    BitBlt(targetDc, x, y, width, height, m_dc, srcX, srcY, SRCCOPY);
}

void GdiBackBuffer::Reset() noexcept {
    if (m_dc) {
        if (m_oldBmp) {
            SelectObject(m_dc, m_oldBmp);
            m_oldBmp = nullptr;
        }
        if (m_bmp) {
            DeleteObject(m_bmp);
            m_bmp = nullptr;
        }
        DeleteDC(m_dc);
        m_dc = nullptr;
    } else if (m_bmp) {
        DeleteObject(m_bmp);
        m_bmp = nullptr;
    }
    m_width = 0;
    m_height = 0;
    m_capWidth = 0;
    m_capHeight = 0;
}

}  // namespace etab
