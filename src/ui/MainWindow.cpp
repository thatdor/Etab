#include "ui/MainWindow.h"

#include "integration/ExplorerIntegration.h"
#include "resource.h"
#include "ui/SettingsDialog.h"

#include <dwmapi.h>
#include <nlohmann/json.hpp>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cwctype>

namespace etab {
namespace {

constexpr wchar_t kMainWindowClassName[] = L"EtabMainWindow";
constexpr UINT_PTR kSessionSaveTimerId = 1001;
constexpr UINT kSessionSaveDebounceMs = 800;

constexpr UINT kTabCmdPin = 1;
constexpr UINT kTabCmdCopyPath = 2;
constexpr UINT kTabCmdCloseOthers = 3;
constexpr UINT kTabCmdCloseRight = 4;
constexpr UINT kTabCmdReopenClosed = 5;
constexpr UINT kTabCmdClose = 6;

bool IsCtrlDown() {
    return (GetKeyState(VK_CONTROL) & 0x8000) != 0;
}

bool IsShiftDown() {
    return (GetKeyState(VK_SHIFT) & 0x8000) != 0;
}

bool IsAltDown() {
    return (GetKeyState(VK_MENU) & 0x8000) != 0;
}

std::string WideToUtf8Str(const std::wstring& wide) {
    if (wide.empty()) {
        return {};
    }
    int len = WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) {
        return {};
    }
    std::string utf8(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), utf8.data(), len, nullptr, nullptr);
    return utf8;
}

std::wstring Utf8ToWideStr(const std::string& utf8) {
    if (utf8.empty()) {
        return {};
    }
    int len = MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (len <= 0) {
        return {};
    }
    std::wstring wide(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), len);
    return wide;
}

std::wstring ToLowerTrimmed(std::wstring_view sv) {
    while (!sv.empty() && (sv.front() == L' ' || sv.front() == L'\t')) sv.remove_prefix(1);
    while (!sv.empty() && (sv.back() == L' ' || sv.back() == L'\t')) sv.remove_suffix(1);
    std::wstring s(sv);
    for (auto& ch : s) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    return s;
}

std::wstring NormalizePathKey(std::wstring_view sv) {
    std::wstring s(sv);
    for (auto& ch : s) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    while (s.size() > 3 && s.back() == L'\\') {
        s.pop_back();
    }
    return s;
}

std::wstring EscapeMenuLabel(const std::wstring& text) {
    std::wstring out;
    out.reserve(text.size() + 4);
    for (wchar_t ch : text) {
        if (ch == L'&') {
            out.push_back(L'&');
        }
        out.push_back(ch);
    }
    return out;
}

bool CopyTextToClipboard(HWND owner, const std::wstring& text) {
    if (text.empty()) {
        return false;
    }
    bool opened = false;
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (OpenClipboard(owner)) {
            opened = true;
            break;
        }
        Sleep(10);
    }
    if (!opened) {
        return false;
    }

    EmptyClipboard();
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    bool ok = false;
    if (hMem) {
        void* ptr = GlobalLock(hMem);
        if (ptr) {
            memcpy(ptr, text.c_str(), bytes);
            GlobalUnlock(hMem);
            ok = (SetClipboardData(CF_UNICODETEXT, hMem) != nullptr);
            if (!ok) {
                GlobalFree(hMem);
            }
        } else {
            GlobalFree(hMem);
        }
    }
    CloseClipboard();
    return ok;
}

}  // namespace

MainWindow::MainWindow(AppConfig config, std::filesystem::path dataDir)
    : m_config(std::move(config)), m_dataDir(std::move(dataDir)) {
    if (!m_dataDir.empty()) {
        m_configPath = m_dataDir / L"config.json";
        m_sessionPath = m_dataDir / L"session.json";
        m_bookmarksPath = m_dataDir / L"bookmarks.json";
    }
}

MainWindow::~MainWindow() {
    Destroy();
}

void MainWindow::EnsureClassRegistered(HINSTANCE hInst) {
    static bool s_registered = false;
    if (s_registered) {
        return;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = &MainWindow::WndProc;
    wc.hInstance = hInst;
    wc.hIcon = static_cast<HICON>(LoadImageW(
        hInst,
        MAKEINTRESOURCEW(IDI_ETAB_APP),
        IMAGE_ICON,
        GetSystemMetrics(SM_CXICON),
        GetSystemMetrics(SM_CYICON),
        LR_DEFAULTCOLOR | LR_SHARED));
    if (!wc.hIcon) {
        wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    }
    wc.hIconSm = static_cast<HICON>(LoadImageW(
        hInst,
        MAKEINTRESOURCEW(IDI_ETAB_APP),
        IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON),
        GetSystemMetrics(SM_CYSMICON),
        LR_DEFAULTCOLOR | LR_SHARED));
    if (!wc.hIconSm) {
        wc.hIconSm = LoadIconW(nullptr, IDI_APPLICATION);
    }
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = kMainWindowClassName;
    if (RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
        s_registered = true;
    }
}

LRESULT CALLBACK MainWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        auto* self = static_cast<MainWindow*>(cs->lpCreateParams);
        self->m_hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }

    auto* self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) {
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    LRESULT res = self->HandleMessage(msg, wParam, lParam);
    if (msg == WM_NCDESTROY) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        self->m_hwnd = nullptr;
    }
    return res;
}

bool MainWindow::Create(int nCmdShow, bool enableSingleInstancePipe) {
    if (m_hwnd) {
        return true;
    }

    const HINSTANCE hInst = GetModuleHandleW(nullptr);
    EnsureClassRegistered(hInst);

    HWND hwnd = CreateWindowExW(
        WS_EX_APPWINDOW,
        kMainWindowClassName,
        L"Etab",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        m_config.window_width,
        m_config.window_height,
        nullptr,
        nullptr,
        hInst,
        this);
    if (!hwnd) {
        return false;
    }

    m_dpi = GetDpiForWindow(m_hwnd);
    if (m_dpi == 0) {
        m_dpi = 96;
    }
    UpdateWindowIcons();

    const MARGINS margins{0, 0, 1, 0};
    DwmExtendFrameIntoClientArea(m_hwnd, &margins);

    if (m_bookmarksPath.empty() || !m_bookmarks.Load(m_bookmarksPath)) {
        m_bookmarks.PopulateDefaults();
    }

    m_tabStrip.Create(
        m_hwnd,
        m_dpi,
        TabStripCallbacks{
            .onSelectTab = [this](size_t idx) { SwitchToTab(idx); },
            .onCloseTab = [this](size_t idx) { CloseTab(idx); },
            .onNewTab = [this]() { OpenNewTab(nullptr, true); },
            .onReorderTab = [this](size_t from, size_t to) { ReorderTab(from, to); },
            .onTabDragMove = [this](size_t /*tabIndex*/, POINT screenPt) {
                m_bookmarkBar.UpdateExternalDropFeedback(screenPt);
            },
            .onTabDragEnd = [this](size_t tabIndex, POINT screenPt) {
                if (const auto* t = TabAt(tabIndex)) {
                    m_bookmarkBar.CommitExternalBookmarkDrop(t->Title(), t->AddressPath(), screenPt);
                } else {
                    m_bookmarkBar.ClearExternalDropFeedback();
                }
            },
            .onTabDragCancel = [this]() {
                m_bookmarkBar.ClearExternalDropFeedback();
            },
            .onTabContextMenu = [this](size_t idx, POINT pt) { ShowTabContextMenu(idx, pt); },
            .onMinimize = [this]() { ShowWindow(m_hwnd, SW_MINIMIZE); },
            .onMaximizeRestore = [this]() {
                ShowWindow(m_hwnd, IsZoomed(m_hwnd) ? SW_RESTORE : SW_MAXIMIZE);
            },
            .onCloseWindow = [this]() { PostMessageW(m_hwnd, WM_CLOSE, 0, 0); },
        });
    m_tabStrip.SetMaximized(IsZoomed(m_hwnd) != FALSE);

    m_navBar.Create(
        m_hwnd,
        m_dpi,
        NavBarCallbacks{
            .onBack = [this]() {
                if (auto* t = ActiveTab()) t->GoBack();
            },
            .onForward = [this]() {
                if (auto* t = ActiveTab()) t->GoForward();
            },
            .onShowRecentLocations = [this](POINT screenPt) { ShowRecentLocationsMenu(screenPt); },
            .onUp = [this]() {
                if (auto* t = ActiveTab()) t->GoUp();
            },
            .onRefresh = [this]() {
                if (auto* t = ActiveTab()) t->Refresh();
            },
            .onNewFolder = [this]() { CreateNewFolderInActiveTab(); },
            .onToggleBookmark = [this]() { ToggleCurrentFolderBookmark(); },
            .onOpenMenu = [this](POINT screenPt) { ShowSettingsMenu(screenPt); },
            .onNavigatePath = [this](std::wstring_view path) {
                if (TryHandleAddressCommand(path)) {
                    return;
                }
                if (auto* t = ActiveTab()) {
                    if (t->NavigateToPath(path)) {
                        t->FocusView();
                    }
                }
            },
            .onEscapeAddressBar = [this]() {
                if (auto* t = ActiveTab()) {
                    t->FocusView();
                }
            },
        });

    m_bookmarkBar.Create(
        m_hwnd,
        m_dpi,
        &m_bookmarks,
        &m_iconCache,
        &m_bookmarkMenu,
        m_config.bookmark_max_width_dip,
        m_config.bookmark_clip_mode,
        m_config.close_menu_on_middle_click,
        BookmarkBarCallbacks{
            .onOpenCurrentTab = [this](const std::wstring& path) {
                if (auto* t = ActiveTab()) {
                    if (t->NavigateToPath(path)) {
                        t->FocusView();
                    }
                }
            },
            .onOpenNewTabBackground = [this](const std::wstring& path) {
                OpenNewTabPath(path, false);
            },
            .getCurrentFolderInfo = [this]() -> std::pair<std::wstring, std::wstring> {
                if (auto* t = ActiveTab()) {
                    return {t->Title(), t->AddressPath()};
                }
                return {};
            },
            .onHideBookmarkBar = [this]() { ToggleBookmarkBar(); },
            .onBookmarksChanged = [this]() {
                SaveBookmarksNow();
                SyncUiWithActiveTab();
            },
        });
    m_bookmarkBar.SetVisible(m_config.show_bookmark_bar);

    m_mouseHook.Install(this);
    if (m_config.intercept_win_e) {
        m_winEHook.Install(m_hwnd, WM_APP_WIN_E);
    }
    m_ipcServer.Start(
        m_hwnd,
        WM_APP_IPC_DISPATCH,
        enableSingleInstancePipe,
        [this](const std::string& reqJson) { return HandleIpcJson(reqJson); });

    SetWindowPos(
        m_hwnd,
        nullptr,
        0,
        0,
        0,
        0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);

    LayoutChildren();
    ShowWindow(m_hwnd, nCmdShow);
    UpdateWindow(m_hwnd);
    return true;
}

