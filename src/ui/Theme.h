#pragma once

#include <windows.h>

namespace etab {

enum class ThemeMode {
    System,
    Light,
    Dark,
};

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

bool IsSystemDarkMode();
bool ResolveDarkMode(ThemeMode mode);
const ThemePalette& GetThemePalette(bool dark) noexcept;
void ApplyAppDarkMode(bool dark);
void ApplyWindowDarkMode(HWND hwnd, bool dark);

}  // namespace etab
