#pragma once

#include <windows.h>
#include <wil/resource.h>

#include <functional>
#include <string>
#include <vector>

namespace etab {

struct TabStripItem {
    std::wstring title;
    HICON icon = nullptr;
    bool active = false;
    bool pinned = false;
};

struct TabStripCallbacks {
    std::function<void(size_t index)> onSelectTab;
    std::function<void(size_t index)> onCloseTab;
    std::function<void()> onNewTab;
    std::function<void(size_t fromIndex, size_t toIndex)> onReorderTab;
    std::function<void(size_t tabIndex, POINT screenPt)> onTabDragMove;
    std::function<void(size_t tabIndex, POINT screenPt)> onTabDragEnd;
    std::function<void()> onTabDragCancel;
    std::function<void(size_t index, POINT screenPt)> onTabContextMenu;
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
    void SetBounds(int x, int y, int width, int height);
    void SetDpi(UINT dpi);
    int PreferredHeight() const noexcept;

    void SetItems(std::vector<TabStripItem> items);
    void SetMaximized(bool maximized);
    void SetWindowActive(bool active);
    bool IsCaptionDragPoint(POINT clientPt) const noexcept;

    HWND Hwnd() const noexcept { return m_hwnd; }

private:
    enum class HitZone {
        None,
        Tab,
        CloseButton,
        NewTabButton,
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
    HitResult HitTest(POINT pt) const noexcept;
    void Paint(HDC hdc);
    void DrawCaptionGlyph(HDC hdc, HitZone zone, const RECT& rc, COLORREF color) const;

    static void EnsureClassRegistered(HINSTANCE hInst);
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    HWND m_hwnd = nullptr;
    UINT m_dpi = 96;
    wil::unique_hfont m_font;
    TabStripCallbacks m_callbacks;

    std::vector<TabStripItem> m_items;
    std::vector<TabLayout> m_layouts;
    RECT m_newTabRect{};
    RECT m_minRect{};
    RECT m_maxRect{};
    RECT m_closeWinRect{};

    bool m_maximized = false;
    bool m_windowActive = true;
    HitResult m_hover{};
    bool m_trackingMouse = false;

    // Drag-to-reorder state
    bool m_mouseDownOnTab = false;
    bool m_draggingTab = false;
    size_t m_dragTabIndex = 0;
    POINT m_dragStartPt{};
};

}  // namespace etab