void MainWindow::Destroy() {
    if (m_hwnd && IsWindow(m_hwnd)) {
        KillTimer(m_hwnd, kSessionSaveTimerId);
        if (m_sessionDirty && !m_sessionPath.empty() && !m_tabs.empty()) {
            SaveSessionNow();
        }
    }

    m_bookmarkMenu.DismissAll();
    m_quickSearch.Hide(false);
    m_ipcServer.Stop();
    m_winEHook.Uninstall();
    m_mouseHook.Uninstall();
    m_bookmarkBar.Destroy();

    for (auto& tab : m_tabs) {
        if (tab) {
            tab->Destroy();
        }
    }
    m_tabs.clear();
    m_activeIndex.reset();

    if (m_hwnd && IsWindow(m_hwnd)) {
        DestroyWindow(m_hwnd);
    }
    m_hwnd = nullptr;
    m_appIconBig.reset();
    m_appIconSmall.reset();
    JoinSessionSaveThread();
    m_iconCache.Shutdown();
}

RECT MainWindow::ComputeViewBounds() const {
    if (!m_hwnd) {
        return {};
    }
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    int topOffset = m_tabStrip.PreferredHeight() + m_navBar.PreferredHeight();
    if (m_config.show_bookmark_bar) {
        topOffset += m_bookmarkBar.PreferredHeight();
    }
    return RECT{
        0,
        std::min<int>(topOffset, rc.bottom),
        std::max<int>(1, rc.right),
        std::max<int>(topOffset + 1, rc.bottom)};
}

RECT MainWindow::ComputeViewBoundsScreen() const {
    RECT rc = ComputeViewBounds();
    if (m_hwnd && IsWindow(m_hwnd)) {
        MapWindowPoints(m_hwnd, HWND_DESKTOP, reinterpret_cast<LPPOINT>(&rc), 2);
    }
    return rc;
}

void MainWindow::LayoutChildren() {
    if (!m_hwnd) {
        return;
    }
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    const int w = std::max<int>(1, rc.right - rc.left);
    const int tabH = m_tabStrip.PreferredHeight();
    const int navH = m_navBar.PreferredHeight();

    m_tabStrip.SetBounds(0, 0, w, tabH);
    m_navBar.SetBounds(0, tabH, w, navH);

    if (m_config.show_bookmark_bar) {
        const int bmH = m_bookmarkBar.PreferredHeight();
        m_bookmarkBar.SetVisible(true);
        m_bookmarkBar.SetBounds(0, tabH + navH, w, bmH);
    } else {
        m_bookmarkBar.SetVisible(false);
    }

    const RECT viewBounds = ComputeViewBounds();
    if (auto* active = ActiveTab(); active && active->IsInitialized()) {
        active->SetBounds(viewBounds);
    }
}

size_t MainWindow::InsertTab(PCIDLIST_ABSOLUTE pidl, bool pinned) {
    UniquePidl initialPidl;
    if (pidl) {
        initialPidl = ClonePidl(pidl);
    } else if (!m_config.default_path.empty()) {
        initialPidl = ParsePathToPidl(m_config.default_path);
    }
    if (!initialPidl) {
        initialPidl = GetKnownFolderPidl(FOLDERID_ComputerFolder);
    }

    const uint64_t tabId = m_nextTabId++;
    auto session = std::make_unique<TabSession>(
        tabId,
        initialPidl.get(),
        m_config.show_status_bar,
        [this, tabId](TabSession&) { OnTabStateChanged(tabId); });
    session->SetPinned(pinned);

    size_t insertPos = m_tabs.size();
    if (pinned) {
        insertPos = 0;
        while (insertPos < m_tabs.size() && m_tabs[insertPos] && m_tabs[insertPos]->IsPinned()) {
            ++insertPos;
        }
    }

    m_tabs.insert(m_tabs.begin() + static_cast<ptrdiff_t>(insertPos), std::move(session));
    if (m_activeIndex.has_value() && insertPos <= *m_activeIndex) {
        ++(*m_activeIndex);
    }
    return insertPos;
}

size_t MainWindow::OpenNewTab(PCIDLIST_ABSOLUTE pidl, bool activate, bool pinned) {
    const size_t insertPos = InsertTab(pidl, pinned);
    if (activate || !m_activeIndex.has_value()) {
        SwitchToTab(insertPos);
    } else {
        RefreshTabStrip();
    }
    ScheduleSessionSave();
    return insertPos;
}

size_t MainWindow::OpenNewTabPath(std::wstring_view path, bool activate, bool pinned) {
    UniquePidl pidl = ParsePathToPidl(path);
    return OpenNewTab(pidl.get(), activate, pinned);
}

size_t MainWindow::OpenNewTabAndSelectFile(std::wstring_view filePath, bool activate) {
    std::wstring cleanPath(filePath);
    while (cleanPath.size() > 3 && (cleanPath.back() == L'\\' || cleanPath.back() == L'/')) {
        cleanPath.pop_back();
    }
    if (cleanPath.empty()) {
        return OpenNewTab(nullptr, activate);
    }

    std::filesystem::path p(cleanPath);
    std::filesystem::path parent = p.parent_path();
    if (parent.empty() || p.filename().empty() ||
        NormalizePathKey(parent.wstring()) == NormalizePathKey(cleanPath)) {
        return OpenNewTabPath(cleanPath, activate);
    }

    UniquePidl parentPidl = ParsePathToPidl(parent.wstring());
    const size_t insertPos = InsertTab(parentPidl.get(), false);
    if (insertPos < m_tabs.size() && m_tabs[insertPos]) {
        m_tabs[insertPos]->NavigateAndSelectFile(cleanPath);
    }
    if (activate || !m_activeIndex.has_value()) {
        SwitchToTab(insertPos);
    } else {
        RefreshTabStrip();
    }
    ScheduleSessionSave();
    return insertPos;
}

bool MainWindow::SwitchToTab(size_t index) {
    if (index >= m_tabs.size()) {
        return false;
    }

    m_quickSearch.Hide(false);

    if (m_activeIndex.has_value() && *m_activeIndex != index && *m_activeIndex < m_tabs.size()) {
        if (auto* prev = m_tabs[*m_activeIndex].get()) {
            prev->SetVisible(false);
        }
    }

    m_activeIndex = index;
    TabSession* target = m_tabs[index].get();
    if (!target) {
        return false;
    }

    const RECT viewBounds = ComputeViewBounds();
    if (!target->IsInitialized()) {
        target->EnsureInitialized(m_hwnd, viewBounds);
    } else {
        target->SetBounds(viewBounds);
    }
    target->Touch();
    target->SetVisible(true);
    target->FocusView();

    EnforceMaxLiveTabs();
    SyncUiWithActiveTab();
    ScheduleSessionSave();
    return true;
}

bool MainWindow::CloseTab(size_t index) {
    if (index >= m_tabs.size()) {
        return false;
    }

    m_quickSearch.Hide(false);

    auto& victim = m_tabs[index];
    if (victim) {
        if (victim->CurrentPidl() && m_config.closed_tab_history_limit > 0) {
            if (static_cast<int>(m_closedTabs.size()) >= m_config.closed_tab_history_limit) {
                m_closedTabs.pop_front();
            }
            m_closedTabs.push_back(ClonePidl(victim->CurrentPidl()));
        }
        victim->Destroy();
    }

    m_tabs.erase(m_tabs.begin() + static_cast<ptrdiff_t>(index));

    if (m_tabs.empty()) {
        m_activeIndex.reset();
        SaveSessionNow();
        if (m_hwnd && IsWindow(m_hwnd)) {
            DestroyWindow(m_hwnd);
        }
        return true;
    }

    if (m_activeIndex.has_value()) {
        size_t nextIdx = *m_activeIndex;
        if (index < *m_activeIndex) {
            nextIdx = *m_activeIndex - 1;
        } else if (index == *m_activeIndex) {
            nextIdx = std::min(index, m_tabs.size() - 1);
            m_activeIndex.reset();
        }
        SwitchToTab(nextIdx);
    } else {
        SwitchToTab(0);
    }

    ScheduleSessionSave();
    return true;
}

