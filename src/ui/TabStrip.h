#pragma once

#include "ui/Theme.h"

#include <windows.h>
#include <oleidl.h>
#include <wil/resource.h>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace etab {

struct TabStripItem {
    std::wstring title;
    std::wstring tooltipPath;
    HICON icon = nullptr;
    bool active = false;
    bool pinned = false;
    bool hasColor = false;
    COLORREF color = 0;
};

struct TabStripCallbacks {
    std::function<void(size_t index)> onSelectTab;
    std::function<void(size_t index)> onCloseTab;
    std::function<void()> onNewTab;
    std::function<void(POINT screenPt)> onShowTabListMenu;
    std::function<void(size_t fromIndex, size_t toIndex)> onReorderTab;
    std::function<void(size_t tabIndex, POINT screenPt)> onTabDragMove;
    std::function<void(size_t tabIndex, POINT screenPt)> onTabDragEnd;
    std::function<void()> onTabDragCancel;
    std::function<void(size_t index, POINT screenPt)> onTabContextMenu;
    std::function<std::wstring(size_t index)> getTabFileSystemPath;
    std::function<void(size_t index, const std::vector<std::wstring>& files, bool move)> onDropFilesOnTab;
    std::function<void()> onMinimize;
    std::function<void()> onMaximizeRestore;
    std::function<void()> onCloseWindow;
};

class TabStrip {
public:
    TabStrip() = default;
    ~TabStrip();

    TabStrip(const TabStrip&) = delete;
    TabStrip& operator=(const TabStrip&) = delete;

    bool Create(HWND parentHwnd, UINT dpi, TabStripCallbacks callbacks);
    void Destroy();
    void SetBounds(int x, int y, int width, int height);
    void SetDpi(UINT dpi);
    int PreferredHeight() const noexcept;

    void SetItems(std::vector<TabStripItem> items);
    void SetShowTabIcons(bool show);
    bool ShowTabIcons() const noexcept { return m_showTabIcons; }
    std::optional<RECT> TabRectAt(size_t index) const noexcept;
    void SetMaximized(bool maximized);
    void SetWindowActive(bool active);
    bool IsCaptionDragPoint(POINT clientPt) const noexcept;
    bool IsMaxButtonPoint(POINT clientPt) const noexcept;
    void SetExternalMaxHover(bool hover);

    bool HasOverflow() const noexcept { return m_hasOverflow; }
    int ScrollOffsetPx() const noexcept { return m_scrollOffsetPx; }
    HWND Hwnd() const noexcept { return m_hwnd; }
    void ReleaseBackBuffer() noexcept { m_backBuffer.Reset(); }

private:
    class DropTarget;
    friend class DropTarget;

    enum class HitZone {
        None,
        Tab,
        CloseButton,
        NewTabButton,
        TabListButton,
        MinButton,
        MaxButton,
        CloseWinButton,
    };

    struct HitResult {
        HitZone zone = HitZone::None;
        size_t index = 0;
    };

    struct TabLayout {
        RECT tabRect{};
        RECT closeRect{};
    };

    int Scale(int dip) const noexcept;
    void RebuildFont();
    void RecomputeLayouts();
    void EnsureActiveTabVisible();
    HitResult HitTest(POINT pt) const noexcept;
    RECT RectForHit(const HitResult& hit) const noexcept;
    void UpdateTooltip(const HitResult& hit);
    void Paint(HDC hdc);
    void DrawCaptionGlyph(HDC hdc, HitZone zone, const RECT& rc, COLORREF color) const;

    void UpdateFileDropTarget(POINT screenPt, int targetTabIndex);
    void ClearFileDropTarget();

    static void EnsureClassRegistered(HINSTANCE hInst);
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    HWND m_hwnd = nullptr;
    HWND m_tooltipHwnd = nullptr;
    UINT m_dpi = 96;
    wil::unique_hfont m_font;
    wil::unique_hfont m_iconFont;
    TabStripCallbacks m_callbacks;

    std::vector<TabStripItem> m_items;
    std::vector<TabLayout> m_layouts;
    int m_pinnedEndX = 0;
    int m_scrollViewportRight = 0;
    int m_scrollOffsetPx = 0;
    int m_maxScrollOffsetPx = 0;
    bool m_hasOverflow = false;

    RECT m_newTabRect{};
    RECT m_tabListBtnRect{};
    RECT m_minRect{};
    RECT m_maxRect{};
    RECT m_closeWinRect{};

    bool m_maximized = false;
    bool m_windowActive = true;
    bool m_externalMaxHover = false;
    bool m_showTabIcons = true;
    HitResult m_hover{};
    std::wstring m_lastTooltipText;
    bool m_trackingMouse = false;

    // Drag-to-reorder state
    bool m_mouseDownOnTab = false;
    bool m_draggingTab = false;
    size_t m_dragTabIndex = 0;
    POINT m_dragStartPt{};
    HitResult m_pressedButton{};

    // External file drop target state
    DropTarget* m_dropTarget = nullptr;
    int m_fileDropTabIndex = -1;
    GdiBackBuffer m_backBuffer;
};

}  // namespace etab
