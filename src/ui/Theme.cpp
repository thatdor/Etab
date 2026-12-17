#include "ui/Theme.h"

#include <dwmapi.h>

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

const ThemePalette kDarkPalette{
    // TabStrip
    .stripBgActive = RGB(32, 33, 36),
    .stripBgInactive = RGB(41, 42, 45),
    .stripBorder = RGB(58, 60, 64),
    .tabActiveBg = RGB(50, 52, 56),
    .tabHoverBg = RGB(44, 46, 50),
    .tabTextActive = RGB(240, 242, 245),
    .tabTextInactive = RGB(178, 182, 190),
    .tabSep = RGB(74, 77, 82),
    .closeHoverBg = RGB(75, 78, 84),
    .closeIcon = RGB(170, 174, 182),
    .closeIconHover = RGB(245, 245, 245),
    .captionGlyph = RGB(230, 232, 236),
    .captionGlyphInactive = RGB(140, 144, 152),
    .captionHoverBg = RGB(62, 65, 70),
    .captionCloseHoverBg = RGB(232, 17, 35),
    .dropTargetHighlight = RGB(96, 165, 250),

    // NavBar / BookmarkBar
    .barBg = RGB(40, 42, 46),
    .barDivider = RGB(62, 65, 70),
    .iconEnabled = RGB(224, 226, 230),
    .iconDisabled = RGB(102, 106, 114),
    .btnHoverBg = RGB(62, 65, 72),
    .addrBg = RGB(30, 32, 35),
    .addrEditBg = RGB(28, 30, 33),
    .addrBorder = RGB(70, 73, 79),
    .addrFocusBorder = RGB(96, 165, 250),
    .textPrimary = RGB(238, 240, 244),
    .textSecondary = RGB(156, 163, 175),
    .accent = RGB(96, 165, 250),
    .accentFill = RGB(42, 64, 92),
    .starActive = RGB(250, 185, 65),

    // Popup / Overlay
    .popupBg = RGB(36, 38, 42),
    .popupInputBg = RGB(28, 30, 34),
    .popupBorder = RGB(72, 76, 84),
    .popupDivider = RGB(60, 64, 70),
    .rowSelectBg = RGB(48, 72, 104),
    .rowHoverBg = RGB(52, 55, 62),
    .matchHighlightText = RGB(147, 197, 253),
    .matchHighlightBg = RGB(38, 78, 128),

    // Dual-pane splitter / header
    .paneHeaderBg = RGB(33, 35, 38),
    .paneHeaderActiveBg = RGB(46, 48, 53),
    .splitterBg = RGB(58, 61, 66),
    .splitterHoverBg = RGB(96, 165, 250),
};

}  // namespace

bool IsSystemDarkMode() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(
            HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            0,
            KEY_QUERY_VALUE,
            &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD val = 1;
    DWORD size = sizeof(val);
    DWORD type = 0;
    const LONG rc = RegQueryValueExW(
        hKey,
        L"AppsUseLightTheme",
        nullptr,
        &type,
        reinterpret_cast<BYTE*>(&val),
        &size);
    RegCloseKey(hKey);
    if (rc != ERROR_SUCCESS || type != REG_DWORD) {
        return false;
    }
    return val == 0;
}

bool ResolveDarkMode(ThemeMode mode) {
    switch (mode) {
    case ThemeMode::Dark:
        return true;
    case ThemeMode::Light:
        return false;
    case ThemeMode::System:
    default:
        return IsSystemDarkMode();
    }
}

const ThemePalette& GetThemePalette(bool dark) noexcept {
    return dark ? kDarkPalette : kLightPalette;
}

void ApplyAppDarkMode(bool dark) {
    HMODULE hUxTheme = GetModuleHandleW(L"uxtheme.dll");
    if (!hUxTheme) {
        hUxTheme = LoadLibraryW(L"uxtheme.dll");
    }
    if (!hUxTheme) {
        return;
    }

    using SetPreferredAppModeFn = int(WINAPI*)(int appMode);
    using FlushMenuThemesFn = void(WINAPI*)();

    // Ordinal 135: SetPreferredAppMode (2 = ForceDark, 3 = ForceLight)
    // Ordinal 136: FlushMenuThemes
    auto setMode = reinterpret_cast<SetPreferredAppModeFn>(
        GetProcAddress(hUxTheme, MAKEINTRESOURCEA(135)));
    if (setMode) {
        setMode(dark ? 2 : 3);
    }
    auto flushMenus = reinterpret_cast<FlushMenuThemesFn>(
        GetProcAddress(hUxTheme, MAKEINTRESOURCEA(136)));
    if (flushMenus) {
        flushMenus();
    }
}

void ApplyWindowDarkMode(HWND hwnd, bool dark) {
    if (!hwnd || !IsWindow(hwnd)) {
        return;
    }
    BOOL val = dark ? TRUE : FALSE;
    // DWMWA_USE_IMMERSIVE_DARK_MODE = 20 (Win10 2004+), fallback 19 (Win10 1809/1903)
    constexpr DWORD kDwmwaImmersiveDarkMode = 20;
    constexpr DWORD kDwmwaImmersiveDarkModeLegacy = 19;
    if (FAILED(DwmSetWindowAttribute(hwnd, kDwmwaImmersiveDarkMode, &val, sizeof(val)))) {
        DwmSetWindowAttribute(hwnd, kDwmwaImmersiveDarkModeLegacy, &val, sizeof(val));
    }
}

}  // namespace etab