bool MainWindow::ReopenClosedTab() {
    if (m_closedTabs.empty()) {
        return false;
    }
    UniquePidl pidl = std::move(m_closedTabs.back());
    m_closedTabs.pop_back();
    OpenNewTab(pidl.get(), true);
    return true;
}

bool MainWindow::ReorderTab(size_t fromIndex, size_t toIndex) {
    if (fromIndex >= m_tabs.size() || toIndex >= m_tabs.size() || fromIndex == toIndex) {
        return false;
    }
    if (m_tabs[fromIndex]->IsPinned() != m_tabs[toIndex]->IsPinned()) {
        return false;
    }

    auto moved = std::move(m_tabs[fromIndex]);
    m_tabs.erase(m_tabs.begin() + static_cast<ptrdiff_t>(fromIndex));
    m_tabs.insert(m_tabs.begin() + static_cast<ptrdiff_t>(toIndex), std::move(moved));

    if (m_activeIndex.has_value()) {
        if (*m_activeIndex == fromIndex) {
            m_activeIndex = toIndex;
        } else if (fromIndex < *m_activeIndex && *m_activeIndex <= toIndex) {
            --(*m_activeIndex);
        } else if (toIndex <= *m_activeIndex && *m_activeIndex < fromIndex) {
            ++(*m_activeIndex);
        }
    }

    RefreshTabStrip();
    ScheduleSessionSave();
    return true;
}

bool MainWindow::TogglePinTab(size_t index) {
    if (index >= m_tabs.size() || !m_tabs[index]) {
        return false;
    }
    const bool newPinned = !m_tabs[index]->IsPinned();
    m_tabs[index]->SetPinned(newPinned);

    size_t targetIndex = 0;
    if (newPinned) {
        for (size_t i = 0; i < m_tabs.size(); ++i) {
            if (i != index && m_tabs[i] && m_tabs[i]->IsPinned()) {
                ++targetIndex;
            }
        }
    } else {
        for (size_t i = 0; i < m_tabs.size(); ++i) {
            if (i != index && m_tabs[i] && m_tabs[i]->IsPinned()) {
                ++targetIndex;
            }
        }
    }

    auto moved = std::move(m_tabs[index]);
    m_tabs.erase(m_tabs.begin() + static_cast<ptrdiff_t>(index));
    targetIndex = std::min(targetIndex, m_tabs.size());
    m_tabs.insert(m_tabs.begin() + static_cast<ptrdiff_t>(targetIndex), std::move(moved));

    if (m_activeIndex.has_value()) {
        if (*m_activeIndex == index) {
            m_activeIndex = targetIndex;
        } else if (index < *m_activeIndex && *m_activeIndex <= targetIndex) {
            --(*m_activeIndex);
        } else if (targetIndex <= *m_activeIndex && *m_activeIndex < index) {
            ++(*m_activeIndex);
        }
    }

    RefreshTabStrip();
    ScheduleSessionSave();
    return true;
}

void MainWindow::CloseOtherTabs(size_t keepIndex) {
    if (keepIndex >= m_tabs.size()) {
        return;
    }
    const uint64_t keepId = m_tabs[keepIndex]->Id();

    for (size_t i = m_tabs.size(); i-- > 0;) {
        if (i == keepIndex) continue;
        if (m_tabs[i] && !m_tabs[i]->IsPinned()) {
            if (m_tabs[i]->CurrentPidl() && m_config.closed_tab_history_limit > 0) {
                if (static_cast<int>(m_closedTabs.size()) >= m_config.closed_tab_history_limit) {
                    m_closedTabs.pop_front();
                }
                m_closedTabs.push_back(ClonePidl(m_tabs[i]->CurrentPidl()));
            }
            m_tabs[i]->Destroy();
            m_tabs.erase(m_tabs.begin() + static_cast<ptrdiff_t>(i));
        }
    }

    for (size_t i = 0; i < m_tabs.size(); ++i) {
        if (m_tabs[i] && m_tabs[i]->Id() == keepId) {
            m_activeIndex.reset();
            SwitchToTab(i);
            break;
        }
    }
    ScheduleSessionSave();
}

void MainWindow::CloseTabsToRight(size_t index) {
    if (index >= m_tabs.size()) {
        return;
    }
    const uint64_t activeId = (ActiveTab()) ? ActiveTab()->Id() : 0;

    for (size_t i = m_tabs.size(); i-- > index + 1;) {
        if (m_tabs[i] && !m_tabs[i]->IsPinned()) {
            if (m_tabs[i]->CurrentPidl() && m_config.closed_tab_history_limit > 0) {
                if (static_cast<int>(m_closedTabs.size()) >= m_config.closed_tab_history_limit) {
                    m_closedTabs.pop_front();
                }
                m_closedTabs.push_back(ClonePidl(m_tabs[i]->CurrentPidl()));
            }
            m_tabs[i]->Destroy();
            m_tabs.erase(m_tabs.begin() + static_cast<ptrdiff_t>(i));
        }
    }

    bool foundActive = false;
    for (size_t i = 0; i < m_tabs.size(); ++i) {
        if (m_tabs[i] && m_tabs[i]->Id() == activeId) {
            m_activeIndex = i;
            foundActive = true;
            break;
        }
    }
    if (!foundActive && !m_tabs.empty()) {
        m_activeIndex.reset();
        SwitchToTab(std::min(index, m_tabs.size() - 1));
    } else {
        RefreshTabStrip();
    }
    ScheduleSessionSave();
}

bool MainWindow::CopyTabPath(size_t index) const {
    const TabSession* tab = TabAt(index);
    if (!tab || tab->AddressPath().empty()) {
        return false;
    }
    return CopyTextToClipboard(m_hwnd, tab->AddressPath());
}

bool MainWindow::CopySelectedPathsOrCurrentFolder() const {
    const TabSession* active = ActiveTab();
    if (!active) {
        return false;
    }

    const std::vector<std::wstring> selected = active->SelectedItemPaths();
    if (!selected.empty()) {
        std::wstring joined;
        for (size_t i = 0; i < selected.size(); ++i) {
            if (i > 0) {
                joined += L"\r\n";
            }
            joined += selected[i];
        }
        return CopyTextToClipboard(m_hwnd, joined);
    }

    if (!active->AddressPath().empty()) {
        return CopyTextToClipboard(m_hwnd, active->AddressPath());
    }
    return false;
}

void MainWindow::ToggleBookmarkBar() {
    m_config.show_bookmark_bar = !m_config.show_bookmark_bar;
    LayoutChildren();
    if (!m_configPath.empty()) {
        SaveAppConfigAtomic(m_configPath, m_config);
    }
}

void MainWindow::ToggleCurrentFolderBookmark() {
    TabSession* active = ActiveTab();
    if (!active || active->AddressPath().empty()) {
        return;
    }
    const std::wstring& path = active->AddressPath();
    if (m_bookmarks.ContainsPath(path)) {
        m_bookmarks.RemoveByPath(path);
    } else {
        const std::wstring title = active->Title().empty() ? path : active->Title();
        m_bookmarks.AddBookmark("", -1, title, path);
    }
    m_bookmarkBar.Refresh();
    SaveBookmarksNow();
    SyncUiWithActiveTab();
}

bool MainWindow::CreateNewFolderInActiveTab(std::wstring* outCreatedPath) {
    TabSession* active = ActiveTab();
    if (!active) {
        return false;
    }
    return active->CreateNewFolder(outCreatedPath);
}

void MainWindow::RecordRecentLocation(const std::wstring& title, const std::wstring& path) {
    if (path.empty()) {
        return;
    }
    const std::wstring key = NormalizePathKey(path);
    for (auto it = m_recentLocations.begin(); it != m_recentLocations.end(); ++it) {
        if (NormalizePathKey(it->path) == key) {
            m_recentLocations.erase(it);
            break;
        }
    }
    m_recentLocations.push_front(RecentLocation{
        .title = title.empty() ? path : title,
        .path = path,
    });
    constexpr size_t kMaxRecentLocations = 15;
    while (m_recentLocations.size() > kMaxRecentLocations) {
        m_recentLocations.pop_back();
    }
}

