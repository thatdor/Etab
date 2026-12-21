#pragma once

#include <windows.h>
#include <unknwn.h>
#include <ole2.h>
#include <UIAutomation.h>
#include <wil/com.h>

#include <functional>
#include <string>

namespace etab {

class BookmarkMenuController;

class IMouseHookHost {
public:
    virtual ~IMouseHookHost() = default;
    virtual HWND GetMainHwnd() const = 0;
    virtual HWND GetActiveViewContainerHwnd() const = 0;
    virtual bool IsAnyViewContainerHwnd(HWND hwnd) const {
        const HWND c = GetActiveViewContainerHwnd();
        return c && (hwnd == c || IsChild(c, hwnd));
    }
    virtual std::wstring GetActiveFolderFileSystemPath() const = 0;
    virtual BookmarkMenuController* GetBookmarkMenuController() = 0;
    virtual bool IsBlankDoubleClickGoUpEnabled() const = 0;
    virtual void OnMouseDownInWindow(HWND /*hwnd*/) {}
    virtual void RequestGoUpFromHook() = 0;
    virtual void RequestGoBackFromHook() = 0;
    virtual void RequestGoForwardFromHook() = 0;
    virtual void RequestOpenBackgroundFolderFromHook(const std::wstring& path) = 0;
    virtual void RequestOpenBackgroundItemFromHook(const std::wstring& itemName,
                                                   const std::wstring& fallbackPath) {
        (void)itemName;
        if (!fallbackPath.empty()) {
            RequestOpenBackgroundFolderFromHook(fallbackPath);
        }
    }
};

class MouseHookManager {
public:
    MouseHookManager() = default;
    ~MouseHookManager();

    MouseHookManager(const MouseHookManager&) = delete;
    MouseHookManager& operator=(const MouseHookManager&) = delete;

    bool Install(IMouseHookHost* host);
    void Uninstall();

    // Exposed for automated UIA blank-hit testing.
    bool IsPointOnBlankFileView(POINT screenPt);
    std::wstring TryGetFolderPathAtPoint(POINT screenPt);
    std::wstring TryGetListItemNameAtPoint(POINT screenPt);

private:
    bool EnsureUiaInitialized();
    bool IsFileListWindow(HWND hwnd) const;
    bool IsMainWindowDescendant(HWND hwnd) const;
    LRESULT OnMouseEvent(int nCode, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK MouseProc(int nCode, WPARAM wParam, LPARAM lParam);

    static MouseHookManager* s_instance;
    IMouseHookHost* m_host = nullptr;
    HHOOK m_hook = nullptr;
    wil::com_ptr<IUIAutomation> m_uia;

    ULONGLONG m_lastClickTime = 0;
    POINT m_lastClickPt{};
    HWND m_lastClickHwnd = nullptr;
    bool m_hasPendingClick = false;

    std::wstring m_midDownItemName;
    POINT m_midDownPt{};
    HWND m_midDownHwnd = nullptr;
};

}  // namespace etab
