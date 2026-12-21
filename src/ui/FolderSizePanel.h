#pragma once

#include "search/FolderSizeCalculator.h"
#include "ui/Theme.h"

#include <windows.h>
#include <wil/resource.h>

#include <functional>
#include <string>
#include <string_view>

namespace etab {

struct FolderSizePanelCallbacks {
    std::function<void(const std::wstring& fullPath)> onSelectFolder;
    std::function<void(const std::wstring& fullPath)> onOpenFolder;
    std::function<void()> onClosePanel;
};

class FolderSizePanel {
public:
    FolderSizePanel() = default;
    ~FolderSizePanel();

    FolderSizePanel(const FolderSizePanel&) = delete;
    FolderSizePanel& operator=(const FolderSizePanel&) = delete;

    bool Create(HWND parentHwnd, UINT dpi, FolderSizePanelCallbacks callbacks);
    void Destroy();
    void SetBounds(int x, int y, int width, int height);
    void SetVisible(bool visible);
    bool IsVisible() const noexcept { return m_visible; }
    void SetDpi(UINT dpi);

    void SetSnapshot(const FolderSizeSnapshot& snapshot);
    void SetUnsupported(std::wstring_view message);
    void ReleaseBackBuffer() noexcept { m_backBuffer.Reset(); }

    HWND Hwnd() const noexcept { return m_hwnd; }
    const FolderSizeSnapshot& Snapshot() const noexcept { return m_snapshot; }

private:
    int Scale(int dip) const noexcept;
    void RebuildFonts();
    int HeaderHeight() const noexcept;
    int RowHeight() const noexcept;
    int MaxVisibleRows(int clientH) const noexcept;
    RECT CloseButtonRect(int clientW) const noexcept;
    RECT RowRect(int visibleRow, int clientW) const noexcept;
    int HitTestRow(POINT pt) const noexcept;
    void Paint(HDC hdc);

    static void EnsureClassRegistered(HINSTANCE hInst);
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    HWND m_hwnd = nullptr;
    UINT m_dpi = 96;
    bool m_visible = false;
    bool m_unsupported = false;
    std::wstring m_unsupportedMsg;

    wil::unique_hfont m_font;
    wil::unique_hfont m_boldFont;
    wil::unique_hfont m_smallFont;
    wil::unique_hfont m_iconFont;
    GdiBackBuffer m_backBuffer;

    FolderSizePanelCallbacks m_callbacks;
    FolderSizeSnapshot m_snapshot;

    int m_scrollOffset = 0;
    int m_wheelRemainder = 0;
    int m_hoverRow = -1;
    bool m_hoverClose = false;
    bool m_trackingMouse = false;
};

}  // namespace etab