void MainWindow::ShowRecentLocationsMenu(POINT screenPt) {
    TabSession* active = ActiveTab();
    if (!active) {
        return;
    }

    const auto& hist = active->History();
    HMENU menu = CreatePopupMenu();
    if (!menu) {
        return;
    }

    constexpr UINT kHistCmdBase = 1000;
    constexpr UINT kRecentCmdBase = 2000;

    if (!hist.empty()) {
        for (size_t idx = hist.size(); idx-- > 0;) {
            const auto& item = hist[idx];
            const std::wstring baseTitle = item.title.empty() ? item.path : item.title;
            size_t dupCount = 0;
            for (const auto& other : hist) {
                const std::wstring otherTitle = other.title.empty() ? other.path : other.title;
                if (_wcsicmp(baseTitle.c_str(), otherTitle.c_str()) == 0) {
                    ++dupCount;
                }
            }
            std::wstring label = (dupCount > 1 && !item.path.empty())
                                     ? (baseTitle + L" (" + item.path + L")")
                                     : baseTitle;
            AppendMenuW(menu, MF_STRING, kHistCmdBase + static_cast<UINT>(idx), EscapeMenuLabel(label).c_str());
        }
        const int curIdx = active->HistoryIndex();
        if (curIdx >= 0 && static_cast<size_t>(curIdx) < hist.size()) {
            CheckMenuRadioItem(
                menu,
                kHistCmdBase,
                kHistCmdBase + static_cast<UINT>(hist.size()) - 1,
                kHistCmdBase + static_cast<UINT>(curIdx),
                MF_BYCOMMAND);
        }
    }

    std::vector<std::wstring> extraPaths;
    for (const auto& recent : m_recentLocations) {
        const std::wstring rKey = NormalizePathKey(recent.path);
        bool inHist = false;
        for (const auto& h : hist) {
            if (!h.path.empty() && NormalizePathKey(h.path) == rKey) {
                inHist = true;
                break;
            }
        }
        if (inHist) {
            continue;
        }
        if (extraPaths.empty()) {
            if (!hist.empty()) {
                AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            }
            AppendMenuW(menu, MF_STRING | MF_GRAYED | MF_DISABLED, 0, L"最近访问的其他位置");
        }
        const UINT cmdId = kRecentCmdBase + static_cast<UINT>(extraPaths.size());
        extraPaths.push_back(recent.path);
        std::wstring label = recent.title.empty() ? recent.path : recent.title;
        if (!recent.path.empty() && _wcsicmp(label.c_str(), recent.path.c_str()) != 0) {
            label += L" (" + recent.path + L")";
        }
        AppendMenuW(menu, MF_STRING, cmdId, EscapeMenuLabel(label).c_str());
        if (extraPaths.size() >= 10) {
            break;
        }
    }

    if (GetMenuItemCount(menu) == 0) {
        DestroyMenu(menu);
        return;
    }

    const UINT cmd = TrackPopupMenu(
        menu,
        TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTBUTTON,
        screenPt.x,
        screenPt.y,
        0,
        m_hwnd,
        nullptr);
    DestroyMenu(menu);

    if (cmd >= kHistCmdBase && cmd < kHistCmdBase + static_cast<UINT>(hist.size())) {
        const size_t targetIdx = static_cast<size_t>(cmd - kHistCmdBase);
        if (active->NavigateToHistoryIndex(targetIdx)) {
            active->FocusView();
        }
    } else if (cmd >= kRecentCmdBase && cmd < kRecentCmdBase + static_cast<UINT>(extraPaths.size())) {
        const std::wstring& targetPath = extraPaths[cmd - kRecentCmdBase];
        if (active->NavigateToPath(targetPath)) {
            active->FocusView();
        }
    }
}

void MainWindow::EnforceMaxLiveTabs() {
    if (m_config.max_live_tabs <= 0) {
        return;
    }
    const size_t limit = static_cast<size_t>(m_config.max_live_tabs);

    std::vector<size_t> candidates;
    size_t liveCount = 0;
    for (size_t i = 0; i < m_tabs.size(); ++i) {
        const auto* t = m_tabs[i].get();
        if (!t || !t->IsInitialized()) continue;
        ++liveCount;
        if (!m_activeIndex.has_value() || i != *m_activeIndex) {
            if (!t->IsPinned()) {
                candidates.push_back(i);
            }
        }
    }

    if (liveCount <= limit || candidates.empty()) {
        return;
    }

    std::sort(candidates.begin(), candidates.end(), [&](size_t a, size_t b) {
        return m_tabs[a]->LastAccessTick() < m_tabs[b]->LastAccessTick();
    });

    size_t toHibernate = liveCount - limit;
    for (size_t idx : candidates) {
        if (toHibernate == 0) break;
        if (m_tabs[idx] && m_tabs[idx]->IsInitialized()) {
            m_tabs[idx]->Hibernate();
            --toHibernate;
        }
    }
}

bool MainWindow::TryHandleAddressCommand(std::wstring_view input) {
    const std::wstring cmd = ToLowerTrimmed(input);
    if (cmd != L"cmd" && cmd != L"powershell" && cmd != L"pwsh" && cmd != L"wt") {
        return false;
    }
    std::wstring cwd = GetActiveFolderFileSystemPath();
    const wchar_t* dirPtr = cwd.empty() ? nullptr : cwd.c_str();
    const wchar_t* exe = L"cmd.exe";
    if (cmd == L"powershell") exe = L"powershell.exe";
    else if (cmd == L"pwsh") exe = L"pwsh.exe";
    else if (cmd == L"wt") exe = L"wt.exe";

    ShellExecuteW(m_hwnd, L"open", exe, nullptr, dirPtr, SW_SHOWNORMAL);
    if (auto* t = ActiveTab()) {
        m_navBar.SetPath(t->AddressPath());
        t->FocusView();
    }
    return true;
}

void MainWindow::ShowTabContextMenu(size_t index, POINT screenPt) {
    TabSession* tab = TabAt(index);
    if (!tab) {
        return;
    }
    HMENU menu = CreatePopupMenu();
    if (!menu) {
        return;
    }
    AppendMenuW(menu, MF_STRING, kTabCmdPin, tab->IsPinned() ? L"取消锁定标签" : L"锁定标签");
    AppendMenuW(menu, MF_STRING, kTabCmdCopyPath, L"复制路径");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kTabCmdCloseOthers, L"关闭其他标签");
    AppendMenuW(menu, MF_STRING, kTabCmdCloseRight, L"关闭右侧标签");
    AppendMenuW(
        menu,
        MF_STRING | (m_closedTabs.empty() ? MF_GRAYED : 0),
        kTabCmdReopenClosed,
        L"重新打开已关闭标签");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kTabCmdClose, L"关闭标签");

    const UINT cmd = TrackPopupMenu(
        menu,
        TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
        screenPt.x,
        screenPt.y,
        0,
        m_hwnd,
        nullptr);
    DestroyMenu(menu);

    switch (cmd) {
    case kTabCmdPin:
        TogglePinTab(index);
        break;
    case kTabCmdCopyPath:
        CopyTabPath(index);
        break;
    case kTabCmdCloseOthers:
        CloseOtherTabs(index);
        break;
    case kTabCmdCloseRight:
        CloseTabsToRight(index);
        break;
    case kTabCmdReopenClosed:
        ReopenClosedTab();
        break;
    case kTabCmdClose:
        CloseTab(index);
        break;
    default:
        break;
    }
}

void MainWindow::ShowSettingsMenu(POINT screenPt) {
    enum SettingsCmd : UINT {
        kCfgOpenSettingsPage = 100,
        kCfgBookmarkBar = 101,
        kCfgStatusBar = 102,
        kCfgDblClickGoUp = 103,
        kCfgDblClickTabNew = 104,
        kCfgRestoreSession = 105,
        kCfgTakeoverFolder = 106,
        kCfgInterceptWinE = 107,
        kCfgOpenDataDir = 108,
        kCfgImportOneCommander = 109,
    };

    HMENU menu = CreatePopupMenu();
    if (!menu) {
        return;
    }

    auto flags = [](bool checked) -> UINT {
        return MF_STRING | (checked ? MF_CHECKED : MF_UNCHECKED);
    };

    AppendMenuW(menu, MF_STRING, kCfgOpenSettingsPage, L"设置...");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, flags(m_config.show_bookmark_bar), kCfgBookmarkBar, L"显示书签栏 (Ctrl+Shift+B)");
    AppendMenuW(menu, flags(m_config.show_status_bar), kCfgStatusBar, L"显示底部状态栏 (新标签生效)");
    AppendMenuW(menu, flags(m_config.double_click_blank_go_up), kCfgDblClickGoUp, L"双击空白返回上一级");
    AppendMenuW(menu, flags(m_config.double_click_tabbar_new_tab), kCfgDblClickTabNew, L"双击标签栏空白新建标签");
    AppendMenuW(menu, flags(m_config.restore_last_session), kCfgRestoreSession, L"启动时恢复上次会话");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(
        menu,
        flags(IsDefaultFolderTakeoverEnabled()),
        kCfgTakeoverFolder,
        L"[可选] 接管默认文件夹打开 (仅当前用户 HKCU)");
    AppendMenuW(
        menu,
        flags(m_config.intercept_win_e),
        kCfgInterceptWinE,
        L"[可选] 接管 Win+E 快捷键");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCfgImportOneCommander, L"导入 OneCommander 收藏夹");
    AppendMenuW(menu, MF_STRING, kCfgOpenDataDir, L"打开配置与数据目录");

    const UINT cmd = TrackPopupMenu(
        menu,
        TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTALIGN | TPM_RIGHTBUTTON,
        screenPt.x,
        screenPt.y,
        0,
        m_hwnd,
        nullptr);
    DestroyMenu(menu);

    bool saveConfig = false;
    switch (cmd) {
    case kCfgOpenSettingsPage:
        OpenSettingsPage();
        break;
    case kCfgBookmarkBar:
        ToggleBookmarkBar();
        break;
    case kCfgStatusBar:
        m_config.show_status_bar = !m_config.show_status_bar;
        saveConfig = true;
        break;
    case kCfgDblClickGoUp:
        m_config.double_click_blank_go_up = !m_config.double_click_blank_go_up;
        saveConfig = true;
        break;
    case kCfgDblClickTabNew:
        m_config.double_click_tabbar_new_tab = !m_config.double_click_tabbar_new_tab;
        saveConfig = true;
        break;
    case kCfgRestoreSession:
        m_config.restore_last_session = !m_config.restore_last_session;
        saveConfig = true;
        break;
    case kCfgTakeoverFolder:
        if (IsDefaultFolderTakeoverEnabled()) {
            DisableDefaultFolderTakeover();
        } else {
            wchar_t exeBuf[MAX_PATH]{};
            DWORD len = GetModuleFileNameW(nullptr, exeBuf, MAX_PATH);
            if (len > 0 && len < MAX_PATH) {
                EnableDefaultFolderTakeover(exeBuf);
            }
        }
        break;
    case kCfgInterceptWinE:
        m_config.intercept_win_e = !m_config.intercept_win_e;
        if (m_config.intercept_win_e) {
            m_winEHook.Install(m_hwnd, WM_APP_WIN_E);
        } else {
            m_winEHook.Uninstall();
        }
        saveConfig = true;
        break;
    case kCfgImportOneCommander:
        ImportOneCommanderBookmarks();
        break;
    case kCfgOpenDataDir:
        if (!m_dataDir.empty()) {
            OpenNewTabPath(m_dataDir.wstring(), true);
        }
        break;
    default:
        break;
    }

    if (saveConfig && !m_configPath.empty()) {
        SaveAppConfigAtomic(m_configPath, m_config);
    }
}

