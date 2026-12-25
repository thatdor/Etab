#pragma once

#include "app/AppConfig.h"
#include "app/BookmarkModel.h"
#include "shell/IconCache.h"
#include "ui/Theme.h"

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
    std::function<bool(const std::string& nodeId, const std::string& targetParentFolderId, int targetIndex)> onMoveNode;
    std::function<void(const std::string& nodeId, POINT screenPt)> onExternalDragMove;
    std::function<bool(const std::string& nodeId, POINT screenPt)> onExternalDragDrop;
    std::function<void()> onExternalDragCancel;
    std::function<bool(const std::string& ancestorId, const std::string& candidateId)> isDescendantOrSelf;
};

class BookmarkMenuController;

class BookmarkPopupMenu {
public:
    BookmarkPopupMenu(BookmarkMenuController* controller,
                      size_t depth,
                      std::string parentFolderId = {},
                      size_t indexOffset = 0);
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
    const std::string& ParentFolderId() const noexcept { return m_parentFolderId; }
    size_t IndexOffset() const noexcept { return m_indexOffset; }
    void RebindItems(std::vector<const BookmarkNode*> items);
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
    void ClearDragFeedback();

    static void EnsureClassRegistered(HINSTANCE hInst);
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    BookmarkMenuController* m_controller = nullptr;
    size_t m_depth = 0;
    std::string m_parentFolderId;
    size_t m_indexOffset = 0;

    HWND m_hwnd = nullptr;
    UINT m_dpi = 96;
    wil::unique_hfont m_font;
    wil::unique_hfont m_iconFont;
    IconCache* m_iconCache = nullptr;
    BookmarkFolderIconStyle m_folderIconStyle = BookmarkFolderIconStyle::NativeOpenFolder;

    std::vector<const BookmarkNode*> m_items;
    int m_width = 200;
    int m_height = 40;
    int m_rowHeight = 28;
    int m_scrollOffset = 0;
    int m_maxVisibleRows = 16;
    int m_wheelRemainder = 0;
    int m_hoverIndex = -1;
    int m_openChildIndex = -1;
    bool m_trackingMouse = false;

    // Drag tracking (reordering & cross-folder move)
    int m_mouseDownIndex = -1;
    bool m_dragging = false;
    std::string m_dragNodeId;
    POINT m_dragStartPt{};

    // Drop feedback state
    int m_dropLineY = -1;
    int m_dropHighlightRow = -1;
    int m_dropInsertIndex = -1;
    std::string m_dropTargetFolderId;
    bool m_dropIntoEmpty = false;
    GdiBackBuffer m_backBuffer;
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
              BookmarkPopupCallbacks callbacks,
              std::string parentFolderId = {},
              size_t indexOffset = 0);

    void DismissAll();
    void DismissFromDepth(size_t depth);
    void OpenSubmenu(size_t parentDepth, size_t itemIndex, const BookmarkNode* folderNode, RECT itemScreenRect);

    bool IsOpen() const noexcept { return !m_menus.empty(); }
    size_t OpenDepth() const noexcept { return m_menus.size(); }
    HWND MenuHwndAt(size_t depth) const noexcept {
        return (depth < m_menus.size() && m_menus[depth]) ? m_menus[depth]->Hwnd() : nullptr;
    }
    bool IsMenuHwnd(HWND hwnd) const noexcept;
    bool IsPointInAnyMenu(POINT screenPt) const noexcept;

    bool UpdateDragOver(std::string dragNodeId, POINT screenPt);
    bool CommitDragDrop(std::string dragNodeId, POINT screenPt);
    void ClearAllDragFeedback();
    void HandleDragMove(std::string dragNodeId, POINT screenPt);
    void HandleDragDrop(std::string dragNodeId, POINT screenPt);
    void RefreshFromModel(const BookmarkModel* model);

    void NotifyIconsUpdated();
    void SetFolderIconStyle(BookmarkFolderIconStyle style) noexcept { m_folderIconStyle = style; }

    // Helper for automated tests.
    bool SimulateMiddleClickItem(size_t depth, size_t itemIndex);
    bool SimulateHoverOpenSubmenu(size_t depth, size_t itemIndex);

private:
    friend class BookmarkPopupMenu;

    HWND m_ownerHwnd = nullptr;
    UINT m_dpi = 96;
    IconCache* m_iconCache = nullptr;
    bool m_closeOnMiddleClick = false;
    BookmarkFolderIconStyle m_folderIconStyle = BookmarkFolderIconStyle::NativeOpenFolder;
    BookmarkPopupMenu* m_dragSourceMenu = nullptr;
    BookmarkPopupCallbacks m_callbacks;
    std::vector<std::unique_ptr<BookmarkPopupMenu>> m_menus;
};

void DrawBookmarkFolderIcon(HDC hdc,
                            const RECT& iconRc,
                            BookmarkFolderIconStyle style,
                            IconCache* iconCache,
                            HFONT iconFont,
                            HFONT restoreFont,
                            const ThemePalette& pal,
                            COLORREF bgColor) noexcept;

}  // namespace etab
