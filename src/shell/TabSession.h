#pragma once

#include "shell/ExplorerSite.h"
#include "shell/PidlUtils.h"

#include <windows.h>
#include <shobjidl.h>
#include <wil/com.h>
#include <wil/resource.h>

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace etab {

struct TabHistoryItem {
    UniquePidl pidl;
    std::wstring title;
    std::wstring path;
};

struct ViewItemEntry {
    std::wstring displayName;
    std::wstring parsingName;
    std::wstring fullPath;
    UniquePidl absolutePidl;
    bool isFolder = false;
};

class TabSession final : public IExplorerSiteHost {
public:
    using StateChangedCallback = std::function<void(TabSession&)>;

    TabSession(uint64_t id,
               PCIDLIST_ABSOLUTE initialPidl,
               bool showStatusBar,
               StateChangedCallback onStateChanged);
    ~TabSession() override;

    TabSession(const TabSession&) = delete;
    TabSession& operator=(const TabSession&) = delete;

    bool EnsureInitialized(HWND parentHwnd, const RECT& bounds);
    void Hibernate();
    void Destroy();

    void SetBounds(const RECT& bounds);
    void SetVisible(bool visible);

    bool NavigateToPidl(PCIDLIST_ABSOLUTE pidl);
    bool NavigateToPath(std::wstring_view path);
    bool NavigateAndSelectFile(std::wstring_view filePath);
    bool SelectFileInCurrentView(std::wstring_view filePath, bool beginEdit = false);
    bool GoBack();
    bool GoForward();
    bool GoUp();
    bool Refresh();
    void FocusView();
    bool TranslateAccelerator(MSG* pMsg);

    bool CanGoBack() const noexcept;
    bool CanGoForward() const noexcept;
    const std::vector<TabHistoryItem>& History() const noexcept { return m_history; }
    int HistoryIndex() const noexcept { return m_historyIndex; }
    bool NavigateToHistoryIndex(size_t index);

    bool CanCreateNewFolder() const;
    bool CreateNewFolder(std::wstring* outCreatedPath = nullptr);

    void SetPinned(bool pinned) noexcept { m_pinned = pinned; }
    bool IsPinned() const noexcept { return m_pinned; }
    void Touch() noexcept { m_lastAccessTick = GetTickCount64(); }
    ULONGLONG LastAccessTick() const noexcept { return m_lastAccessTick; }

    uint64_t Id() const noexcept { return m_id; }
    bool IsInitialized() const noexcept { return m_initialized; }
    bool IsVisible() const noexcept { return m_visible; }
    bool HasCompletedNavigation() const noexcept { return m_navCompleteCount > 0; }
    uint32_t NavigationCompleteCount() const noexcept { return m_navCompleteCount; }
    HWND ContainerHwnd() const noexcept { return m_containerHwnd; }

    PCIDLIST_ABSOLUTE CurrentPidl() const noexcept { return m_currentPidl.get(); }
    std::wstring CurrentFileSystemPath() const;
    std::wstring SelectedItemName() const;
    std::vector<std::wstring> SelectedItemPaths() const;
    std::vector<ViewItemEntry> EnumerateCurrentViewItems(size_t maxItems = 10000) const;
    bool SelectItemByAbsolutePidl(PCIDLIST_ABSOLUTE absPidl, bool focusView = false);
    bool IsFileViewFocused() const;
    const std::wstring& Title() const noexcept { return m_title; }
    const std::wstring& AddressPath() const noexcept { return m_addressPath; }
    HICON Icon() const noexcept { return m_icon.get(); }
    const ExplorerSite* Site() const noexcept { return m_site.get(); }

    // IExplorerSiteHost
    void OnNavigationPending(PCIDLIST_ABSOLUTE pidl) override;
    void OnViewCreated(IShellView* view) override;
    void OnNavigationComplete(PCIDLIST_ABSOLUTE pidl) override;
    void OnNavigationFailed(PCIDLIST_ABSOLUTE pidl) override;
    bool IsStatusBarVisible() const override { return m_showStatusBar; }

private:
    static constexpr UINT_PTR kPendingSelectTimerId = 1;

    enum class PendingHistoryOp {
        Normal,
        Back,
        Forward,
        Jump,
    };

    void TryApplyPendingSelection();
    void ClearPendingSelection();
    void RefreshMetadataFromPidl(PCIDLIST_ABSOLUTE pidl);
    bool NavigateToHistoryIndexWithOp(size_t index, PendingHistoryOp op);
    static void EnsureContainerClassRegistered(HINSTANCE hInst);
    static LRESULT CALLBACK ContainerWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    uint64_t m_id = 0;
    UniquePidl m_currentPidl;
    std::wstring m_title;
    std::wstring m_addressPath;
    wil::unique_hicon m_icon;
    bool m_showStatusBar = true;
    bool m_pinned = false;
    ULONGLONG m_lastAccessTick = 0;
    StateChangedCallback m_onStateChanged;

    HWND m_containerHwnd = nullptr;
    wil::com_ptr<IExplorerBrowser> m_browser;
    wil::com_ptr<ExplorerSite> m_site;
    DWORD m_adviseCookie = 0;

    bool m_initialized = false;
    bool m_visible = false;
    uint32_t m_navCompleteCount = 0;
    std::wstring m_pendingSelectFilePath;
    int m_pendingSelectRetries = 0;
    bool m_pendingSelectEdit = false;

    std::vector<TabHistoryItem> m_history;
    int m_historyIndex = -1;
    PendingHistoryOp m_pendingHistoryOp = PendingHistoryOp::Normal;
    int m_pendingHistoryTarget = -1;
};

}  // namespace etab