void MainWindow::OpenSettingsPage() {
    auto res = ShowSettingsDialog(m_hwnd, m_config, IsDefaultFolderTakeoverEnabled());
    if (!res) {
        return;
    }

    const bool winEChanged = (res->config.intercept_win_e != m_config.intercept_win_e);
    m_config = std::move(res->config);

    m_bookmarkBar.SetMaxButtonWidthDip(m_config.bookmark_max_width_dip);
    m_bookmarkBar.SetClipMode(m_config.bookmark_clip_mode);
    m_bookmarkBar.SetCloseMenuOnMiddleClick(m_config.close_menu_on_middle_click);
    LayoutChildren();
    m_bookmarkBar.Refresh();

    if (winEChanged) {
        if (m_config.intercept_win_e) {
            m_winEHook.Install(m_hwnd, WM_APP_WIN_E);
        } else {
            m_winEHook.Uninstall();
        }
    }

    const bool curTakeover = IsDefaultFolderTakeoverEnabled();
    if (res->folderTakeoverEnabled != curTakeover) {
        if (res->folderTakeoverEnabled) {
            wchar_t exeBuf[MAX_PATH]{};
            DWORD len = GetModuleFileNameW(nullptr, exeBuf, MAX_PATH);
            if (len > 0 && len < MAX_PATH) {
                EnableDefaultFolderTakeover(exeBuf);
            }
        } else {
            DisableDefaultFolderTakeover();
        }
    }

    if (!m_configPath.empty()) {
        SaveAppConfigAtomic(m_configPath, m_config);
    }
}

void MainWindow::ImportOneCommanderBookmarks() {
    const std::filesystem::path ocPath = BookmarkModel::DefaultOneCommanderFavoritesPath();
    std::error_code ec;
    if (ocPath.empty() || !std::filesystem::exists(ocPath, ec)) {
        MessageBoxW(
            m_hwnd,
            L"未在本机找到 OneCommander 收藏夹文件 (%LOCALAPPDATA%\\OneCommander\\Settings\\Favorites.json)。",
            L"导入 OneCommander 收藏夹",
            MB_OK | MB_ICONINFORMATION);
        return;
    }

    const size_t imported = m_bookmarks.ImportFromOneCommander(ocPath, false);
    if (imported > 0) {
        SaveBookmarksNow();
        m_bookmarkBar.Refresh();
        SyncUiWithActiveTab();
        const std::wstring msg = L"已成功导入 " + std::to_wstring(imported) + L" 条 OneCommander 收藏夹记录。";
        MessageBoxW(m_hwnd, msg.c_str(), L"导入 OneCommander 收藏夹", MB_OK | MB_ICONINFORMATION);
    } else {
        MessageBoxW(
            m_hwnd,
            L"OneCommander 收藏夹中的条目均已存在或为空，未新增条目。",
            L"导入 OneCommander 收藏夹",
            MB_OK | MB_ICONINFORMATION);
    }
}

void MainWindow::JoinSessionSaveThread() {
    if (m_sessionSaveThread.joinable()) {
        m_sessionSaveThread.join();
    }
}

void MainWindow::SaveSessionAsync() {
    if (m_sessionPath.empty()) {
        return;
    }
    SessionState snapshot = BuildSessionState();
    std::filesystem::path path = m_sessionPath;
    m_sessionDirty = false;

    JoinSessionSaveThread();
    m_sessionSaveThread = std::thread([this, path = std::move(path), snapshot = std::move(snapshot)]() {
        std::lock_guard<std::mutex> lock(m_sessionSaveMutex);
        SaveSessionAtomic(path, snapshot);
    });
}

void MainWindow::ScheduleSessionSave() {
    m_sessionDirty = true;
    if (m_hwnd && IsWindow(m_hwnd) && !m_sessionPath.empty()) {
        SetTimer(m_hwnd, kSessionSaveTimerId, kSessionSaveDebounceMs, nullptr);
    }
}

SessionState MainWindow::BuildSessionState() const {
    SessionState state;
    state.active_index = m_activeIndex.has_value() ? static_cast<int>(*m_activeIndex) : 0;

    if (m_hwnd && IsWindow(m_hwnd)) {
        WINDOWPLACEMENT wp{};
        wp.length = sizeof(wp);
        if (GetWindowPlacement(m_hwnd, &wp)) {
            state.window.x = wp.rcNormalPosition.left;
            state.window.y = wp.rcNormalPosition.top;
            state.window.width = std::max<int>(480, wp.rcNormalPosition.right - wp.rcNormalPosition.left);
            state.window.height = std::max<int>(360, wp.rcNormalPosition.bottom - wp.rcNormalPosition.top);
            state.window.maximized = (wp.showCmd == SW_SHOWMAXIMIZED);
            state.window.valid = true;
        }
    }

    state.tabs.reserve(m_tabs.size());
    for (const auto& t : m_tabs) {
        if (!t) continue;
        std::wstring path = t->AddressPath();
        if (t->CurrentPidl()) {
            if (auto parsing = GetDisplayNameFromPidl(t->CurrentPidl(), SIGDN_DESKTOPABSOLUTEPARSING);
                !parsing.empty()) {
                path = std::move(parsing);
            }
        }
        state.tabs.push_back(SavedTab{
            .path = std::move(path),
            .pinned = t->IsPinned(),
        });
    }
    return state;
}

void MainWindow::SaveSessionNow() {
    if (m_sessionPath.empty()) {
        return;
    }
    JoinSessionSaveThread();
    std::lock_guard<std::mutex> lock(m_sessionSaveMutex);
    SaveSessionAtomic(m_sessionPath, BuildSessionState());
    m_sessionDirty = false;
}

bool MainWindow::SaveBookmarksNow() {
    if (m_bookmarksPath.empty()) {
        return false;
    }
    return m_bookmarks.SaveAtomic(m_bookmarksPath);
}

void MainWindow::ApplyWindowPlacement(const WindowPlacementState& wp) {
    if (!m_hwnd || !wp.valid) {
        return;
    }
    RECT target{wp.x, wp.y, wp.x + wp.width, wp.y + wp.height};
    HMONITOR mon = MonitorFromRect(&target, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(mon, &mi)) {
        const RECT& work = mi.rcWork;
        if (target.right <= work.left + 60 || target.left >= work.right - 60 ||
            target.bottom <= work.top + 60 || target.top >= work.bottom - 60) {
            target.left = work.left + 80;
            target.top = work.top + 80;
            target.right = target.left + wp.width;
            target.bottom = target.top + wp.height;
        }
    }

    SetWindowPos(
        m_hwnd,
        nullptr,
        target.left,
        target.top,
        target.right - target.left,
        target.bottom - target.top,
        SWP_NOZORDER | SWP_NOACTIVATE);
    if (wp.maximized) {
        ShowWindow(m_hwnd, SW_MAXIMIZE);
    }
}

bool MainWindow::RestoreSession() {
    if (m_sessionPath.empty()) {
        return false;
    }
    SessionState state = LoadSession(m_sessionPath);
    if (state.tabs.empty()) {
        return false;
    }

    ApplyWindowPlacement(state.window);

    for (const auto& st : state.tabs) {
        UniquePidl pidl = ParsePathToPidl(st.path);
        InsertTab(pidl.get(), st.pinned);
    }

    if (!m_tabs.empty()) {
        const size_t targetIdx = std::min<size_t>(
            static_cast<size_t>(std::max(0, state.active_index)),
            m_tabs.size() - 1);
        SwitchToTab(targetIdx);
        return true;
    }
    return false;
}

