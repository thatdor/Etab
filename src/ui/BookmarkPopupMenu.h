#pragma once

#include "app/BookmarkModel.h"
#include "shell/IconCache.h"

#include <windows.h>
#include <wil/resource.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace etab {

struct BookmarkPopupCallbacks {
    std::function<void(const std::wstring& path)> onOpenCurrentTab;
    std::function<void(const std::wstring& path)> onOpenNewTabBackground;
    std::function<void(const std::string& nodeId, POINT screenPt)> onContextMenu;
};

class BookmarkMenuController;

class BookmarkPopupMenu {
public:
    BookmarkPopupMenu(BookmarkMenuController* controller, size_t depth);
    ~BookmarkPopupMenu();

    BookmarkPopupMenu(const BookmarkPopupMenu&) = delete;
    BookmarkPopupMenu& operator=(const BookmarkPopupMenu&) = delete;

    bool Create(HWND ownerHwnd,
                POINT screenPos,
                const RECT* anchorRect,
                UINT dpi,
                std::vector<const BookmarkNode*> items,
                IconCache* iconCache);
    void Destroy();

    HWND Hwnd() const noexcept { return m_hwnd; }
    size_t ItemCount() const noexcept { return m_items.size(); }
    const BookmarkNode* ItemAt(size_t index) const noexcept;
    void Repaint();

private:
    friend class BookmarkMenuController;

    int Scale(int dip) const noexcept;
    void RebuildFont();
    void ComputeGeometry(POINT screenPos, const RECT* anchorRect, RECT& outRect);
    int HitTestIndex(POINT clientPt) const noexcept;
    RECT ItemRect(size_t index) const noexcept;
    void Paint(HDC hdc);
    void TriggerItemLeftClick(size_t index);
    void TriggerItemMiddleClick(size_t index);

    static void EnsureClassRegistered(HINSTANCE hInst);
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    BookmarkMenuController* m_controller = nullptr;
    size_t m_depth = 0;
    HWND m_hwnd = nullptr;
    UINT m_dpi = 96;
    wil::unique_hfont m_font;
    IconCache* m_iconCache = nullptr;

    std::vector<const BookmarkNode*> m_items;
    int m_width = 200;
    int m_height = 40;
    int m_rowHeight = 28;
    int m_hoverIndex = -1;
    int m_openChildIndex = -1;
    bool m_trackingMouse = false;
};

class BookmarkMenuController {
public:
    BookmarkMenuController() = default;
    ~BookmarkMenuController();

    BookmarkMenuController(const BookmarkMenuController&) = delete;
    BookmarkMenuController& operator=(const BookmarkMenuController&) = delete;

    bool Show(HWND ownerHwnd,
              POINT screenPos,
              const RECT* anchorRect,
              UINT dpi,
              std::vector<const BookmarkNode*> items,
              IconCache* iconCache,
              bool closeOnMiddleClick,
              BookmarkPopupCallbacks callbacks);

    void DismissAll();
    void DismissFromDepth(size_t depth);
    void OpenSubmenu(size_t parentDepth, size_t itemIndex, const BookmarkNode* folderNode, RECT itemScreenRect);

    bool IsOpen() const noexcept { return !m_menus.empty(); }
    size_t OpenDepth() const noexcept { return m_menus.size(); }
    bool IsMenuHwnd(HWND hwnd) const noexcept;
    bool IsPointInAnyMenu(POINT screenPt) const noexcept;

    void NotifyIconsUpdated();

    // Helper for automated tests.
    bool SimulateMiddleClickItem(size_t depth, size_t itemIndex);
    bool SimulateHoverOpenSubmenu(size_t depth, size_t itemIndex);

private:
    friend class BookmarkPopupMenu;

    HWND m_ownerHwnd = nullptr;
    UINT m_dpi = 96;
    IconCache* m_iconCache = nullptr;
    bool m_closeOnMiddleClick = false;
    BookmarkPopupCallbacks m_callbacks;
    std::vector<std::unique_ptr<BookmarkPopupMenu>> m_menus;
};

}  // namespace etab