TabSession* MainWindow::ActiveTab() const noexcept {
    if (!m_activeIndex.has_value() || *m_activeIndex >= m_tabs.size()) {
        return nullptr;
    }
    return m_tabs[*m_activeIndex].get();
}

TabSession* MainWindow::TabAt(size_t index) const noexcept {
    if (index >= m_tabs.size()) {
        return nullptr;
    }
    return m_tabs[index].get();
}

std::optional<size_t> MainWindow::FindTabIndexById(uint64_t tabId) const noexcept {
    if (tabId == 0) {
        return std::nullopt;
    }
    for (size_t i = 0; i < m_tabs.size(); ++i) {
        if (m_tabs[i] && m_tabs[i]->Id() == tabId) {
            return i;
        }
    }
    return std::nullopt;
}

void MainWindow::BringToForeground() {
    if (!m_hwnd || !IsWindow(m_hwnd)) {
        return;
    }
    if (IsIconic(m_hwnd)) {
        ShowWindow(m_hwnd, SW_RESTORE);
    } else if (!IsWindowVisible(m_hwnd)) {
        ShowWindow(m_hwnd, SW_SHOW);
    }
    SetForegroundWindow(m_hwnd);
}

std::string MainWindow::HandleIpcJson(const std::string& requestJson) {
    try {
        const auto j = nlohmann::json::parse(requestJson);
        if (!j.is_object() || !j.contains("cmd") || !j["cmd"].is_string()) {
            return R"({"ok":false,"error":"invalid_request"})";
        }
        const std::string cmd = j["cmd"].get<std::string>();

        if (cmd == "ping") {
            return nlohmann::json({
                {"ok", true},
                {"pid", GetCurrentProcessId()},
                {"hwnd", reinterpret_cast<uint64_t>(m_hwnd)},
            }).dump();
        }

        if (cmd == "activate_window") {
            BringToForeground();
            return R"({"ok":true})";
        }

        if (cmd == "get_active_tab") {
            TabSession* active = ActiveTab();
            if (!active) {
                return R"({"ok":false,"error":"no_active_tab"})";
            }
            return nlohmann::json({
                {"ok", true},
                {"id", active->Id()},
                {"path", WideToUtf8Str(active->AddressPath())},
                {"title", WideToUtf8Str(active->Title())},
                {"pinned", active->IsPinned()},
            }).dump();
        }

        if (cmd == "get_all_tabs") {
            nlohmann::json arr = nlohmann::json::array();
            for (const auto& t : m_tabs) {
                if (!t) continue;
                arr.push_back({
                    {"id", t->Id()},
                    {"path", WideToUtf8Str(t->AddressPath())},
                    {"title", WideToUtf8Str(t->Title())},
                    {"pinned", t->IsPinned()},
                });
            }
            return nlohmann::json({
                {"ok", true},
                {"active_index", m_activeIndex.has_value() ? static_cast<int>(*m_activeIndex) : -1},
                {"tabs", std::move(arr)},
            }).dump();
        }

        if (cmd == "open_folder") {
            const std::wstring path = (j.contains("path") && j["path"].is_string())
                                          ? Utf8ToWideStr(j["path"].get<std::string>())
                                          : std::wstring{};
            const bool newTab = j.value("new_tab", false);
            const uint64_t tabId = j.value("tab_id", static_cast<uint64_t>(0));
            const bool activate = j.value("activate", true);

            if (path.empty()) {
                return R"({"ok":false,"error":"empty_path"})";
            }
            UniquePidl pidl = ParsePathToPidl(path);
            if (!pidl) {
                return R"({"ok":false,"error":"invalid_path"})";
            }

            if (tabId != 0) {
                auto idx = FindTabIndexById(tabId);
                if (!idx.has_value()) {
                    return R"({"ok":false,"error":"tab_not_found"})";
                }
                if (activate) {
                    SwitchToTab(*idx);
                }
                const bool navOk = m_tabs[*idx]->NavigateToPidl(pidl.get());
                if (activate) {
                    BringToForeground();
                }
                return nlohmann::json({{"ok", navOk}}).dump();
            }

            if (newTab || m_tabs.empty()) {
                OpenNewTab(pidl.get(), activate);
                if (activate) {
                    BringToForeground();
                }
                return R"({"ok":true})";
            }

            if (auto* active = ActiveTab()) {
                const bool navOk = active->NavigateToPidl(pidl.get());
                if (activate) {
                    BringToForeground();
                }
                return nlohmann::json({{"ok", navOk}}).dump();
            }
            return R"({"ok":false,"error":"no_active_tab"})";
        }

        if (cmd == "open_and_select") {
            const std::wstring path = (j.contains("path") && j["path"].is_string())
                                          ? Utf8ToWideStr(j["path"].get<std::string>())
                                          : std::wstring{};
            const bool newTab = j.value("new_tab", false);
            const uint64_t tabId = j.value("tab_id", static_cast<uint64_t>(0));
            const bool activate = j.value("activate", true);

            if (path.empty()) {
                return R"({"ok":false,"error":"empty_path"})";
            }

            if (tabId != 0) {
                auto idx = FindTabIndexById(tabId);
                if (!idx.has_value()) {
                    return R"({"ok":false,"error":"tab_not_found"})";
                }
                if (activate) {
                    SwitchToTab(*idx);
                }
                const bool ok = m_tabs[*idx]->NavigateAndSelectFile(path);
                if (activate) {
                    BringToForeground();
                }
                return nlohmann::json({{"ok", ok}}).dump();
            }

            if (newTab || m_tabs.empty()) {
                const size_t idx = OpenNewTabAndSelectFile(path, activate);
                const bool ok = (idx < m_tabs.size());
                if (activate) {
                    BringToForeground();
                }
                return nlohmann::json({{"ok", ok}}).dump();
            }

            if (auto* active = ActiveTab()) {
                const bool ok = active->NavigateAndSelectFile(path);
                if (activate) {
                    BringToForeground();
                }
                return nlohmann::json({{"ok", ok}}).dump();
            }
            return R"({"ok":false,"error":"no_active_tab"})";
        }

        return R"({"ok":false,"error":"unknown_cmd"})";
    } catch (...) {
        return R"({"ok":false,"error":"parse_error"})";
    }
}

void MainWindow::OnTabStateChanged(uint64_t tabId) {
    if (auto idx = FindTabIndexById(tabId); idx.has_value()) {
        if (const auto* tab = TabAt(*idx)) {
            RecordRecentLocation(tab->Title(), tab->AddressPath());
        }
    }
    if (auto* active = ActiveTab(); active && active->Id() == tabId) {
        if (m_quickSearch.IsOpen() &&
            NormalizePathKey(active->AddressPath()) != m_quickSearchFolderKey) {
            m_quickSearch.Hide(false);
        }
        SyncUiWithActiveTab();
    } else {
        RefreshTabStrip();
    }
    ScheduleSessionSave();
}

void MainWindow::SyncUiWithActiveTab() {
    RefreshTabStrip();
    if (auto* active = ActiveTab()) {
        RecordRecentLocation(active->Title(), active->AddressPath());
        m_navBar.SetPath(active->AddressPath(), active->Title());
        m_navBar.SetBookmarked(m_bookmarks.ContainsPath(active->AddressPath()));
        m_navBar.SetNavigationState(
            active->CanGoBack(),
            active->CanGoForward(),
            !active->History().empty() || !m_recentLocations.empty(),
            active->CanCreateNewFolder());
        if (m_hwnd) {
            const std::wstring title = active->Title().empty()
                                           ? std::wstring(L"Etab")
                                           : active->Title() + L" - Etab";
            SetWindowTextW(m_hwnd, title.c_str());
        }
    }
}

void MainWindow::RefreshTabStrip() {
    std::vector<TabStripItem> items;
    items.reserve(m_tabs.size());
    for (size_t i = 0; i < m_tabs.size(); ++i) {
        const auto* tab = m_tabs[i].get();
        items.push_back(TabStripItem{
            .title = tab ? tab->Title() : L"",
            .icon = tab ? tab->Icon() : nullptr,
            .active = (m_activeIndex.has_value() && *m_activeIndex == i),
            .pinned = tab ? tab->IsPinned() : false,
        });
    }
    m_tabStrip.SetItems(std::move(items));
}

HWND MainWindow::GetActiveViewContainerHwnd() const {
    if (const auto* active = ActiveTab()) {
        return active->ContainerHwnd();
    }
    return nullptr;
}

std::wstring MainWindow::GetActiveFolderFileSystemPath() const {
    if (const auto* active = ActiveTab()) {
        return active->CurrentFileSystemPath();
    }
    return {};
}

void MainWindow::RequestGoUpFromHook() {
    if (m_hwnd && IsWindow(m_hwnd)) {
        PostMessageW(m_hwnd, WM_APP_GO_UP, 0, 0);
    }
}

void MainWindow::RequestGoBackFromHook() {
    if (m_hwnd && IsWindow(m_hwnd)) {
        PostMessageW(m_hwnd, WM_APP_GO_BACK, 0, 0);
    }
}

void MainWindow::RequestGoForwardFromHook() {
    if (m_hwnd && IsWindow(m_hwnd)) {
        PostMessageW(m_hwnd, WM_APP_GO_FORWARD, 0, 0);
    }
}

void MainWindow::RequestOpenBackgroundFolderFromHook(const std::wstring& path) {
    if (path.empty() || !m_hwnd || !IsWindow(m_hwnd)) {
        return;
    }
    m_pendingBgFolders.push_back(path);
    PostMessageW(m_hwnd, WM_APP_OPEN_BG_FOLDER, 0, 0);
}

bool MainWindow::HandleAddressEditKey(const MSG& msg) {
    return m_navBar.HandleEditKey(msg);
}

bool MainWindow::HandleQuickSearchKey(const MSG& msg) {
    return m_quickSearch.HandleKeyMessage(msg);
}

bool MainWindow::OpenQuickSearch(std::wstring initialQuery, bool closeOnEmptyBackspace) {
    TabSession* active = ActiveTab();
    if (!active || !active->IsInitialized() || !m_hwnd || !IsWindow(m_hwnd)) {
        return false;
    }

    std::vector<ViewItemEntry> items = active->EnumerateCurrentViewItems();
    m_quickSearchFolderKey = NormalizePathKey(active->AddressPath());
    const RECT viewScreen = ComputeViewBoundsScreen();

    return m_quickSearch.Show(
        m_hwnd,
        viewScreen,
        m_dpi,
        &m_iconCache,
        std::move(items),
        std::move(initialQuery),
        closeOnEmptyBackspace,
        QuickSearchCallbacks{
            .onHighlightItem = [this](const ViewItemEntry& item) {
                if (auto* t = ActiveTab(); t && item.absolutePidl) {
                    t->SelectItemByAbsolutePidl(item.absolutePidl.get(), false);
                }
            },
            .onActivateItem = [this](const ViewItemEntry& item) {
                if (item.isFolder) {
                    if (auto* t = ActiveTab()) {
                        bool navOk = false;
                        if (item.absolutePidl) {
                            navOk = t->NavigateToPidl(item.absolutePidl.get());
                        } else if (!item.fullPath.empty()) {
                            navOk = t->NavigateToPath(item.fullPath);
                        }
                        if (navOk) {
                            t->FocusView();
                        }
                    }
                    return;
                }

                if (auto* t = ActiveTab()) {
                    if (item.absolutePidl) {
                        t->SelectItemByAbsolutePidl(item.absolutePidl.get(), true);
                    } else {
                        t->FocusView();
                    }
                }
                SHELLEXECUTEINFOW sei{};
                sei.cbSize = sizeof(sei);
                sei.hwnd = m_hwnd;
                sei.nShow = SW_SHOWNORMAL;
                if (!item.fullPath.empty()) {
                    sei.fMask = SEE_MASK_FLAG_NO_UI;
                    sei.lpFile = item.fullPath.c_str();
                    ShellExecuteExW(&sei);
                } else if (item.absolutePidl) {
                    sei.fMask = SEE_MASK_IDLIST | SEE_MASK_FLAG_NO_UI;
                    sei.lpIDList = item.absolutePidl.get();
                    ShellExecuteExW(&sei);
                }
            },
            .onLocateItem = [this](const ViewItemEntry& item) {
                if (auto* t = ActiveTab(); t && item.absolutePidl) {
                    t->SelectItemByAbsolutePidl(item.absolutePidl.get(), true);
                }
            },
            .onCopyItemPath = [this](const ViewItemEntry& item) {
                const std::wstring& path = !item.fullPath.empty() ? item.fullPath : item.displayName;
                CopyTextToClipboard(m_hwnd, path);
            },
            .onDismissed = [this](bool restoreViewFocus) {
                m_quickSearchFolderKey.clear();
                if (restoreViewFocus) {
                    if (auto* t = ActiveTab()) {
                        t->FocusView();
                    }
                }
            },
        });
}

bool MainWindow::TryBeginQuickSearchFromKey(MSG& msg) {
    if (msg.message != WM_KEYDOWN || IsCtrlDown() || IsAltDown()) {
        return false;
    }
    if (m_quickSearch.IsOpen() || m_bookmarkMenu.IsOpen()) {
        return false;
    }
    TabSession* active = ActiveTab();
    if (!active || !active->IsInitialized()) {
        return false;
    }
    if (!active->IsFileViewFocused() && GetFocus() != m_hwnd) {
        return false;
    }

    const WPARAM vk = msg.wParam;
    if (vk == VK_PROCESSKEY) {
        if (OpenQuickSearch(L"", true) && m_quickSearch.EditHwnd()) {
            msg.hwnd = m_quickSearch.EditHwnd();
        }
        return false;
    }

    switch (vk) {
    case VK_SPACE:
    case VK_RETURN:
    case VK_ESCAPE:
    case VK_TAB:
    case VK_BACK:
    case VK_DELETE:
    case VK_INSERT:
    case VK_HOME:
    case VK_END:
    case VK_PRIOR:
    case VK_NEXT:
    case VK_LEFT:
    case VK_RIGHT:
    case VK_UP:
    case VK_DOWN:
    case VK_SHIFT:
    case VK_LSHIFT:
    case VK_RSHIFT:
    case VK_CONTROL:
    case VK_LCONTROL:
    case VK_RCONTROL:
    case VK_MENU:
    case VK_LMENU:
    case VK_RMENU:
    case VK_LWIN:
    case VK_RWIN:
    case VK_APPS:
    case VK_CAPITAL:
    case VK_NUMLOCK:
    case VK_SCROLL:
    case VK_SNAPSHOT:
    case VK_PAUSE:
        return false;
    default:
        break;
    }
    if (vk >= VK_F1 && vk <= VK_F24) {
        return false;
    }

    const HKL hkl = GetKeyboardLayout(0);
    if ((MapVirtualKeyExW(static_cast<UINT>(vk), MAPVK_VK_TO_CHAR, hkl) & 0x80000000U) != 0) {
        return false;
    }

    BYTE keyState[256]{};
    GetKeyboardState(keyState);
    wchar_t buf[8]{};
    const UINT scanCode = static_cast<UINT>((msg.lParam >> 16) & 0xFF);
    const int rc = ToUnicodeEx(
        static_cast<UINT>(vk),
        scanCode,
        keyState,
        buf,
        static_cast<int>(std::size(buf)),
        0,
        hkl);
    if (rc == 1 && buf[0] > 0x20 && buf[0] != 0x7F) {
        return OpenQuickSearch(std::wstring(1, buf[0]), true);
    }
    return false;
}

bool MainWindow::HandleAppShortcut(const MSG& msg) {
    const WPARAM vk = msg.wParam;
    const bool ctrl = IsCtrlDown();
    const bool shift = IsShiftDown();
    const bool alt = IsAltDown();

    if (!ctrl && !shift && !alt && vk == VK_ESCAPE) {
        if (m_quickSearch.IsOpen()) {
            m_quickSearch.Hide(true);
            return true;
        }
        if (m_bookmarkMenu.IsOpen()) {
            m_bookmarkMenu.DismissAll();
            return true;
        }
    }

    if (ctrl && !alt) {
        if (vk == 'T' && !shift) {
            OpenNewTab(nullptr, true);
            return true;
        }
        if (vk == 'T' && shift) {
            ReopenClosedTab();
            return true;
        }
        if (vk == 'B' && shift) {
            ToggleBookmarkBar();
            return true;
        }
        if (vk == 'N' && shift) {
            CreateNewFolderInActiveTab();
            return true;
        }
        if (vk == 'C' && shift) {
            CopySelectedPathsOrCurrentFolder();
            return true;
        }
        if ((vk == 'W' || vk == VK_F4) && !shift) {
            if (m_activeIndex.has_value()) {
                CloseTab(*m_activeIndex);
            }
            return true;
        }
        if (vk == VK_TAB || vk == VK_NEXT || vk == VK_PRIOR) {
            if (m_tabs.size() > 1 && m_activeIndex.has_value()) {
                const bool backward = (vk == VK_PRIOR) || (vk == VK_TAB && shift);
                const size_t n = m_tabs.size();
                const size_t next = backward ? (*m_activeIndex + n - 1) % n : (*m_activeIndex + 1) % n;
                SwitchToTab(next);
            }
            return true;
        }
        if (vk >= '1' && vk <= '9' && !shift) {
            size_t target = (vk == '9' && m_tabs.size() > 9) ? (m_tabs.size() - 1) : static_cast<size_t>(vk - '1');
            if (target < m_tabs.size()) {
                SwitchToTab(target);
            }
            return true;
        }
        if (vk == 'L' && !shift) {
            m_navBar.FocusAddressBar();
            return true;
        }
        if (vk == 'F' && !shift) {
            OpenQuickSearch(L"", false);
            return true;
        }
        if (vk == 'R' && !shift) {
            if (auto* t = ActiveTab()) t->Refresh();
            return true;
        }
    }

    if (alt && !ctrl && !shift) {
        if (vk == 'D') {
            m_navBar.FocusAddressBar();
            return true;
        }
        if (vk == VK_LEFT) {
            if (auto* t = ActiveTab()) t->GoBack();
            return true;
        }
        if (vk == VK_RIGHT) {
            if (auto* t = ActiveTab()) t->GoForward();
            return true;
        }
        if (vk == VK_UP) {
            if (auto* t = ActiveTab()) t->GoUp();
            return true;
        }
    }

    if (!ctrl && !alt && !shift && vk == VK_F5) {
        if (auto* t = ActiveTab()) t->Refresh();
        return true;
    }

    return false;
}

bool MainWindow::TranslateActiveViewAccelerator(MSG& msg) {
    if (auto* active = ActiveTab()) {
        return active->TranslateAccelerator(&msg);
    }
    return false;
}

LRESULT MainWindow::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_NCCALCSIZE: {
        if (wParam == TRUE) {
            auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam);
            const LONG origTop = params->rgrc[0].top;
            LRESULT defRes = DefWindowProcW(m_hwnd, msg, wParam, lParam);
            if (defRes != 0) {
                return defRes;
            }
            if (IsZoomed(m_hwnd)) {
                const int frameY = GetSystemMetricsForDpi(SM_CYFRAME, m_dpi) +
                                   GetSystemMetricsForDpi(SM_CXPADDEDBORDER, m_dpi);
                params->rgrc[0].top = origTop + frameY;
            } else {
                params->rgrc[0].top = origTop;
            }
            return 0;
        }
        return DefWindowProcW(m_hwnd, msg, wParam, lParam);
    }

    case WM_NCHITTEST: {
        LRESULT res = DefWindowProcW(m_hwnd, msg, wParam, lParam);
        if (res != HTCLIENT) {
            return res;
        }
        POINT screenPt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        POINT clientPt = screenPt;
        ScreenToClient(m_hwnd, &clientPt);

        RECT clientRc{};
        GetClientRect(m_hwnd, &clientRc);
        if (!IsZoomed(m_hwnd)) {
            const int borderY = GetSystemMetricsForDpi(SM_CYFRAME, m_dpi) +
                                GetSystemMetricsForDpi(SM_CXPADDEDBORDER, m_dpi);
            const int borderX = GetSystemMetricsForDpi(SM_CXFRAME, m_dpi) +
                                GetSystemMetricsForDpi(SM_CXPADDEDBORDER, m_dpi);
            if (clientPt.y < borderY) {
                if (clientPt.x < borderX * 2) return HTTOPLEFT;
                if (clientPt.x >= clientRc.right - borderX * 2) return HTTOPRIGHT;
                return HTTOP;
            }
        }

        if (m_tabStrip.Hwnd() && clientPt.y < m_tabStrip.PreferredHeight()) {
            POINT stripPt = screenPt;
            ScreenToClient(m_tabStrip.Hwnd(), &stripPt);
            if (m_tabStrip.IsCaptionDragPoint(stripPt)) {
                return HTCAPTION;
            }
        }
        return HTCLIENT;
    }

    case WM_NCLBUTTONDBLCLK:
        if (wParam == HTCAPTION && m_config.double_click_tabbar_new_tab) {
            OpenNewTab(nullptr, true);
            return 0;
        }
        return DefWindowProcW(m_hwnd, msg, wParam, lParam);

    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
        mmi->ptMinTrackSize.x = MulDiv(480, static_cast<int>(m_dpi), 96);
        mmi->ptMinTrackSize.y = MulDiv(360, static_cast<int>(m_dpi), 96);
        return 0;
    }

    case WM_ACTIVATE: {
        const bool active = (LOWORD(wParam) != WA_INACTIVE);
        const HWND otherHwnd = reinterpret_cast<HWND>(lParam);
        if (!active && m_quickSearch.Hwnd() && otherHwnd == m_quickSearch.Hwnd()) {
            m_tabStrip.SetWindowActive(true);
            return 0;
        }
        m_tabStrip.SetWindowActive(active);
        if (!active) {
            m_bookmarkMenu.DismissAll();
            m_quickSearch.Hide(false);
        }
        return 0;
    }

    case WM_SIZE:
        m_tabStrip.SetMaximized(wParam == SIZE_MAXIMIZED);
        if (wParam == SIZE_MINIMIZED) {
            m_quickSearch.Hide(false);
        } else {
            LayoutChildren();
            if (m_quickSearch.IsOpen()) {
                m_quickSearch.Reposition(ComputeViewBoundsScreen(), m_dpi);
            }
            ScheduleSessionSave();
        }
        return 0;

    case WM_MOVE:
        if (m_quickSearch.IsOpen()) {
            m_quickSearch.Reposition(ComputeViewBoundsScreen(), m_dpi);
        }
        ScheduleSessionSave();
        return 0;

    case WM_DPICHANGED: {
        m_dpi = HIWORD(wParam);
        UpdateWindowIcons();
        m_tabStrip.SetDpi(m_dpi);
        m_navBar.SetDpi(m_dpi);
        m_bookmarkBar.SetDpi(m_dpi);
        const auto* suggested = reinterpret_cast<const RECT*>(lParam);
        SetWindowPos(
            m_hwnd,
            nullptr,
            suggested->left,
            suggested->top,
            suggested->right - suggested->left,
            suggested->bottom - suggested->top,
            SWP_NOZORDER | SWP_NOACTIVATE);
        LayoutChildren();
        if (m_quickSearch.IsOpen()) {
            m_quickSearch.Reposition(ComputeViewBoundsScreen(), m_dpi);
        }
        return 0;
    }

    case WM_SETFOCUS:
        if (auto* active = ActiveTab()) {
            active->FocusView();
        }
        return 0;

    case WM_TIMER:
        if (wParam == kSessionSaveTimerId) {
            KillTimer(m_hwnd, kSessionSaveTimerId);
            SaveSessionAsync();
            return 0;
        }
        return DefWindowProcW(m_hwnd, msg, wParam, lParam);

    case WM_APP_GO_UP:
        if (auto* active = ActiveTab()) {
            active->GoUp();
        }
        return 0;

    case WM_APP_GO_BACK:
        if (auto* active = ActiveTab()) {
            active->GoBack();
        }
        return 0;

    case WM_APP_GO_FORWARD:
        if (auto* active = ActiveTab()) {
            active->GoForward();
        }
        return 0;

    case WM_APPCOMMAND: {
        const UINT appCmd = GET_APPCOMMAND_LPARAM(lParam);
        if (appCmd == APPCOMMAND_BROWSER_BACKWARD) {
            if (auto* active = ActiveTab()) active->GoBack();
            return TRUE;
        }
        if (appCmd == APPCOMMAND_BROWSER_FORWARD) {
            if (auto* active = ActiveTab()) active->GoForward();
            return TRUE;
        }
        if (appCmd == APPCOMMAND_BROWSER_REFRESH) {
            if (auto* active = ActiveTab()) active->Refresh();
            return TRUE;
        }
        return DefWindowProcW(m_hwnd, msg, wParam, lParam);
    }

    case WM_APP_OPEN_BG_FOLDER:
        while (!m_pendingBgFolders.empty()) {
            std::wstring path = std::move(m_pendingBgFolders.front());
            m_pendingBgFolders.pop_front();
            OpenNewTabPath(path, false);
        }
        return 0;

    case WM_APP_IPC_DISPATCH:
        m_ipcServer.ProcessPendingRequests();
        return 0;

    case WM_APP_WIN_E:
        BringToForeground();
        OpenNewTab(nullptr, true);
        return 0;

    case WM_CLOSE:
        KillTimer(m_hwnd, kSessionSaveTimerId);
        SaveSessionNow();
        DestroyWindow(m_hwnd);
        return 0;

    case WM_DESTROY:
        KillTimer(m_hwnd, kSessionSaveTimerId);
        m_bookmarkMenu.DismissAll();
        m_quickSearch.Hide(false);
        m_ipcServer.Stop();
        m_winEHook.Uninstall();
        m_mouseHook.Uninstall();
        m_bookmarkBar.Destroy();
        for (auto& tab : m_tabs) {
            if (tab) {
                tab->Destroy();
            }
        }
        m_tabs.clear();
        m_activeIndex.reset();
        JoinSessionSaveThread();
        m_iconCache.Shutdown();
        PostQuitMessage(0);
        return 0;

    default:
        return DefWindowProcW(m_hwnd, msg, wParam, lParam);
    }
}

void MainWindow::UpdateWindowIcons() {
    if (!m_hwnd) {
        return;
    }
    const HINSTANCE hInst = GetModuleHandleW(nullptr);
    const int bigW = GetSystemMetricsForDpi(SM_CXICON, m_dpi);
    const int bigH = GetSystemMetricsForDpi(SM_CYICON, m_dpi);
    const int smW = GetSystemMetricsForDpi(SM_CXSMICON, m_dpi);
    const int smH = GetSystemMetricsForDpi(SM_CYSMICON, m_dpi);

    wil::unique_hicon newBig(static_cast<HICON>(LoadImageW(
        hInst, MAKEINTRESOURCEW(IDI_ETAB_APP), IMAGE_ICON, bigW, bigH, LR_DEFAULTCOLOR)));
    if (newBig) {
        SendMessageW(m_hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(newBig.get()));
        m_appIconBig = std::move(newBig);
    }

    wil::unique_hicon newSmall(static_cast<HICON>(LoadImageW(
        hInst, MAKEINTRESOURCEW(IDI_ETAB_APP), IMAGE_ICON, smW, smH, LR_DEFAULTCOLOR)));
    if (newSmall) {
        SendMessageW(m_hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(newSmall.get()));
        m_appIconSmall = std::move(newSmall);
    }
}

}  // namespace etab
