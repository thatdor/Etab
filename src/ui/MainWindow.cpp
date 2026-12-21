#include "ui/MainWindow.h"

#include "app/I18n.h"
#include "app/TextUtils.h"
#include "integration/ExplorerIntegration.h"
#include "resource.h"
#include "shell/FileOps.h"
#include "ui/InputDialog.h"
#include "ui/SettingsDialog.h"
#include "ui/Theme.h"

#include <dbt.h>
#include <dwmapi.h>
#include <nlohmann/json.hpp>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <functional>

namespace etab {
namespace {

constexpr wchar_t kMainWindowClassName[] = L"EtabMainWindow";
constexpr UINT_PTR kSessionSaveTimerId = 1001;
constexpr UINT_PTR kIdleHibernateTimerId = 1002;
constexpr UINT_PTR kTrayHibernateTimerId = 1003;
constexpr UINT kSessionSaveDebounceMs = 800;
constexpr UINT kIdleHibernateCheckMs = 30000;
constexpr ULONGLONG kQsCacheTtlMs = 60000;
constexpr size_t kQsCacheMaxItems = 20000;
constexpr int kPaneHeaderHeightDip = 24;
constexpr int kSplitterWidthDip = 6;
constexpr int kMinPaneWidthDip = 200;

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
    if (wide.empty()) return {};
    int len = WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string utf8(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), utf8.data(), len, nullptr, nullptr);
    return utf8;
}

std::wstring Utf8ToWideStr(const std::string& utf8) {
    if (utf8.empty()) return {};
    int len = MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (len <= 0) return {};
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
        if (ch == L'&') out.push_back(L'&');
        out.push_back(ch);
    }
    return out;
}

std::wstring QuoteWindowsArg(std::wstring_view arg) {
    std::wstring out;
    out.reserve(arg.size() + 4);
    out.push_back(L'"');
    size_t backslashes = 0;
    for (wchar_t ch : arg) {
        if (ch == L'\\') {
            ++backslashes;
            out.push_back(ch);
        } else if (ch == L'"') {
            out.append(backslashes + 1, L'\\');
            out.push_back(L'"');
            backslashes = 0;
        } else {
            backslashes = 0;
            out.push_back(ch);
        }
    }
    if (backslashes > 0) {
        out.append(backslashes, L'\\');
    }
    out.push_back(L'"');
    return out;
}

bool CopyTextToClipboard(HWND owner, const std::wstring& text) {
    if (text.empty()) return false;
    bool opened = false;
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (OpenClipboard(owner)) {
            opened = true;
            break;
        }
        Sleep(10);
    }
    if (!opened) return false;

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
            if (!ok) GlobalFree(hMem);
        } else {
            GlobalFree(hMem);
        }
    }
    CloseClipboard();
    return ok;
}

std::wstring TryReadClipboardExistingPath(HWND owner) {
    if (!OpenClipboard(owner)) {
        return {};
    }
    std::wstring raw;
    if (HANDLE hData = GetClipboardData(CF_UNICODETEXT)) {
        if (const auto* text = static_cast<const wchar_t*>(GlobalLock(hData))) {
            raw.assign(text, wcsnlen(text, 2048));
            GlobalUnlock(hData);
        }
    }
    CloseClipboard();

    while (!raw.empty() && std::iswspace(raw.front())) raw.erase(raw.begin());
    while (!raw.empty() && std::iswspace(raw.back())) raw.pop_back();
    if (raw.size() >= 2 && raw.front() == L'"' && raw.back() == L'"') {
        raw = raw.substr(1, raw.size() - 2);
    }
    if (raw.size() < 2 || raw.size() > 1024 ||
        raw.find(L'\n') != std::wstring::npos || raw.find(L'\r') != std::wstring::npos) {
        return {};
    }
    if (raw.find(L'%') != std::wstring::npos) {
        wchar_t expanded[1024]{};
        const DWORD n = ExpandEnvironmentStringsW(raw.c_str(), expanded, static_cast<DWORD>(std::size(expanded)));
        if (n > 0 && n <= std::size(expanded)) {
            raw.assign(expanded);
        }
    }
    if (GetFileAttributesW(raw.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return {};
    }
    return raw;
}

UniquePidl ResolveRecoveryPidlForMissingPath(const std::wstring& missingFsPath) {
    if (!missingFsPath.empty()) {
        std::filesystem::path cur(missingFsPath);
        for (int depth = 0; depth < 32; ++depth) {
            std::filesystem::path parent = cur.parent_path();
            if (parent.empty() || parent == cur) {
                break;
            }
            const std::wstring ps = parent.wstring();
            const DWORD attrs = GetFileAttributesW(ps.c_str());
            if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                if (UniquePidl pidl = ParsePathToPidl(ps)) {
                    return pidl;
                }
            }
            cur = std::move(parent);
        }
    }
    return GetKnownFolderPidl(FOLDERID_ComputerFolder);
}

bool GetDirectoryLastWriteTime(const std::wstring& dirPath, FILETIME& outFt) {
    outFt = {};
    if (dirPath.empty()) return false;
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(dirPath.c_str(), GetFileExInfoStandard, &fad)) {
        return false;
    }
    outFt = fad.ftLastWriteTime;
    return true;
}

std::vector<ViewItemEntry> CloneViewItems(const std::vector<ViewItemEntry>& src) {
    std::vector<ViewItemEntry> out;
    out.reserve(src.size());
    for (const auto& e : src) {
        ViewItemEntry copy;
        copy.displayName = e.displayName;
        copy.parsingName = e.parsingName;
        copy.fullPath = e.fullPath;
        copy.isFolder = e.isFolder;
        if (e.absolutePidl) {
            copy.absolutePidl = ClonePidl(e.absolutePidl.get());
        }
        out.push_back(std::move(copy));
    }
    return out;
}

}  // namespace

MainWindow::MainWindow(AppConfig config, std::filesystem::path dataDir)
    : m_config(std::move(config)), m_dataDir(std::move(dataDir)) {
    SetAppLanguage(m_config.language);
    if (!m_dataDir.empty()) {
        m_configPath = m_dataDir / L"config.json";
        m_sessionPath = m_dataDir / L"session.json";
        m_bookmarksPath = m_dataDir / L"bookmarks.json";
        m_workspacesPath = m_dataDir / L"workspaces.json";
    }
}

MainWindow::~MainWindow() {
    Destroy();
}

int MainWindow::Scale(int dip) const noexcept {
    return MulDiv(dip, static_cast<int>(m_dpi), 96);
}

PaneVisibilityConfig MainWindow::CurrentPaneVisibility(int paneIndex) const noexcept {
    return PaneVisibilityConfig{
        .statusBar = m_config.show_status_bar,
        .navPane = (paneIndex == 0) ? m_config.show_nav_pane : false,
        .previewPane = m_config.show_preview_pane,
        .detailsPane = m_config.show_details_pane,
    };
}

void MainWindow::EnsureClassRegistered(HINSTANCE hInst) {
    static bool s_registered = false;
    if (s_registered) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = &MainWindow::WndProc;
    wc.hInstance = hInst;
    wc.hIcon = static_cast<HICON>(LoadImageW(
        hInst, MAKEINTRESOURCEW(IDI_ETAB_APP), IMAGE_ICON,
        GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR | LR_SHARED));
    if (!wc.hIcon) wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.hIconSm = static_cast<HICON>(LoadImageW(
        hInst, MAKEINTRESOURCEW(IDI_ETAB_APP), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR | LR_SHARED));
    if (!wc.hIconSm) wc.hIconSm = LoadIconW(nullptr, IDI_APPLICATION);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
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
    if (m_hwnd) return true;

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
    if (!hwnd) return false;

    m_dpi = GetDpiForWindow(m_hwnd);
    if (m_dpi == 0) m_dpi = 96;
    m_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    UpdateWindowIcons();

    LOGFONTW lf{};
    lf.lfHeight = -MulDiv(9, static_cast<int>(m_dpi), 72);
    lf.lfWeight = FW_SEMIBOLD;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(lf.lfFaceName, L"Segoe UI");
    m_paneHeaderFont.reset(CreateFontIndirectW(&lf));

    const MARGINS margins{0, 0, 1, 0};
    DwmExtendFrameIntoClientArea(m_hwnd, &margins);

    if (m_bookmarksPath.empty() || !m_bookmarks.Load(m_bookmarksPath)) {
        m_bookmarks.PopulateDefaults();
    }
    if (!m_workspacesPath.empty()) {
        m_workspaces = LoadWorkspaces(m_workspacesPath);
    }

    m_tabStrip.Create(
        m_hwnd,
        m_dpi,
        TabStripCallbacks{
            .onSelectTab = [this](size_t idx) { SwitchToTab(idx); },
            .onCloseTab = [this](size_t idx) { CloseTab(idx); },
            .onNewTab = [this]() { OpenNewTab(nullptr, true); },
            .onShowTabListMenu = [this](POINT pt) { ShowTabListMenu(pt); },
            .onReorderTab = [this](size_t from, size_t to) { ReorderTab(from, to); },
            .onTabDragMove = [this](size_t /*tabIndex*/, POINT screenPt) {
                m_bookmarkBar.UpdateExternalDropFeedback(screenPt);
            },
            .onTabDragEnd = [this](size_t tabIndex, POINT screenPt) {
                bool handled = false;
                if (const auto* t = TabAt(tabIndex)) {
                    handled = m_bookmarkBar.CommitExternalBookmarkDrop(t->DisplayTitle(), t->AddressPath(), screenPt);
                } else {
                    m_bookmarkBar.ClearExternalDropFeedback();
                }
                if (!handled) {
                    HandleTabTearOffOrMerge(tabIndex, screenPt);
                }
            },
            .onTabDragCancel = [this]() { m_bookmarkBar.ClearExternalDropFeedback(); },
            .onTabContextMenu = [this](size_t idx, POINT pt) { ShowTabContextMenu(idx, pt); },
            .getTabFileSystemPath = [this](size_t idx) -> std::wstring {
                if (const auto* t = TabAt(idx)) return t->CurrentFileSystemPath();
                return {};
            },
            .onDropFilesOnTab = [this](size_t idx, const std::vector<std::wstring>& files, bool move) {
                if (auto* t = TabAt(idx)) {
                    const std::wstring dest = t->CurrentFileSystemPath();
                    if (!dest.empty()) {
                        TransferFilesToFolder(m_hwnd, files, dest, move, false);
                    }
                }
            },
            .onMinimize = [this]() { ShowWindow(m_hwnd, SW_MINIMIZE); },
            .onMaximizeRestore = [this]() {
                ShowWindow(m_hwnd, IsZoomed(m_hwnd) ? SW_RESTORE : SW_MAXIMIZE);
            },
            .onCloseWindow = [this]() { PostMessageW(m_hwnd, WM_CLOSE, 0, 0); },
        });
    m_tabStrip.SetMaximized(IsZoomed(m_hwnd) != FALSE);
    m_tabStrip.SetShowTabIcons(m_config.show_tab_icons);

    m_navBar.Create(
        m_hwnd,
        m_dpi,
        NavBarCallbacks{
            .onBack = [this]() { if (auto* t = ActiveTab()) t->GoBack(); },
            .onForward = [this]() { if (auto* t = ActiveTab()) t->GoForward(); },
            .onShowRecentLocations = [this](POINT screenPt) { ShowRecentLocationsMenu(screenPt); },
            .onUp = [this]() { if (auto* t = ActiveTab()) t->GoUp(); },
            .onRefresh = [this]() {
                if (auto* t = ActiveTab()) {
                    t->Refresh();
                    if (t->FolderSizesEnabled()) SyncFolderSizePanel(true);
                }
            },
            .onNewFolder = [this]() { CreateNewFolderInActiveTab(); },
            .onToggleSplitView = [this]() { ToggleSplitView(); },
            .onToggleFolderSizes = [this]() { ToggleActiveTabFolderSizes(); },
            .onToggleBookmark = [this]() { ToggleCurrentFolderBookmark(); },
            .onOpenMenu = [this](POINT screenPt) { ShowSettingsMenu(screenPt); },
            .onNavigatePath = [this](std::wstring_view path) {
                if (TryHandleAddressCommand(path)) return;
                if (auto* t = ActiveTab()) {
                    if (t->NavigateToPath(path)) t->FocusView();
                }
            },
            .onOpenPathBackground = [this](std::wstring_view path) {
                OpenNewTabPath(path, false);
            },
            .onBackBackground = [this]() {
                if (auto* t = ActiveTab(); t && t->CanGoBack()) {
                    const auto& hist = t->History();
                    const int idx = t->HistoryIndex();
                    if (idx > 0 && static_cast<size_t>(idx - 1) < hist.size() && hist[static_cast<size_t>(idx - 1)].pidl) {
                        OpenNewTab(hist[static_cast<size_t>(idx - 1)].pidl.get(), false);
                    }
                }
            },
            .onForwardBackground = [this]() {
                if (auto* t = ActiveTab(); t && t->CanGoForward()) {
                    const auto& hist = t->History();
                    const int idx = t->HistoryIndex();
                    if (idx >= 0 && static_cast<size_t>(idx + 1) < hist.size() && hist[static_cast<size_t>(idx + 1)].pidl) {
                        OpenNewTab(hist[static_cast<size_t>(idx + 1)].pidl.get(), false);
                    }
                }
            },
            .onUpBackground = [this]() {
                if (auto* t = ActiveTab(); t && t->CurrentPidl()) {
                    UniquePidl parentPidl = ClonePidl(t->CurrentPidl());
                    if (parentPidl && ILRemoveLastID(parentPidl.get()) &&
                        !ILIsEqual(parentPidl.get(), t->CurrentPidl())) {
                        OpenNewTab(parentPidl.get(), false);
                    }
                }
            },
            .onEscapeAddressBar = [this]() {
                if (auto* t = ActiveTab()) t->FocusView();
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
                    if (t->NavigateToPath(path)) t->FocusView();
                }
            },
            .onOpenNewTabBackground = [this](const std::wstring& path) { OpenNewTabPath(path, false); },
            .getCurrentFolderInfo = [this]() -> std::pair<std::wstring, std::wstring> {
                if (auto* t = ActiveTab()) return {t->Title(), t->AddressPath()};
                return {};
            },
            .onHideBookmarkBar = [this]() { ToggleBookmarkBar(); },
            .onBookmarksChanged = [this]() {
                SaveBookmarksNow();
                SyncUiWithActiveTab();
            },
            .onDropFilesOnBookmark = [this](const std::wstring& targetDir,
                                            const std::vector<std::wstring>& files,
                                            bool move) {
                TransferFilesToFolder(m_hwnd, files, targetDir, move, false);
            },
        });
    m_bookmarkBar.SetVisible(m_config.show_bookmark_bar);
    m_bookmarkBar.SetFolderIconStyle(m_config.bookmark_folder_icon_style);
    m_bookmarkMenu.SetFolderIconStyle(m_config.bookmark_folder_icon_style);

    m_folderSizePanel.Create(
        m_hwnd,
        m_dpi,
        FolderSizePanelCallbacks{
            .onSelectFolder = [this](const std::wstring& fullPath) {
                if (auto* t = ActiveTab()) t->SelectFileInCurrentView(fullPath, false);
            },
            .onOpenFolder = [this](const std::wstring& fullPath) {
                if (auto* t = ActiveTab()) {
                    if (t->NavigateToPath(fullPath)) t->FocusView();
                }
            },
            .onClosePanel = [this]() {
                if (IsActiveTabFolderSizesEnabled()) ToggleActiveTabFolderSizes();
            },
        });

    m_mouseHook.Install(this);
    if (m_config.intercept_win_e) {
        m_winEHook.Install(m_hwnd, WM_APP_WIN_E);
    }
    m_ipcServer.Start(
        m_hwnd,
        WM_APP_IPC_DISPATCH,
        enableSingleInstancePipe,
        [this](const std::string& reqJson) { return HandleIpcJson(reqJson); });

    UpdateTrayPresence();

    SetWindowPos(m_hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
    LayoutChildren();
    ShowWindow(m_hwnd, nCmdShow);
    UpdateWindow(m_hwnd);
    UpdateIdleHibernateTimer();
    return true;
}

void MainWindow::Destroy() {
    if (m_hwnd && IsWindow(m_hwnd)) {
        KillTimer(m_hwnd, kSessionSaveTimerId);
        KillTimer(m_hwnd, kIdleHibernateTimerId);
        KillTimer(m_hwnd, kTrayHibernateTimerId);
        if (m_sessionDirty && !m_sessionPath.empty() &&
            (!m_panes[0].tabs.empty() || !m_panes[1].tabs.empty())) {
            SaveSessionNow();
        }
    }

    m_backBuffer.Reset();

    m_trayIcon.Hide();
    m_bookmarkMenu.DismissAll();
    m_quickSearch.Hide(false);
    m_commandPalette.Hide(false);
    m_ipcServer.Stop();
    m_winEHook.Uninstall();
    m_mouseHook.Uninstall();
    m_bookmarkBar.Destroy();
    m_tabStrip.Destroy();

    for (auto& pane : m_panes) {
        for (auto& tab : pane.tabs) {
            if (tab) tab->Destroy();
        }
        pane.tabs.clear();
        pane.activeIndex.reset();
    }

    if (m_hwnd && IsWindow(m_hwnd)) {
        DestroyWindow(m_hwnd);
    }
    m_hwnd = nullptr;
    m_appIconBig.reset();
    m_appIconSmall.reset();
    m_paneHeaderFont.reset();
    StopSessionWorker();
    m_iconCache.Shutdown();
}

void MainWindow::UpdateTrayPresence() {
    if (!m_hwnd || !IsWindow(m_hwnd)) return;
    const bool needTray = m_config.close_to_tray ||
                          m_config.close_last_tab_behavior == CloseLastTabBehavior::MinimizeToTray ||
                          !IsWindowVisible(m_hwnd);
    if (needTray) {
        m_trayIcon.Show(
            m_hwnd,
            WM_APP_TRAY_ICON,
            TrayIconCallbacks{
                .onShowWindow = [this]() { RestoreFromTray(); },
                .onNewTab = [this]() {
                    RestoreFromTray();
                    OpenNewTab(nullptr, true);
                },
                .onOpenSettings = [this]() {
                    RestoreFromTray();
                    OpenSettingsPage();
                },
                .onExit = [this]() { RequestExitApplication(); },
            });
    } else {
        m_trayIcon.Hide();
    }
}

void MainWindow::RestoreFromTray() {
    if (!m_hwnd || !IsWindow(m_hwnd)) return;
    KillTimer(m_hwnd, kTrayHibernateTimerId);
    if (!IsWindowVisible(m_hwnd)) {
        ShowWindow(m_hwnd, SW_SHOW);
    }
    if (IsIconic(m_hwnd)) {
        ShowWindow(m_hwnd, SW_RESTORE);
    }
    SetForegroundWindow(m_hwnd);
    LayoutChildren();
    ValidateTabsAndRecoverInvalidPaths();
    if (m_splitView) {
        for (int p = 0; p < 2; ++p) {
            if (auto* tab = PaneActiveTab(p)) {
                const RECT bounds = ComputePaneViewBounds(p);
                if (!tab->IsInitialized()) {
                    tab->EnsureInitialized(m_hwnd, bounds);
                } else {
                    tab->SetBounds(bounds);
                }
                tab->Touch();
                tab->SetVisible(true);
            }
        }
    }
    if (m_panes[0].tabs.empty() && m_panes[1].tabs.empty()) {
        OpenNewTab(nullptr, true);
    } else if (auto* active = ActiveTab()) {
        active->FocusView();
    }
    SyncFolderSizePanel();
    UpdateIdleHibernateTimer();
}

RECT MainWindow::ComputeViewAreaBounds() const {
    if (!m_hwnd) return {};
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

RECT MainWindow::ComputePaneViewBounds(int paneIndex) const {
    const RECT area = ComputeViewAreaBounds();
    RECT rc{};
    if (!m_splitView) {
        rc = area;
    } else {
        const int totalW = std::max<int>(1, area.right - area.left);
        const int splitterW = Scale(kSplitterWidthDip);
        const int minW = std::min<int>(Scale(kMinPaneWidthDip), std::max<int>(60, (totalW - splitterW) / 2));
        const int splitX = std::clamp(
            static_cast<int>(static_cast<double>(totalW) * m_splitRatio),
            minW,
            std::max(minW, totalW - minW - splitterW));
        const int headerH = Scale(kPaneHeaderHeightDip);
        const int viewTop = std::min<int>(area.top + headerH, area.bottom - 1);

        if (paneIndex == 0) {
            rc = RECT{area.left, viewTop, std::max<int>(area.left + 1, splitX), area.bottom};
        } else {
            rc = RECT{std::min<int>(splitX + splitterW, area.right - 1), viewTop, area.right, area.bottom};
        }
    }
    const int targetPane = m_splitView ? m_activePane : 0;
    if (m_folderSizePanel.IsVisible() && paneIndex == targetPane) {
        const int paneW = std::max<int>(1, rc.right - rc.left);
        const int panelW = std::min<int>(Scale(260), (paneW * 42) / 100);
        if (paneW - panelW >= Scale(120)) {
            rc.right -= panelW;
        }
    }
    return rc;
}

RECT MainWindow::ComputeViewBounds() const {
    return ComputePaneViewBounds(m_splitView ? m_activePane : 0);
}

RECT MainWindow::ComputeViewBoundsScreen() const {
    RECT rc = ComputeViewBounds();
    if (m_hwnd && IsWindow(m_hwnd)) {
        MapWindowPoints(m_hwnd, HWND_DESKTOP, reinterpret_cast<LPPOINT>(&rc), 2);
    }
    return rc;
}

void MainWindow::LayoutChildren() {
    if (!m_hwnd) return;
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

    if (m_splitView) {
        LayoutSplitPanes();
    } else {
        m_paneHeaderRect[0] = {};
        m_paneHeaderRect[1] = {};
        m_paneCloseRightRect = {};
        m_splitterRect = {};
        const RECT paneRc = ComputePaneViewBounds(0);
        if (auto* active = PaneActiveTab(0); active && active->IsInitialized()) {
            active->SetBounds(paneRc);
        }
        if (m_folderSizePanel.IsVisible()) {
            const RECT area = ComputeViewAreaBounds();
            const int panelW = std::max<int>(1, area.right - paneRc.right);
            if (area.right > paneRc.right) {
                m_folderSizePanel.SetBounds(paneRc.right, area.top, panelW, std::max<int>(1, area.bottom - area.top));
            }
        }
    }
}

void MainWindow::LayoutSplitPanes() {
    if (!m_hwnd || !m_splitView) return;
    const RECT area = ComputeViewAreaBounds();
    const int totalW = std::max<int>(1, area.right - area.left);
    const int splitterW = Scale(kSplitterWidthDip);
    const int minW = std::min<int>(Scale(kMinPaneWidthDip), std::max<int>(60, (totalW - splitterW) / 2));
    const int splitX = std::clamp(
        static_cast<int>(static_cast<double>(totalW) * m_splitRatio),
        minW,
        std::max(minW, totalW - minW - splitterW));
    const int headerH = Scale(kPaneHeaderHeightDip);
    const int headerBottom = std::min<int>(area.top + headerH, area.bottom);

    const RECT prevSplitter = m_splitterRect;
    m_paneHeaderRect[0] = RECT{area.left, area.top, splitX, headerBottom};
    m_splitterRect = RECT{splitX, area.top, splitX + splitterW, area.bottom};
    m_paneHeaderRect[1] = RECT{splitX + splitterW, area.top, area.right, headerBottom};
    m_paneCloseRightRect = RECT{
        std::max<int>(m_paneHeaderRect[1].left, m_paneHeaderRect[1].right - Scale(24)),
        area.top,
        m_paneHeaderRect[1].right,
        headerBottom};

    for (int p = 0; p < 2; ++p) {
        if (auto* tab = PaneActiveTab(p); tab && tab->IsInitialized()) {
            tab->SetBounds(ComputePaneViewBounds(p));
        }
    }
    if (m_folderSizePanel.IsVisible()) {
        const RECT viewRc = ComputePaneViewBounds(m_activePane);
        const int paneRight = (m_activePane == 0) ? m_paneHeaderRect[0].right : m_paneHeaderRect[1].right;
        if (paneRight > viewRc.right) {
            m_folderSizePanel.SetBounds(viewRc.right, viewRc.top, paneRight - viewRc.right,
                                        std::max<int>(1, viewRc.bottom - viewRc.top));
        }
    }
    const RECT hdrStrip{area.left, area.top, area.right, headerBottom};
    InvalidateRect(m_hwnd, &hdrStrip, FALSE);
    if (!IsRectEmpty(&prevSplitter)) {
        InvalidateRect(m_hwnd, &prevSplitter, FALSE);
    }
    InvalidateRect(m_hwnd, &m_splitterRect, FALSE);
}

void MainWindow::PaintMainWindow(HDC hdc) {
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return;

    const ThemePalette& pal = GetThemePalette();

    if (!m_splitView) {
        FillSolidRect(hdc, rc, pal.barBg);
        return;
    }

    const RECT area = ComputeViewAreaBounds();
    const int aw = area.right - area.left;
    const int ah = area.bottom - area.top;
    if (aw <= 0 || ah <= 0) return;

    // Paint solid vertical splitter directly (zero full-window bitmap overhead).
    FillSolidRect(hdc, m_splitterRect,
                  (m_draggingSplitter || m_hoverSplitter) ? pal.splitterHoverBg : pal.splitterBg);

    const int headerH = std::max(0, std::min<int>(Scale(kPaneHeaderHeightDip), ah));
    if (headerH <= 0) return;

    HDC memDc = m_backBuffer.Begin(hdc, aw, headerH);
    if (!memDc) return;
    HGDIOBJ oldFont = m_paneHeaderFont ? SelectObject(memDc, m_paneHeaderFont.get()) : nullptr;

    const RECT bufRc{0, 0, aw, headerH};
    FillSolidRect(memDc, bufRc, pal.barBg);
    SetBkMode(memDc, TRANSPARENT);

    // Paint splitter top segment inside the header strip so there is no gap.
    const RECT splitTopLocal{
        m_splitterRect.left - area.left,
        0,
        m_splitterRect.right - area.left,
        headerH};
    FillSolidRect(memDc, splitTopLocal,
                  (m_draggingSplitter || m_hoverSplitter) ? pal.splitterHoverBg : pal.splitterBg);

    // Paint Left & Right pane headers in header-strip-local coordinates.
    for (int p = 0; p < 2; ++p) {
        RECT hdr = m_paneHeaderRect[p];
        OffsetRect(&hdr, -area.left, -area.top);
        const bool isActive = (m_activePane == p);
        FillSolidRect(memDc, hdr, isActive ? pal.paneHeaderActiveBg : pal.paneHeaderBg);

        if (isActive) {
            RECT acc{hdr.left, hdr.top, hdr.right, hdr.top + Scale(2)};
            FillSolidRect(memDc, acc, pal.accent);
        }

        DrawLineSolid(memDc, hdr.left, hdr.bottom - 1, hdr.right, hdr.bottom - 1, pal.barDivider);

        const TabSession* active = PaneActiveTab(p);
        const std::wstring sideLabel = (p == 0) ? Tr(L"左栏", L"Left") : Tr(L"右栏", L"Right");
        const std::wstring folderLabel = active ? active->DisplayTitle() : L"";
        std::wstring text = sideLabel + L"  ·  " + folderLabel +
                            L" (" + std::to_wstring(m_panes[p].tabs.size()) + L")";

        RECT closeRc = m_paneCloseRightRect;
        OffsetRect(&closeRc, -area.left, -area.top);

        RECT tr{
            hdr.left + Scale(8),
            hdr.top,
            (p == 1 ? closeRc.left - Scale(4) : hdr.right - Scale(8)),
            hdr.bottom};
        SetTextColor(memDc, isActive ? pal.textPrimary : pal.textSecondary);
        DrawTextW(memDc, text.c_str(), static_cast<int>(text.size()), &tr,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

        if (p == 1) {
            SetTextColor(memDc, pal.textSecondary);
            DrawTextW(memDc, L"\u00D7", 1, &closeRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
    }

    m_backBuffer.End(hdc, area.left, area.top, aw, headerH, 0, 0);
    if (oldFont) SelectObject(memDc, oldFont);
}

size_t MainWindow::InsertTabInPane(int paneIndex, PCIDLIST_ABSOLUTE pidl, bool pinned) {
    paneIndex = std::clamp(paneIndex, 0, 1);
    auto& pane = m_panes[paneIndex];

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
        [this, tabId](TabSession&) { OnTabStateChanged(tabId); },
        CurrentPaneVisibility(paneIndex),
        &m_iconCache,
        m_hwnd,
        WM_APP_TAB_ICON_READY);
    session->SetPinned(pinned);
    session->SetNavigationPendingCallback([this, tabId](TabSession&, PCIDLIST_ABSOLUTE targetPidl) {
        return OnTabNavigationPending(tabId, targetPidl);
    });

    size_t insertPos = pane.tabs.size();
    if (pinned) {
        insertPos = 0;
        while (insertPos < pane.tabs.size() && pane.tabs[insertPos] && pane.tabs[insertPos]->IsPinned()) {
            ++insertPos;
        }
    }

    pane.tabs.insert(pane.tabs.begin() + static_cast<ptrdiff_t>(insertPos), std::move(session));
    if (pane.activeIndex.has_value() && insertPos <= *pane.activeIndex) {
        ++(*pane.activeIndex);
    }
    return insertPos;
}

size_t MainWindow::InsertTab(PCIDLIST_ABSOLUTE pidl, bool pinned) {
    return InsertTabInPane(m_splitView ? m_activePane : 0, pidl, pinned);
}

size_t MainWindow::OpenNewTab(PCIDLIST_ABSOLUTE pidl, bool activate, bool pinned) {
    const int paneIdx = m_splitView ? m_activePane : 0;
    const size_t insertPos = InsertTabInPane(paneIdx, pidl, pinned);
    if (activate || !m_panes[paneIdx].activeIndex.has_value()) {
        SwitchToTabInPane(paneIdx, insertPos, true);
    } else {
        RefreshTabStrip();
    }
    ScheduleSessionSave();
    return insertPos;
}

std::optional<std::pair<int, size_t>> MainWindow::FindTabByPath(std::wstring_view path) const {
    const std::wstring targetKey = NormalizePathKey(path);
    if (targetKey.empty()) {
        return std::nullopt;
    }
    const int firstPane = m_splitView ? m_activePane : 0;
    const int paneCount = m_splitView ? 2 : 1;
    for (int offset = 0; offset < paneCount; ++offset) {
        const int p = (firstPane + offset) % 2;
        const auto& tabs = m_panes[p].tabs;
        for (size_t i = 0; i < tabs.size(); ++i) {
            const TabSession* t = tabs[i].get();
            if (!t) continue;
            if (NormalizePathKey(t->AddressPath()) == targetKey ||
                NormalizePathKey(t->CurrentFileSystemPath()) == targetKey) {
                return std::make_pair(p, i);
            }
        }
    }
    return std::nullopt;
}

bool MainWindow::ActivateExistingTabForPath(std::wstring_view path) {
    auto found = FindTabByPath(path);
    if (!found.has_value()) {
        return false;
    }
    const int p = found->first;
    const size_t idx = found->second;
    if (m_splitView && m_activePane != p) {
        SetActivePane(p);
    }
    return SwitchToTabInPane(p, idx, true);
}

size_t MainWindow::OpenNewTabPath(std::wstring_view path, bool activate, bool pinned) {
    if (activate && m_config.activate_existing_tab_on_open && ActivateExistingTabForPath(path)) {
        const auto& pane = ActivePane();
        return pane.activeIndex.value_or(0);
    }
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
    const int paneIdx = m_splitView ? m_activePane : 0;
    const size_t insertPos = InsertTabInPane(paneIdx, parentPidl.get(), false);
    if (insertPos < m_panes[paneIdx].tabs.size() && m_panes[paneIdx].tabs[insertPos]) {
        m_panes[paneIdx].tabs[insertPos]->NavigateAndSelectFile(cleanPath);
    }
    if (activate || !m_panes[paneIdx].activeIndex.has_value()) {
        SwitchToTabInPane(paneIdx, insertPos, true);
    } else {
        RefreshTabStrip();
    }
    ScheduleSessionSave();
    return insertPos;
}

bool MainWindow::SwitchToTabInPane(int paneIndex, size_t index, bool focusView) {
    paneIndex = std::clamp(paneIndex, 0, 1);
    auto& pane = m_panes[paneIndex];
    if (index >= pane.tabs.size()) {
        return false;
    }

    m_quickSearch.Hide(false);

    if (pane.activeIndex.has_value() && *pane.activeIndex != index && *pane.activeIndex < pane.tabs.size()) {
        if (auto* prev = pane.tabs[*pane.activeIndex].get()) {
            prev->SetVisible(false);
        }
    }

    pane.activeIndex = index;
    TabSession* target = pane.tabs[index].get();
    if (!target) return false;

    const RECT viewBounds = ComputePaneViewBounds(paneIndex);
    if (!target->IsInitialized()) {
        const std::wstring fs = target->CurrentFileSystemPath();
        if (!fs.empty() && GetFileAttributesW(fs.c_str()) == INVALID_FILE_ATTRIBUTES) {
            if (UniquePidl rec = ResolveRecoveryPidlForMissingPath(fs)) {
                target->NavigateToPidl(rec.get());
            }
        }
        target->EnsureInitialized(m_hwnd, viewBounds);
    } else {
        target->SetBounds(viewBounds);
    }
    target->Touch();
    target->SetVisible(true);
    if (focusView && (!m_splitView || m_activePane == paneIndex)) {
        target->FocusView();
    }

    EnforceMaxLiveTabs();
    if (!m_splitView || m_activePane == paneIndex) {
        SyncUiWithActiveTab();
    } else if (m_splitView && m_hwnd) {
        InvalidateRect(m_hwnd, &m_paneHeaderRect[paneIndex], FALSE);
    }
    ScheduleSessionSave();
    return true;
}

bool MainWindow::SwitchToTab(size_t index) {
    return SwitchToTabInPane(m_splitView ? m_activePane : 0, index, true);
}

bool MainWindow::CloseTab(size_t index) {
    const int paneIdx = m_splitView ? m_activePane : 0;
    auto& pane = m_panes[paneIdx];
    if (index >= pane.tabs.size()) {
        return false;
    }

    m_quickSearch.Hide(false);

    auto& victim = pane.tabs[index];
    if (victim) {
        if (victim->CurrentPidl() && m_config.closed_tab_history_limit > 0) {
            if (static_cast<int>(m_closedTabs.size()) >= m_config.closed_tab_history_limit) {
                m_closedTabs.pop_front();
            }
            m_closedTabs.push_back(ClosedTabEntry{
                .pidl = ClonePidl(victim->CurrentPidl()),
                .title = victim->DisplayTitle(),
                .path = victim->AddressPath(),
            });
        }
        victim->Destroy();
    }

    pane.tabs.erase(pane.tabs.begin() + static_cast<ptrdiff_t>(index));

    if (pane.tabs.empty()) {
        pane.activeIndex.reset();

        if (m_splitView) {
            const int otherIdx = 1 - paneIdx;
            if (!m_panes[otherIdx].tabs.empty()) {
                if (paneIdx == 0) {
                    m_panes[0] = std::move(m_panes[1]);
                    m_panes[1].tabs.clear();
                    m_panes[1].activeIndex.reset();
                }
                m_splitView = false;
                m_activePane = 0;
                m_backBuffer.Reset();
                m_navBar.SetSplitViewActive(false);
                LayoutChildren();
                ApplyPaneVisibilityToAllTabs();
                SyncUiWithActiveTab();
                if (auto* t = ActiveTab()) {
                    t->FocusView();
                }
                ScheduleSessionSave();
                return true;
            }
        }

        if (m_config.close_last_tab_behavior == CloseLastTabBehavior::OpenDefaultTab) {
            OpenNewTab(nullptr, true);
            return true;
        }
        if (m_config.close_last_tab_behavior == CloseLastTabBehavior::MinimizeToTray) {
            OpenNewTab(nullptr, true);
            SaveSessionNow();
            UpdateTrayPresence();
            ShowWindow(m_hwnd, SW_HIDE);
            ArmTrayHibernateTimer();
            return true;
        }

        SaveSessionNow();
        if (m_hwnd && IsWindow(m_hwnd)) {
            DestroyWindow(m_hwnd);
        }
        return true;
    }

    if (pane.activeIndex.has_value()) {
        size_t nextIdx = *pane.activeIndex;
        if (index < *pane.activeIndex) {
            nextIdx = *pane.activeIndex - 1;
        } else if (index == *pane.activeIndex) {
            nextIdx = std::min(index, pane.tabs.size() - 1);
            pane.activeIndex.reset();
        }
        SwitchToTab(nextIdx);
    } else {
        SwitchToTab(0);
    }

    ScheduleSessionSave();
    return true;
}

bool MainWindow::ReopenClosedTab() {
    return ReopenClosedTabAt(0);
}

bool MainWindow::ReopenClosedTabAt(size_t indexFromBack) {
    if (indexFromBack >= m_closedTabs.size()) return false;
    const size_t idx = m_closedTabs.size() - 1 - indexFromBack;
    ClosedTabEntry entry = std::move(m_closedTabs[idx]);
    m_closedTabs.erase(m_closedTabs.begin() + static_cast<ptrdiff_t>(idx));
    OpenNewTab(entry.pidl.get(), true);
    return true;
}

bool MainWindow::ReorderTab(size_t fromIndex, size_t toIndex) {
    auto& pane = ActivePane();
    if (fromIndex >= pane.tabs.size() || toIndex >= pane.tabs.size() || fromIndex == toIndex) {
        return false;
    }
    if (pane.tabs[fromIndex]->IsPinned() != pane.tabs[toIndex]->IsPinned()) {
        return false;
    }

    auto moved = std::move(pane.tabs[fromIndex]);
    pane.tabs.erase(pane.tabs.begin() + static_cast<ptrdiff_t>(fromIndex));
    pane.tabs.insert(pane.tabs.begin() + static_cast<ptrdiff_t>(toIndex), std::move(moved));

    if (pane.activeIndex.has_value()) {
        if (*pane.activeIndex == fromIndex) {
            pane.activeIndex = toIndex;
        } else if (fromIndex < *pane.activeIndex && *pane.activeIndex <= toIndex) {
            --(*pane.activeIndex);
        } else if (toIndex <= *pane.activeIndex && *pane.activeIndex < fromIndex) {
            ++(*pane.activeIndex);
        }
    }

    RefreshTabStrip();
    ScheduleSessionSave();
    return true;
}

bool MainWindow::TogglePinTab(size_t index) {
    auto& pane = ActivePane();
    if (index >= pane.tabs.size() || !pane.tabs[index]) {
        return false;
    }
    const bool newPinned = !pane.tabs[index]->IsPinned();
    pane.tabs[index]->SetPinned(newPinned);

    size_t targetIndex = 0;
    for (size_t i = 0; i < pane.tabs.size(); ++i) {
        if (i != index && pane.tabs[i] && pane.tabs[i]->IsPinned()) {
            ++targetIndex;
        }
    }

    auto moved = std::move(pane.tabs[index]);
    pane.tabs.erase(pane.tabs.begin() + static_cast<ptrdiff_t>(index));
    targetIndex = std::min(targetIndex, pane.tabs.size());
    pane.tabs.insert(pane.tabs.begin() + static_cast<ptrdiff_t>(targetIndex), std::move(moved));

    if (pane.activeIndex.has_value()) {
        if (*pane.activeIndex == index) {
            pane.activeIndex = targetIndex;
        } else if (index < *pane.activeIndex && *pane.activeIndex <= targetIndex) {
            --(*pane.activeIndex);
        } else if (targetIndex <= *pane.activeIndex && *pane.activeIndex < index) {
            ++(*pane.activeIndex);
        }
    }

    RefreshTabStrip();
    ScheduleSessionSave();
    return true;
}

bool MainWindow::DuplicateTab(size_t index) {
    TabSession* src = TabAt(index);
    if (!src) return false;
    const size_t newIdx = OpenNewTab(src->CurrentPidl(), true, false);
    if (TabSession* dup = TabAt(newIdx)) {
        if (!src->CustomTitle().empty()) {
            dup->SetCustomTitle(src->CustomTitle());
        }
        if (src->HasTabColor()) {
            dup->SetTabColor(src->TabColor());
        }
        RefreshTabStrip();
        ScheduleSessionSave();
    }
    return true;
}

bool MainWindow::RenameTabAlias(size_t index) {
    TabSession* tab = TabAt(index);
    if (!tab) return false;
    auto res = ShowTextInputDialog(
        m_hwnd,
        Tr(L"设置标签别名", L"Set Tab Alias"),
        Tr(L"标签显示名称（留空恢复默认文件夹名）：", L"Tab display alias (empty to reset):"),
        tab->CustomTitle());
    if (!res.has_value()) return false;
    return SetTabAlias(index, *res);
}

bool MainWindow::SetTabAlias(size_t index, std::wstring alias) {
    TabSession* tab = TabAt(index);
    if (!tab) return false;
    tab->SetCustomTitle(std::move(alias));
    RefreshTabStrip();
    ScheduleSessionSave();
    return true;
}

bool MainWindow::SetTabColor(size_t index, std::optional<COLORREF> color) {
    TabSession* tab = TabAt(index);
    if (!tab) return false;
    if (color.has_value()) {
        tab->SetTabColor(*color);
    } else {
        tab->ClearTabColor();
    }
    RefreshTabStrip();
    ScheduleSessionSave();
    return true;
}

void MainWindow::CloseOtherTabs(size_t keepIndex) {
    auto& pane = ActivePane();
    if (keepIndex >= pane.tabs.size()) return;
    const uint64_t keepId = pane.tabs[keepIndex]->Id();

    for (size_t i = pane.tabs.size(); i-- > 0;) {
        if (i == keepIndex) continue;
        if (pane.tabs[i] && !pane.tabs[i]->IsPinned()) {
            if (pane.tabs[i]->CurrentPidl() && m_config.closed_tab_history_limit > 0) {
                if (static_cast<int>(m_closedTabs.size()) >= m_config.closed_tab_history_limit) {
                    m_closedTabs.pop_front();
                }
                m_closedTabs.push_back(ClosedTabEntry{
                    .pidl = ClonePidl(pane.tabs[i]->CurrentPidl()),
                    .title = pane.tabs[i]->DisplayTitle(),
                    .path = pane.tabs[i]->AddressPath(),
                });
            }
            pane.tabs[i]->Destroy();
            pane.tabs.erase(pane.tabs.begin() + static_cast<ptrdiff_t>(i));
        }
    }

    for (auto& t : pane.tabs) {
        if (t && t->Id() != keepId && t->IsVisible()) {
            t->SetVisible(false);
        }
    }

    for (size_t i = 0; i < pane.tabs.size(); ++i) {
        if (pane.tabs[i] && pane.tabs[i]->Id() == keepId) {
            pane.activeIndex.reset();
            SwitchToTab(i);
            break;
        }
    }
    ScheduleSessionSave();
}

void MainWindow::CloseTabsToRight(size_t index) {
    auto& pane = ActivePane();
    if (index >= pane.tabs.size()) return;
    const uint64_t activeId = ActiveTab() ? ActiveTab()->Id() : 0;

    for (size_t i = pane.tabs.size(); i-- > index + 1;) {
        if (pane.tabs[i] && !pane.tabs[i]->IsPinned()) {
            if (pane.tabs[i]->CurrentPidl() && m_config.closed_tab_history_limit > 0) {
                if (static_cast<int>(m_closedTabs.size()) >= m_config.closed_tab_history_limit) {
                    m_closedTabs.pop_front();
                }
                m_closedTabs.push_back(ClosedTabEntry{
                    .pidl = ClonePidl(pane.tabs[i]->CurrentPidl()),
                    .title = pane.tabs[i]->DisplayTitle(),
                    .path = pane.tabs[i]->AddressPath(),
                });
            }
            pane.tabs[i]->Destroy();
            pane.tabs.erase(pane.tabs.begin() + static_cast<ptrdiff_t>(i));
        }
    }

    bool foundActive = false;
    for (size_t i = 0; i < pane.tabs.size(); ++i) {
        if (pane.tabs[i] && pane.tabs[i]->Id() == activeId) {
            pane.activeIndex = i;
            foundActive = true;
            break;
        }
    }
    if (!foundActive && !pane.tabs.empty()) {
        pane.activeIndex.reset();
        SwitchToTab(std::min(index, pane.tabs.size() - 1));
    } else {
        RefreshTabStrip();
    }
    ScheduleSessionSave();
}

bool MainWindow::CopyTabPath(size_t index) const {
    const TabSession* tab = TabAt(index);
    if (!tab || tab->AddressPath().empty()) return false;
    return CopyTextToClipboard(m_hwnd, tab->AddressPath());
}

bool MainWindow::CopySelectedPathsOrCurrentFolder() const {
    const TabSession* active = ActiveTab();
    if (!active) return false;

    const std::vector<std::wstring> selected = active->SelectedItemPaths();
    if (!selected.empty()) {
        std::wstring joined;
        for (size_t i = 0; i < selected.size(); ++i) {
            if (i > 0) joined += L"\r\n";
            joined += selected[i];
        }
        return CopyTextToClipboard(m_hwnd, joined);
    }

    if (!active->AddressPath().empty()) {
        return CopyTextToClipboard(m_hwnd, active->AddressPath());
    }
    return false;
}

void MainWindow::ToggleSplitView() {
    m_quickSearch.Hide(false);
    m_commandPalette.Hide(false);

    if (!m_splitView) {
        m_splitView = true;
        if (m_panes[1].tabs.empty()) {
            PCIDLIST_ABSOLUTE seed = nullptr;
            if (auto* leftActive = PaneActiveTab(0)) {
                seed = leftActive->CurrentPidl();
            }
            const size_t rIdx = InsertTabInPane(1, seed, false);
            m_panes[1].activeIndex = rIdx;
        } else if (!m_panes[1].activeIndex.has_value()) {
            m_panes[1].activeIndex = 0;
        }

        m_navBar.SetSplitViewActive(true);
        LayoutChildren();

        if (auto* left = PaneActiveTab(0)) {
            if (!left->IsInitialized()) left->EnsureInitialized(m_hwnd, ComputePaneViewBounds(0));
            else left->SetBounds(ComputePaneViewBounds(0));
            left->SetVisible(true);
        }
        if (auto* right = PaneActiveTab(1)) {
            if (!right->IsInitialized()) right->EnsureInitialized(m_hwnd, ComputePaneViewBounds(1));
            else right->SetBounds(ComputePaneViewBounds(1));
            right->SetVisible(true);
        }
        SyncUiWithActiveTab();
        if (auto* active = ActiveTab()) active->FocusView();
    } else {
        if (auto* right = PaneActiveTab(1)) {
            right->SetVisible(false);
        }
        m_pendingRightNavPidl.reset();
        m_splitView = false;
        m_activePane = 0;
        m_backBuffer.Reset();
        m_navBar.SetSplitViewActive(false);
        LayoutChildren();
        SyncUiWithActiveTab();
        if (auto* left = PaneActiveTab(0)) {
            left->FocusView();
        }
    }
    ScheduleSessionSave();
}

void MainWindow::SetActivePane(int paneIndex) {
    if (!m_splitView) return;
    paneIndex = std::clamp(paneIndex, 0, 1);
    if (m_activePane == paneIndex) return;
    m_activePane = paneIndex;
    m_quickSearch.Hide(false);
    SyncUiWithActiveTab();
    if (auto* active = ActiveTab()) {
        active->FocusView();
    }
    if (m_hwnd && IsWindow(m_hwnd)) {
        InvalidateRect(m_hwnd, &m_paneHeaderRect[0], FALSE);
        InvalidateRect(m_hwnd, &m_paneHeaderRect[1], FALSE);
    }
    ScheduleSessionSave();
}

size_t MainWindow::PaneTabCount(int paneIndex) const noexcept {
    if (paneIndex < 0 || paneIndex > 1) return 0;
    return m_panes[paneIndex].tabs.size();
}

TabSession* MainWindow::PaneActiveTab(int paneIndex) const noexcept {
    if (paneIndex < 0 || paneIndex > 1) return nullptr;
    const auto& pane = m_panes[paneIndex];
    if (!pane.activeIndex.has_value() || *pane.activeIndex >= pane.tabs.size()) {
        return nullptr;
    }
    return pane.tabs[*pane.activeIndex].get();
}

bool MainWindow::TransferSelectedToOppositePane(bool move, bool silent) {
    if (!m_splitView) return false;
    TabSession* src = PaneActiveTab(m_activePane);
    TabSession* dst = PaneActiveTab(1 - m_activePane);
    if (!src || !dst) return false;

    const std::vector<std::wstring> selected = src->SelectedItemPaths();
    const std::wstring dstDir = dst->CurrentFileSystemPath();
    if (selected.empty() || dstDir.empty()) return false;

    const bool ok = TransferFilesToFolder(m_hwnd, selected, dstDir, move, silent);
    if (ok) {
        if (move) {
            src->Refresh();
        }
        dst->Refresh();
    }
    return ok;
}

bool MainWindow::SyncOppositePaneToActive() {
    TabSession* active = ActiveTab();
    if (!active || !active->CurrentPidl()) return false;
    UniquePidl pidl = ClonePidl(active->CurrentPidl());
    if (!pidl) return false;

    const int srcPane = m_splitView ? m_activePane : 0;
    if (!m_splitView) {
        ToggleSplitView();
    }
    const int oppPane = 1 - srcPane;
    TabSession* opp = PaneActiveTab(oppPane);
    if (!opp) return false;
    if (!opp->IsInitialized()) {
        opp->EnsureInitialized(m_hwnd, ComputePaneViewBounds(oppPane));
    }
    opp->SetVisible(true);
    const bool ok = opp->NavigateToPidl(pidl.get());
    SyncUiWithActiveTab();
    ScheduleSessionSave();
    return ok;
}

bool MainWindow::SwapPanesFolders() {
    if (!m_splitView) return false;
    TabSession* left = PaneActiveTab(0);
    TabSession* right = PaneActiveTab(1);
    if (!left || !right || !left->CurrentPidl() || !right->CurrentPidl()) return false;

    UniquePidl lp = ClonePidl(left->CurrentPidl());
    UniquePidl rp = ClonePidl(right->CurrentPidl());
    if (!lp || !rp) return false;

    if (!left->IsInitialized()) left->EnsureInitialized(m_hwnd, ComputePaneViewBounds(0));
    if (!right->IsInitialized()) right->EnsureInitialized(m_hwnd, ComputePaneViewBounds(1));
    left->SetVisible(true);
    right->SetVisible(true);

    const bool ok1 = left->NavigateToPidl(rp.get());
    const bool ok2 = right->NavigateToPidl(lp.get());
    SyncUiWithActiveTab();
    ScheduleSessionSave();
    return ok1 && ok2;
}

bool MainWindow::OpenSelectedOrCurrentInOppositePane() {
    TabSession* src = ActiveTab();
    if (!src) return false;

    UniquePidl targetPidl;
    const std::vector<std::wstring> selected = src->SelectedItemPaths();
    if (!selected.empty()) {
        const DWORD attrs = GetFileAttributesW(selected.front().c_str());
        if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            targetPidl = ParsePathToPidl(selected.front());
        }
    }
    if (!targetPidl && src->CurrentPidl()) {
        targetPidl = ClonePidl(src->CurrentPidl());
    }
    if (!targetPidl) return false;

    if (!m_splitView) {
        ToggleSplitView();
        if (auto* opp = PaneActiveTab(1)) {
            if (!opp->IsInitialized()) {
                opp->EnsureInitialized(m_hwnd, ComputePaneViewBounds(1));
            }
            opp->SetVisible(true);
            opp->NavigateToPidl(targetPidl.get());
        }
        SyncUiWithActiveTab();
        ScheduleSessionSave();
        return true;
    }

    const int oppPane = 1 - m_activePane;
    const size_t idx = InsertTabInPane(oppPane, targetPidl.get(), false);
    if (auto* tab = m_panes[oppPane].tabs[idx].get()) {
        if (!tab->IsInitialized()) {
            tab->EnsureInitialized(m_hwnd, ComputePaneViewBounds(oppPane));
        }
    }
    return SwitchToTabInPane(oppPane, idx, false);
}

void MainWindow::ApplyPaneVisibilityToAllTabs() {
    for (int p = 0; p < 2; ++p) {
        const PaneVisibilityConfig vis = CurrentPaneVisibility(p);
        const RECT bounds = ComputePaneViewBounds(p);
        for (auto& tab : m_panes[p].tabs) {
            if (tab) {
                tab->ApplyPaneVisibility(vis, m_hwnd, bounds);
            }
        }
    }
}

void MainWindow::ToggleBookmarkBar() {
    m_config.show_bookmark_bar = !m_config.show_bookmark_bar;
    LayoutChildren();
    if (!m_configPath.empty()) SaveAppConfigAtomic(m_configPath, m_config);
}

void MainWindow::ToggleStatusBar() {
    m_config.show_status_bar = !m_config.show_status_bar;
    ApplyPaneVisibilityToAllTabs();
    if (!m_configPath.empty()) SaveAppConfigAtomic(m_configPath, m_config);
}

void MainWindow::ToggleNavPane() {
    m_config.show_nav_pane = !m_config.show_nav_pane;
    ApplyPaneVisibilityToAllTabs();
    if (!m_configPath.empty()) SaveAppConfigAtomic(m_configPath, m_config);
}

void MainWindow::TogglePreviewPane() {
    m_config.show_preview_pane = !m_config.show_preview_pane;
    ApplyPaneVisibilityToAllTabs();
    if (!m_configPath.empty()) SaveAppConfigAtomic(m_configPath, m_config);
}

void MainWindow::ToggleDetailsPane() {
    m_config.show_details_pane = !m_config.show_details_pane;
    ApplyPaneVisibilityToAllTabs();
    if (!m_configPath.empty()) SaveAppConfigAtomic(m_configPath, m_config);
}

void MainWindow::ToggleCurrentFolderBookmark() {
    TabSession* active = ActiveTab();
    if (!active || active->AddressPath().empty()) return;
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
    if (!active) return false;
    InvalidateQuickSearchCache();
    return active->CreateNewFolder(outCreatedPath);
}

bool MainWindow::SaveCurrentAsWorkspace(const std::wstring& name) {
    if (name.empty()) return false;
    WorkspaceProfile prof;
    prof.name = name;
    prof.session = BuildSessionState();
    prof.session.window.valid = false;

    bool replaced = false;
    for (auto& w : m_workspaces) {
        if (_wcsicmp(w.name.c_str(), name.c_str()) == 0) {
            w.session = std::move(prof.session);
            replaced = true;
            break;
        }
    }
    if (!replaced) {
        m_workspaces.push_back(std::move(prof));
    }
    m_activeWorkspaceName = name;
    if (!m_workspacesPath.empty()) {
        SaveWorkspacesAtomic(m_workspacesPath, m_workspaces);
    }
    SyncUiWithActiveTab();
    return true;
}

bool MainWindow::SwitchToWorkspace(const std::wstring& name) {
    for (const auto& w : m_workspaces) {
        if (_wcsicmp(w.name.c_str(), name.c_str()) == 0) {
            if (w.session.tabs.empty()) return false;
            m_activeWorkspaceName = w.name;
            ApplySessionState(w.session, false);
            ScheduleSessionSave();
            return true;
        }
    }
    return false;
}

bool MainWindow::DeleteWorkspace(const std::wstring& name) {
    for (auto it = m_workspaces.begin(); it != m_workspaces.end(); ++it) {
        if (_wcsicmp(it->name.c_str(), name.c_str()) == 0) {
            if (_wcsicmp(m_activeWorkspaceName.c_str(), it->name.c_str()) == 0) {
                m_activeWorkspaceName.clear();
            }
            m_workspaces.erase(it);
            if (!m_workspacesPath.empty()) {
                SaveWorkspacesAtomic(m_workspacesPath, m_workspaces);
            }
            SyncUiWithActiveTab();
            return true;
        }
    }
    return false;
}

void MainWindow::SyncActiveWorkspaceIfNeeded(const SessionState& snapshot, bool async) {
    if (!m_config.auto_sync_active_workspace || m_activeWorkspaceName.empty()) {
        return;
    }
    for (auto& w : m_workspaces) {
        if (_wcsicmp(w.name.c_str(), m_activeWorkspaceName.c_str()) == 0) {
            w.session = snapshot;
            w.session.window.valid = false;
            if (!m_workspacesPath.empty()) {
                if (async) {
                    std::lock_guard<std::mutex> lock(m_sessionMutex);
                    EnsureSessionWorkerStarted();
                    m_pendingWorkspacesSave = m_workspaces;
                } else {
                    std::lock_guard<std::mutex> lock(m_sessionMutex);
                    SaveWorkspacesAtomic(m_workspacesPath, m_workspaces);
                }
            }
            return;
        }
    }
}

void MainWindow::TrimWorkingSet() noexcept {
    SetProcessWorkingSetSizeEx(
        GetCurrentProcess(),
        static_cast<SIZE_T>(-1),
        static_cast<SIZE_T>(-1),
        0);
}

void MainWindow::UpdateIdleHibernateTimer() {
    if (!m_hwnd || !IsWindow(m_hwnd)) return;
    if (m_config.idle_tab_hibernate_seconds > 0 && IsWindowVisible(m_hwnd)) {
        SetTimer(m_hwnd, kIdleHibernateTimerId, kIdleHibernateCheckMs, nullptr);
    } else {
        KillTimer(m_hwnd, kIdleHibernateTimerId);
    }
}

void MainWindow::ArmTrayHibernateTimer() {
    if (!m_hwnd || !IsWindow(m_hwnd)) return;
    KillTimer(m_hwnd, kTrayHibernateTimerId);
    if (m_config.tray_hibernate_delay_seconds == 0) {
        HibernateForTray();
    } else if (m_config.tray_hibernate_delay_seconds > 0) {
        SetTimer(
            m_hwnd,
            kTrayHibernateTimerId,
            static_cast<UINT>(m_config.tray_hibernate_delay_seconds) * 1000U,
            nullptr);
    }
}

size_t MainWindow::HibernateIdleTabs(ULONGLONG idleThresholdMs) {
    const ULONGLONG now = GetTickCount64();
    if (!m_qsCache.folderKey.empty() &&
        (m_qsCache.cacheTick == 0 || (now - m_qsCache.cacheTick) > kQsCacheTtlMs)) {
        InvalidateQuickSearchCache();
    }

    size_t hibernated = 0;
    for (int p = 0; p < 2; ++p) {
        const auto& pane = m_panes[p];
        const bool isActivePaneProtected = (p == 0 || m_splitView);
        for (size_t i = 0; i < pane.tabs.size(); ++i) {
            TabSession* t = pane.tabs[i].get();
            if (!t || !t->IsInitialized()) continue;
            const bool isPaneActive = isActivePaneProtected &&
                                      pane.activeIndex.has_value() &&
                                      i == *pane.activeIndex;
            if (isPaneActive || t->IsPinned()) continue;
            if (now >= t->LastAccessTick() && (now - t->LastAccessTick()) >= idleThresholdMs) {
                t->Hibernate();
                ++hibernated;
            }
        }
    }
    return hibernated;
}

size_t MainWindow::HibernateForTray() {
    const int keepPane = m_splitView ? m_activePane : 0;
    size_t hibernated = 0;
    for (int p = 0; p < 2; ++p) {
        const auto& pane = m_panes[p];
        for (size_t i = 0; i < pane.tabs.size(); ++i) {
            TabSession* t = pane.tabs[i].get();
            if (!t || !t->IsInitialized()) continue;
            const bool keepSingleActive = (p == keepPane) &&
                                          pane.activeIndex.has_value() &&
                                          i == *pane.activeIndex;
            if (!keepSingleActive) {
                t->Hibernate();
                ++hibernated;
            }
        }
    }

    InvalidateQuickSearchCache();
    m_folderSizeCalc.Cancel();
    m_folderSizeTabId = 0;
    m_folderSizePath.clear();
    m_folderSizePanel.SetVisible(false);
    m_quickSearch.ReleaseMemory();
    m_commandPalette.Hide(false);
    m_bookmarkMenu.DismissAll();
    m_tabStrip.ReleaseBackBuffer();
    m_navBar.ReleaseBackBuffer();
    m_bookmarkBar.ReleaseBackBuffer();
    m_backBuffer.Reset();
    m_iconCache.TrimToEntries(64);
    UpdateIdleHibernateTimer();
    TrimWorkingSet();
    return hibernated;
}

size_t MainWindow::ValidateTabsAndRecoverInvalidPaths() {
    size_t recovered = 0;
    for (int p = 0; p < 2; ++p) {
        auto& pane = m_panes[p];
        for (size_t i = 0; i < pane.tabs.size(); ++i) {
            TabSession* t = pane.tabs[i].get();
            if (!t) continue;
            const std::wstring fsPath = t->CurrentFileSystemPath();
            if (fsPath.empty()) continue;
            const DWORD attrs = GetFileAttributesW(fsPath.c_str());
            if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                continue;
            }
            if (UniquePidl fallback = ResolveRecoveryPidlForMissingPath(fsPath)) {
                t->NavigateToPidl(fallback.get());
                ++recovered;
            }
        }
    }
    if (recovered > 0) {
        SyncUiWithActiveTab();
        ScheduleSessionSave();
    }
    return recovered;
}

void MainWindow::RequestExitApplication() {
    m_forceQuit = true;
    if (m_hwnd && IsWindow(m_hwnd)) {
        PostMessageW(m_hwnd, WM_CLOSE, 0, 0);
    }
}

void MainWindow::RecordRecentLocation(const std::wstring& title, const std::wstring& path) {
    if (path.empty()) return;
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
    if (!active) return;

    const auto& hist = active->History();
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    constexpr UINT kHistCmdBase = 1000;
    constexpr UINT kRecentCmdBase = 2000;

    if (!hist.empty()) {
        for (size_t idx = hist.size(); idx-- > 0;) {
            const auto& item = hist[idx];
            const std::wstring baseTitle = item.title.empty() ? item.path : item.title;
            size_t dupCount = 0;
            for (const auto& other : hist) {
                const std::wstring otherTitle = other.title.empty() ? other.path : other.title;
                if (_wcsicmp(baseTitle.c_str(), otherTitle.c_str()) == 0) ++dupCount;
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
        if (inHist) continue;
        if (extraPaths.empty()) {
            if (!hist.empty()) AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu, MF_STRING | MF_GRAYED | MF_DISABLED, 0,
                        Tr(L"最近访问的其他位置", L"Other Recent Locations"));
        }
        const UINT cmdId = kRecentCmdBase + static_cast<UINT>(extraPaths.size());
        extraPaths.push_back(recent.path);
        std::wstring label = recent.title.empty() ? recent.path : recent.title;
        if (!recent.path.empty() && _wcsicmp(label.c_str(), recent.path.c_str()) != 0) {
            label += L" (" + recent.path + L")";
        }
        AppendMenuW(menu, MF_STRING, cmdId, EscapeMenuLabel(label).c_str());
        if (extraPaths.size() >= 10) break;
    }

    if (GetMenuItemCount(menu) == 0) {
        DestroyMenu(menu);
        return;
    }

    const UINT cmd = TrackPopupMenu(
        menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTBUTTON,
        screenPt.x, screenPt.y, 0, m_hwnd, nullptr);
    DestroyMenu(menu);

    if (cmd >= kHistCmdBase && cmd < kHistCmdBase + static_cast<UINT>(hist.size())) {
        const size_t targetIdx = static_cast<size_t>(cmd - kHistCmdBase);
        if (active->NavigateToHistoryIndex(targetIdx)) active->FocusView();
    } else if (cmd >= kRecentCmdBase && cmd < kRecentCmdBase + static_cast<UINT>(extraPaths.size())) {
        const std::wstring& targetPath = extraPaths[cmd - kRecentCmdBase];
        if (active->NavigateToPath(targetPath)) active->FocusView();
    }
}

void MainWindow::ShowTabListMenu(POINT screenPt) {
    const auto& pane = ActivePane();
    if (pane.tabs.empty()) return;

    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    for (size_t i = 0; i < pane.tabs.size(); ++i) {
        const auto* t = pane.tabs[i].get();
        std::wstring label = t ? t->DisplayTitle() : L"Tab";
        if (t && !t->AddressPath().empty() && _wcsicmp(label.c_str(), t->AddressPath().c_str()) != 0) {
            label += L" (" + t->AddressPath() + L")";
        }
        UINT flags = MF_STRING;
        if (pane.activeIndex.has_value() && *pane.activeIndex == i) {
            flags |= MF_CHECKED;
        }
        AppendMenuW(menu, flags, static_cast<UINT_PTR>(i + 1), EscapeMenuLabel(label).c_str());
    }
    const UINT cmd = TrackPopupMenu(
        menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTALIGN | TPM_LEFTBUTTON,
        screenPt.x, screenPt.y, 0, m_hwnd, nullptr);
    DestroyMenu(menu);
    if (cmd > 0 && cmd <= pane.tabs.size()) {
        SwitchToTab(cmd - 1);
    }
}

void MainWindow::EnforceMaxLiveTabs() {
    if (m_config.max_live_tabs <= 0) return;
    const size_t limit = static_cast<size_t>(m_config.max_live_tabs);

    struct Candidate {
        int pane;
        size_t idx;
        ULONGLONG tick;
    };
    std::vector<Candidate> candidates;
    size_t liveCount = 0;

    for (int p = 0; p < 2; ++p) {
        const auto& pane = m_panes[p];
        const bool isActivePaneTabProtected = (p == 0 || m_splitView);
        for (size_t i = 0; i < pane.tabs.size(); ++i) {
            const auto* t = pane.tabs[i].get();
            if (!t || !t->IsInitialized()) continue;
            ++liveCount;
            const bool isPaneActive = isActivePaneTabProtected &&
                                      pane.activeIndex.has_value() &&
                                      i == *pane.activeIndex;
            if (!isPaneActive && !t->IsPinned()) {
                candidates.push_back({p, i, t->LastAccessTick()});
            }
        }
    }

    if (liveCount <= limit || candidates.empty()) return;

    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        return a.tick < b.tick;
    });

    size_t toHibernate = liveCount - limit;
    for (const auto& c : candidates) {
        if (toHibernate == 0) break;
        if (m_panes[c.pane].tabs[c.idx] && m_panes[c.pane].tabs[c.idx]->IsInitialized()) {
            m_panes[c.pane].tabs[c.idx]->Hibernate();
            --toHibernate;
        }
    }
}

void MainWindow::LaunchTerminalInFolder(const std::wstring& cwd, const std::wstring& tool) {
    const wchar_t* dirPtr = cwd.empty() ? nullptr : cwd.c_str();
    if (tool == L"code") {
        const std::wstring arg = cwd.empty() ? L"" : QuoteWindowsArg(cwd);
        HINSTANCE res = ShellExecuteW(m_hwnd, L"open", L"code.cmd",
                                      arg.empty() ? nullptr : arg.c_str(), dirPtr, SW_HIDE);
        if (reinterpret_cast<INT_PTR>(res) <= 32) {
            ShellExecuteW(m_hwnd, L"open", L"code",
                          arg.empty() ? nullptr : arg.c_str(), dirPtr, SW_SHOWNORMAL);
        }
        return;
    }
    if (tool == L"wt") {
        const std::wstring arg = cwd.empty() ? L"" : (L"-d " + QuoteWindowsArg(cwd));
        ShellExecuteW(m_hwnd, L"open", L"wt.exe", arg.empty() ? nullptr : arg.c_str(), dirPtr, SW_SHOWNORMAL);
        return;
    }
    if (tool == L"powershell") {
        ShellExecuteW(m_hwnd, L"open", L"powershell.exe", nullptr, dirPtr, SW_SHOWNORMAL);
        return;
    }
    if (tool == L"pwsh") {
        ShellExecuteW(m_hwnd, L"open", L"pwsh.exe", nullptr, dirPtr, SW_SHOWNORMAL);
        return;
    }
    if (tool == L"wsl") {
        ShellExecuteW(m_hwnd, L"open", L"wsl.exe", nullptr, dirPtr, SW_SHOWNORMAL);
        return;
    }
    ShellExecuteW(m_hwnd, L"open", L"cmd.exe", nullptr, dirPtr, SW_SHOWNORMAL);
}

bool MainWindow::TryHandleAddressCommand(std::wstring_view input) {
    std::wstring_view trimmed = input;
    while (!trimmed.empty() && std::iswspace(trimmed.front())) trimmed.remove_prefix(1);
    while (!trimmed.empty() && std::iswspace(trimmed.back())) trimmed.remove_suffix(1);
    if (trimmed.empty()) return false;

    const size_t spacePos = trimmed.find_first_of(L" \t");
    const std::wstring cmd = ToLowerTrimmed(spacePos == std::wstring_view::npos ? trimmed : trimmed.substr(0, spacePos));
    std::wstring args;
    if (spacePos != std::wstring_view::npos) {
        std::wstring_view rest = trimmed.substr(spacePos + 1);
        while (!rest.empty() && std::iswspace(rest.front())) rest.remove_prefix(1);
        args.assign(rest);
    }

    const std::wstring cwd = GetActiveFolderFileSystemPath();
    const wchar_t* dirPtr = cwd.empty() ? nullptr : cwd.c_str();

    // Check configured address aliases first
    for (const auto& [alias, target] : m_config.address_aliases) {
        if (ToLowerTrimmed(alias) == cmd && !target.empty()) {
            std::wstring resolved = target;
            size_t ph = resolved.find(L"{cwd}");
            while (ph != std::wstring::npos) {
                resolved.replace(ph, 5, cwd);
                ph = resolved.find(L"{cwd}", ph + cwd.size());
            }
            ShellExecuteW(m_hwnd, L"open", resolved.c_str(),
                          args.empty() ? nullptr : args.c_str(), dirPtr, SW_SHOWNORMAL);
            if (auto* t = ActiveTab()) {
                m_navBar.SetPath(t->AddressPath(), t->Title());
                t->FocusView();
            }
            return true;
        }
    }

    bool handled = false;
    if (cmd == L"cmd" || cmd == L"powershell" || cmd == L"pwsh" || cmd == L"wsl" || cmd == L"bash") {
        const wchar_t* exe = L"cmd.exe";
        if (cmd == L"powershell") exe = L"powershell.exe";
        else if (cmd == L"pwsh") exe = L"pwsh.exe";
        else if (cmd == L"wsl") exe = L"wsl.exe";
        else if (cmd == L"bash") exe = L"bash.exe";
        ShellExecuteW(m_hwnd, L"open", exe, args.empty() ? nullptr : args.c_str(), dirPtr, SW_SHOWNORMAL);
        handled = true;
    } else if (cmd == L"wt") {
        const std::wstring wtArgs = !args.empty() ? args : (cwd.empty() ? L"" : (L"-d " + QuoteWindowsArg(cwd)));
        ShellExecuteW(m_hwnd, L"open", L"wt.exe", wtArgs.empty() ? nullptr : wtArgs.c_str(), dirPtr, SW_SHOWNORMAL);
        handled = true;
    } else if (cmd == L"code") {
        const std::wstring codeArgs = !args.empty() ? args : (cwd.empty() ? L"" : QuoteWindowsArg(cwd));
        HINSTANCE res = ShellExecuteW(m_hwnd, L"open", L"code.cmd",
                                      codeArgs.empty() ? nullptr : codeArgs.c_str(), dirPtr, SW_HIDE);
        if (reinterpret_cast<INT_PTR>(res) <= 32) {
            ShellExecuteW(m_hwnd, L"open", L"code",
                          codeArgs.empty() ? nullptr : codeArgs.c_str(), dirPtr, SW_SHOWNORMAL);
        }
        handled = true;
    }

    if (handled) {
        if (auto* t = ActiveTab()) {
            m_navBar.SetPath(t->AddressPath(), t->Title());
            t->FocusView();
        }
    }
    return handled;
}

bool MainWindow::HandleTabTearOffOrMerge(size_t tabIndex, POINT screenPt) {
    TabSession* tab = TabAt(tabIndex);
    if (!tab || !m_tabStrip.Hwnd()) return false;

    RECT stripRc{};
    GetWindowRect(m_tabStrip.Hwnd(), &stripRc);
    if (screenPt.y >= stripRc.top - Scale(36) && screenPt.y <= stripRc.bottom + Scale(44)) {
        return false;
    }

    std::wstring path = tab->AddressPath();
    if (tab->CurrentPidl()) {
        if (auto p = GetDisplayNameFromPidl(tab->CurrentPidl(), SIGDN_DESKTOPABSOLUTEPARSING); !p.empty()) {
            path = std::move(p);
        }
    }

    HWND under = WindowFromPoint(screenPt);
    HWND targetRoot = under ? GetAncestor(under, GA_ROOT) : nullptr;
    if (targetRoot && targetRoot != m_hwnd && IsWindow(targetRoot)) {
        wchar_t cls[64]{};
        if (GetClassNameW(targetRoot, cls, static_cast<int>(std::size(cls))) > 0 &&
            wcscmp(cls, kMainWindowClassName) == 0) {
            DWORD targetPid = 0;
            GetWindowThreadProcessId(targetRoot, &targetPid);
            if (targetPid != 0) {
                nlohmann::json req = {
                    {"cmd", "open_folder"},
                    {"path", WideToUtf8Str(path)},
                    {"new_tab", true},
                    {"activate", true},
                };
                std::string resp;
                if (IpcServer::SendCommandToPipe(IpcServer::BuildProcessPipeName(targetPid), req.dump(), &resp, 1500)) {
                    CloseTab(tabIndex);
                    return true;
                }
            }
        }
    }

    if (TabCount() > 1 && !path.empty()) {
        wchar_t exeBuf[MAX_PATH]{};
        const DWORD len = GetModuleFileNameW(nullptr, exeBuf, MAX_PATH);
        if (len > 0 && len < MAX_PATH) {
            const std::wstring arg = L"--new-instance " + QuoteWindowsArg(path);
            HINSTANCE res = ShellExecuteW(m_hwnd, L"open", exeBuf, arg.c_str(), nullptr, SW_SHOWNORMAL);
            if (reinterpret_cast<INT_PTR>(res) > 32) {
                CloseTab(tabIndex);
                return true;
            }
        }
    }
    return false;
}

void MainWindow::ShowTabContextMenu(size_t index, POINT screenPt) {
    TabSession* tab = TabAt(index);
    if (!tab) return;

    enum TabCmd : UINT {
        kPin = 1,
        kDuplicate = 2,
        kAlias = 3,
        kCopyPath = 4,
        kOpenTerminal = 5,
        kOpenCode = 6,
        kOpenExplorer = 7,
        kCloseOthers = 8,
        kCloseRight = 9,
        kReopenClosed = 10,
        kClose = 11,
        kFolderSizes = 12,
        kColorNone = 20,
        kColorBlue = 21,
        kColorGreen = 22,
        kColorOrange = 23,
        kColorRed = 24,
        kColorPurple = 25,
        kColorTeal = 26,
    };

    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    HMENU colorMenu = CreatePopupMenu();
    AppendMenuW(colorMenu, MF_STRING, kColorNone, Tr(L"无颜色", L"None"));
    AppendMenuW(colorMenu, MF_STRING, kColorBlue, Tr(L"蓝色", L"Blue"));
    AppendMenuW(colorMenu, MF_STRING, kColorGreen, Tr(L"绿色", L"Green"));
    AppendMenuW(colorMenu, MF_STRING, kColorOrange, Tr(L"橙色", L"Orange"));
    AppendMenuW(colorMenu, MF_STRING, kColorRed, Tr(L"红色", L"Red"));
    AppendMenuW(colorMenu, MF_STRING, kColorPurple, Tr(L"紫色", L"Purple"));
    AppendMenuW(colorMenu, MF_STRING, kColorTeal, Tr(L"青色", L"Teal"));

    AppendMenuW(menu, MF_STRING, kPin,
                tab->IsPinned() ? Tr(L"取消锁定标签", L"Unpin Tab") : Tr(L"锁定标签", L"Pin Tab"));
    AppendMenuW(menu, MF_STRING | (tab->FolderSizesEnabled() ? MF_CHECKED : 0), kFolderSizes,
                Tr(L"计算当前标签子目录大小 (Alt+Shift+Z)", L"Calculate Subfolder Sizes (Alt+Shift+Z)"));
    AppendMenuW(menu, MF_STRING, kDuplicate, Tr(L"复制标签页 (Ctrl+Shift+K)", L"Duplicate Tab (Ctrl+Shift+K)"));
    AppendMenuW(menu, MF_STRING, kAlias, Tr(L"设置别名...", L"Set Alias..."));
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(colorMenu), Tr(L"标签颜色", L"Tab Color"));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCopyPath, Tr(L"复制路径", L"Copy Path"));

    const std::wstring fsPath = tab->CurrentFileSystemPath();
    const UINT fsFlags = fsPath.empty() ? (MF_STRING | MF_GRAYED) : MF_STRING;
    AppendMenuW(menu, fsFlags, kOpenTerminal, Tr(L"在此处打开终端", L"Open Terminal Here"));
    AppendMenuW(menu, fsFlags, kOpenCode, Tr(L"用 VS Code 打开", L"Open in VS Code"));
    AppendMenuW(fsFlags ? menu : menu, fsFlags, kOpenExplorer, Tr(L"在系统资源管理器中打开", L"Open in Windows Explorer"));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCloseOthers, Tr(L"关闭其他标签", L"Close Other Tabs"));
    AppendMenuW(menu, MF_STRING, kCloseRight, Tr(L"关闭右侧标签", L"Close Tabs to the Right"));
    AppendMenuW(
        menu,
        MF_STRING | (m_closedTabs.empty() ? MF_GRAYED : 0),
        kReopenClosed,
        Tr(L"重新打开已关闭标签", L"Reopen Closed Tab"));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kClose, Tr(L"关闭标签", L"Close Tab"));

    const UINT cmd = TrackPopupMenu(
        menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
        screenPt.x, screenPt.y, 0, m_hwnd, nullptr);
    DestroyMenu(menu);

    switch (cmd) {
    case kPin: TogglePinTab(index); break;
    case kFolderSizes:
        if (TabSession* t = TabAt(index)) {
            t->SetFolderSizesEnabled(!t->FolderSizesEnabled());
            if (ActiveTab() == t) {
                m_navBar.SetFolderSizesActive(t->FolderSizesEnabled());
                SyncFolderSizePanel(t->FolderSizesEnabled());
            }
        }
        break;
    case kDuplicate: DuplicateTab(index); break;
    case kAlias: RenameTabAlias(index); break;
    case kColorNone: SetTabColor(index, std::nullopt); break;
    case kColorBlue: SetTabColor(index, RGB(0, 120, 212)); break;
    case kColorGreen: SetTabColor(index, RGB(16, 124, 16)); break;
    case kColorOrange: SetTabColor(index, RGB(216, 59, 1)); break;
    case kColorRed: SetTabColor(index, RGB(232, 17, 35)); break;
    case kColorPurple: SetTabColor(index, RGB(135, 100, 184)); break;
    case kColorTeal: SetTabColor(index, RGB(0, 130, 114)); break;
    case kCopyPath: CopyTabPath(index); break;
    case kOpenTerminal:
        if (!fsPath.empty()) LaunchTerminalInFolder(fsPath, L"cmd");
        break;
    case kOpenCode:
        if (!fsPath.empty()) LaunchTerminalInFolder(fsPath, L"code");
        break;
    case kOpenExplorer:
        if (!fsPath.empty()) {
            const std::wstring quoted = QuoteWindowsArg(fsPath);
            ShellExecuteW(m_hwnd, L"open", L"explorer.exe", quoted.c_str(), nullptr, SW_SHOWNORMAL);
        }
        break;
    case kCloseOthers: CloseOtherTabs(index); break;
    case kCloseRight: CloseTabsToRight(index); break;
    case kReopenClosed: ReopenClosedTab(); break;
    case kClose: CloseTab(index); break;
    default: break;
    }
}

void MainWindow::ShowSettingsMenu(POINT screenPt) {
    enum SettingsCmd : UINT {
        kOpenSettingsPage = 100,
        kCommandPalette = 101,
        kBookmarkBar = 102,
        kStatusBar = 103,
        kNavPane = 104,
        kPreviewPane = 105,
        kDetailsPane = 106,
        kSplitView = 107,
        kSaveWorkspace = 120,
        kToggleAutoSyncWorkspace = 121,
        kDblClickGoUp = 130,
        kDblClickTabNew = 131,
        kRestoreSession = 132,
        kCloseToTray = 133,
        kTakeoverFolder = 140,
        kInterceptWinE = 141,
        kStartWithWin = 142,
        kImportOneCommander = 150,
        kOpenDataDir = 151,
        kExitApp = 152,
        kWorkspaceSwitchBase = 1000,
        kWorkspaceDeleteBase = 2000,
    };

    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    auto flags = [](bool checked) -> UINT {
        return MF_STRING | (checked ? MF_CHECKED : MF_UNCHECKED);
    };

    AppendMenuW(menu, MF_STRING, kOpenSettingsPage, Tr(L"设置...", L"Settings..."));
    AppendMenuW(menu, MF_STRING, kCommandPalette, Tr(L"命令面板 (Ctrl+Shift+P)", L"Command Palette (Ctrl+Shift+P)"));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    HMENU panesMenu = CreatePopupMenu();
    AppendMenuW(panesMenu, flags(m_config.show_bookmark_bar), kBookmarkBar, Tr(L"书签栏 (Ctrl+Shift+B)", L"Bookmark Bar (Ctrl+Shift+B)"));
    AppendMenuW(panesMenu, flags(m_config.show_status_bar), kStatusBar, Tr(L"底部状态栏", L"Status Bar"));
    AppendMenuW(panesMenu, flags(m_config.show_nav_pane), kNavPane, Tr(L"左侧导航窗格 (Ctrl+Shift+E)", L"Navigation Pane (Ctrl+Shift+E)"));
    AppendMenuW(panesMenu, flags(m_config.show_preview_pane), kPreviewPane, Tr(L"预览窗格 (Alt+P)", L"Preview Pane (Alt+P)"));
    AppendMenuW(panesMenu, flags(m_config.show_details_pane), kDetailsPane, Tr(L"详细信息窗格 (Alt+Shift+P)", L"Details Pane (Alt+Shift+P)"));
    AppendMenuW(panesMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(panesMenu, flags(m_splitView), kSplitView, Tr(L"双栏分屏视图 (F3)", L"Dual Pane Split View (F3)"));
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(panesMenu), Tr(L"视图与窗格", L"View & Panes"));

    HMENU wsMenu = CreatePopupMenu();
    AppendMenuW(wsMenu, MF_STRING, kSaveWorkspace, Tr(L"保存当前会话为工作区...", L"Save Current as Workspace..."));
    AppendMenuW(wsMenu, flags(m_config.auto_sync_active_workspace), kToggleAutoSyncWorkspace,
                Tr(L"自动同步当前工作区", L"Auto-sync Active Workspace"));
    if (!m_workspaces.empty()) {
        AppendMenuW(wsMenu, MF_SEPARATOR, 0, nullptr);
        for (size_t i = 0; i < m_workspaces.size() && i < 50; ++i) {
            const bool isCurrentWs = !m_activeWorkspaceName.empty() &&
                                     _wcsicmp(m_activeWorkspaceName.c_str(), m_workspaces[i].name.c_str()) == 0;
            AppendMenuW(wsMenu, flags(isCurrentWs), kWorkspaceSwitchBase + static_cast<UINT>(i),
                        EscapeMenuLabel(m_workspaces[i].name).c_str());
        }
        AppendMenuW(wsMenu, MF_SEPARATOR, 0, nullptr);
        HMENU delMenu = CreatePopupMenu();
        for (size_t i = 0; i < m_workspaces.size() && i < 50; ++i) {
            AppendMenuW(delMenu, MF_STRING, kWorkspaceDeleteBase + static_cast<UINT>(i),
                        EscapeMenuLabel(m_workspaces[i].name).c_str());
        }
        AppendMenuW(wsMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(delMenu), Tr(L"删除工作区", L"Delete Workspace"));
    }
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(wsMenu), Tr(L"工作区", L"Workspaces"));

    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, flags(m_config.double_click_blank_go_up), kDblClickGoUp, Tr(L"双击空白返回上一级", L"Double-click blank to go up"));
    AppendMenuW(menu, flags(m_config.double_click_tabbar_new_tab), kDblClickTabNew, Tr(L"双击标签栏空白新建标签", L"Double-click tab strip for new tab"));
    AppendMenuW(menu, flags(m_config.restore_last_session), kRestoreSession, Tr(L"启动时恢复上次会话", L"Restore last session on startup"));
    AppendMenuW(menu, flags(m_config.close_to_tray), kCloseToTray, Tr(L"关闭到系统托盘", L"Close to system tray"));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, flags(IsDefaultFolderTakeoverEnabled()), kTakeoverFolder,
                Tr(L"[可选] 接管默认文件夹打开 (HKCU)", L"[Optional] Take over default folder open (HKCU)"));
    AppendMenuW(menu, flags(m_config.intercept_win_e), kInterceptWinE,
                Tr(L"[可选] 接管 Win+E 快捷键", L"[Optional] Intercept Win+E shortcut"));
    AppendMenuW(menu, flags(IsStartWithWindowsEnabled()), kStartWithWin,
                Tr(L"[可选] 开机自动启动 (HKCU)", L"[Optional] Start with Windows (HKCU)"));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kImportOneCommander, Tr(L"导入 OneCommander 收藏夹", L"Import OneCommander Favorites"));
    AppendMenuW(menu, MF_STRING, kOpenDataDir, Tr(L"打开配置与数据目录", L"Open Config & Data Folder"));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    const std::wstring versionText = std::wstring(L"Etab v") + kAppVersion;
    AppendMenuW(menu, MF_STRING | MF_DISABLED | MF_GRAYED, 0, versionText.c_str());
    AppendMenuW(menu, MF_STRING, kExitApp, Tr(L"退出 Etab\tCtrl+Q", L"Exit Etab\tCtrl+Q"));

    const UINT cmd = TrackPopupMenu(
        menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTALIGN | TPM_RIGHTBUTTON,
        screenPt.x, screenPt.y, 0, m_hwnd, nullptr);
    DestroyMenu(menu);

    bool saveConfig = false;
    if (cmd >= kWorkspaceSwitchBase && cmd < kWorkspaceSwitchBase + 50) {
        const size_t idx = static_cast<size_t>(cmd - kWorkspaceSwitchBase);
        if (idx < m_workspaces.size()) {
            SwitchToWorkspace(m_workspaces[idx].name);
        }
        return;
    }
    if (cmd >= kWorkspaceDeleteBase && cmd < kWorkspaceDeleteBase + 50) {
        const size_t idx = static_cast<size_t>(cmd - kWorkspaceDeleteBase);
        if (idx < m_workspaces.size()) {
            DeleteWorkspace(m_workspaces[idx].name);
        }
        return;
    }

    switch (cmd) {
    case kOpenSettingsPage: OpenSettingsPage(); break;
    case kCommandPalette: OpenCommandPalette(true); break;
    case kBookmarkBar: ToggleBookmarkBar(); break;
    case kStatusBar: ToggleStatusBar(); break;
    case kNavPane: ToggleNavPane(); break;
    case kPreviewPane: TogglePreviewPane(); break;
    case kDetailsPane: ToggleDetailsPane(); break;
    case kSplitView: ToggleSplitView(); break;
    case kSaveWorkspace: {
        auto wsName = ShowTextInputDialog(
            m_hwnd, Tr(L"保存工作区", L"Save Workspace"),
            Tr(L"工作区名称：", L"Workspace Name:"), L"Workspace");
        if (wsName && !wsName->empty()) {
            SaveCurrentAsWorkspace(*wsName);
        }
        break;
    }
    case kToggleAutoSyncWorkspace:
        m_config.auto_sync_active_workspace = !m_config.auto_sync_active_workspace;
        if (m_config.auto_sync_active_workspace) {
            SyncActiveWorkspaceIfNeeded(BuildSessionState(), true);
        }
        saveConfig = true;
        break;
    case kDblClickGoUp:
        m_config.double_click_blank_go_up = !m_config.double_click_blank_go_up;
        saveConfig = true;
        break;
    case kDblClickTabNew:
        m_config.double_click_tabbar_new_tab = !m_config.double_click_tabbar_new_tab;
        saveConfig = true;
        break;
    case kRestoreSession:
        m_config.restore_last_session = !m_config.restore_last_session;
        saveConfig = true;
        break;
    case kCloseToTray:
        m_config.close_to_tray = !m_config.close_to_tray;
        UpdateTrayPresence();
        saveConfig = true;
        break;
    case kTakeoverFolder:
        if (IsDefaultFolderTakeoverEnabled()) {
            DisableDefaultFolderTakeover();
        } else {
            wchar_t exeBuf[MAX_PATH]{};
            DWORD len = GetModuleFileNameW(nullptr, exeBuf, MAX_PATH);
            if (len > 0 && len < MAX_PATH) EnableDefaultFolderTakeover(exeBuf);
        }
        break;
    case kInterceptWinE:
        m_config.intercept_win_e = !m_config.intercept_win_e;
        if (m_config.intercept_win_e) m_winEHook.Install(m_hwnd, WM_APP_WIN_E);
        else m_winEHook.Uninstall();
        saveConfig = true;
        break;
    case kStartWithWin:
        if (IsStartWithWindowsEnabled()) {
            DisableStartWithWindows();
            m_config.start_with_windows = false;
        } else {
            wchar_t exeBuf[MAX_PATH]{};
            DWORD len = GetModuleFileNameW(nullptr, exeBuf, MAX_PATH);
            if (len > 0 && len < MAX_PATH && EnableStartWithWindows(exeBuf)) {
                m_config.start_with_windows = true;
            }
        }
        saveConfig = true;
        break;
    case kImportOneCommander: ImportOneCommanderBookmarks(); break;
    case kOpenDataDir:
        if (!m_dataDir.empty()) OpenNewTabPath(m_dataDir.wstring(), true);
        break;
    case kExitApp:
        RequestExitApplication();
        break;
    default: break;
    }

    if (saveConfig && !m_configPath.empty()) {
        SaveAppConfigAtomic(m_configPath, m_config);
    }
}

void MainWindow::OpenSettingsPage() {
    const std::wstring exePath = GetCurrentModulePath().wstring();
    auto res = ShowSettingsDialog(
        m_hwnd, m_config, IsDefaultFolderTakeoverEnabled(exePath), IsStartWithWindowsEnabled(exePath));
    if (!res) return;

    const bool winEChanged = (res->config.intercept_win_e != m_config.intercept_win_e);
    const bool tabIconsChanged = (res->config.show_tab_icons != m_config.show_tab_icons);
    const bool paneChanged =
        (res->config.show_status_bar != m_config.show_status_bar) ||
        (res->config.show_nav_pane != m_config.show_nav_pane) ||
        (res->config.show_preview_pane != m_config.show_preview_pane) ||
        (res->config.show_details_pane != m_config.show_details_pane);

    m_config = std::move(res->config);
    SetAppLanguage(m_config.language);

    if (tabIconsChanged) {
        m_tabStrip.SetShowTabIcons(m_config.show_tab_icons);
        RefreshTabStrip();
    }
    m_bookmarkBar.SetMaxButtonWidthDip(m_config.bookmark_max_width_dip);
    m_bookmarkBar.SetClipMode(m_config.bookmark_clip_mode);
    m_bookmarkBar.SetFolderIconStyle(m_config.bookmark_folder_icon_style);
    m_bookmarkMenu.SetFolderIconStyle(m_config.bookmark_folder_icon_style);
    m_bookmarkBar.SetCloseMenuOnMiddleClick(m_config.close_menu_on_middle_click);
    LayoutChildren();
    m_bookmarkBar.Refresh();
    UpdateTrayPresence();

    if (paneChanged) {
        ApplyPaneVisibilityToAllTabs();
    }

    if (winEChanged) {
        if (m_config.intercept_win_e) m_winEHook.Install(m_hwnd, WM_APP_WIN_E);
        else m_winEHook.Uninstall();
    }

    const bool curTakeover = IsDefaultFolderTakeoverEnabled(exePath);
    if (res->folderTakeoverEnabled != curTakeover) {
        if (res->folderTakeoverEnabled) {
            if (!exePath.empty()) EnableDefaultFolderTakeover(exePath);
        } else {
            DisableDefaultFolderTakeover();
        }
    }

    const bool curStartup = IsStartWithWindowsEnabled(exePath);
    if (res->startWithWindowsEnabled != curStartup) {
        if (res->startWithWindowsEnabled) {
            if (!exePath.empty()) EnableStartWithWindows(exePath);
        } else {
            DisableStartWithWindows();
        }
    }

    if (!m_configPath.empty()) {
        SaveAppConfigAtomic(m_configPath, m_config);
    }
    EnforceMaxLiveTabs();
    UpdateIdleHibernateTimer();
}

void MainWindow::ImportOneCommanderBookmarks() {
    const std::filesystem::path ocPath = BookmarkModel::DefaultOneCommanderFavoritesPath();
    std::error_code ec;
    if (ocPath.empty() || !std::filesystem::exists(ocPath, ec)) {
        MessageBoxW(
            m_hwnd,
            Tr(L"未在本机找到 OneCommander 收藏夹文件 (%LOCALAPPDATA%\\OneCommander\\Settings\\Favorites.json)。",
               L"OneCommander Favorites file not found (%LOCALAPPDATA%\\OneCommander\\Settings\\Favorites.json)."),
            Tr(L"导入 OneCommander 收藏夹", L"Import OneCommander Favorites"),
            MB_OK | MB_ICONINFORMATION);
        return;
    }

    const size_t imported = m_bookmarks.ImportFromOneCommander(ocPath, false);
    if (imported > 0) {
        SaveBookmarksNow();
        m_bookmarkBar.Refresh();
        SyncUiWithActiveTab();
        const std::wstring msg = IsEnglishUi()
                                     ? (L"Imported " + std::to_wstring(imported) + L" OneCommander favorites.")
                                     : (L"已成功导入 " + std::to_wstring(imported) + L" 条 OneCommander 收藏夹记录。");
        MessageBoxW(m_hwnd, msg.c_str(), Tr(L"导入 OneCommander 收藏夹", L"Import OneCommander Favorites"),
                    MB_OK | MB_ICONINFORMATION);
    } else {
        MessageBoxW(
            m_hwnd,
            Tr(L"OneCommander 收藏夹中的条目均已存在或为空，未新增条目。",
               L"All OneCommander favorites already exist or the list is empty."),
            Tr(L"导入 OneCommander 收藏夹", L"Import OneCommander Favorites"),
            MB_OK | MB_ICONINFORMATION);
    }
}

void MainWindow::EnsureSessionWorkerStarted() {
    if (m_sessionWorker.joinable()) return;
    m_sessionWorkerStop = false;
    m_sessionWorker = std::thread([this]() {
        for (;;) {
            std::optional<SessionState> snapshot;
            std::optional<std::vector<WorkspaceProfile>> wsSnapshot;
            std::filesystem::path path;
            std::filesystem::path wsPath;
            {
                std::unique_lock<std::mutex> lock(m_sessionMutex);
                m_sessionCv.wait(lock, [this]() {
                    return m_sessionWorkerStop ||
                           m_pendingSessionSave.has_value() ||
                           m_pendingWorkspacesSave.has_value();
                });
                if (m_sessionWorkerStop &&
                    !m_pendingSessionSave.has_value() &&
                    !m_pendingWorkspacesSave.has_value()) {
                    break;
                }
                if (m_pendingSessionSave.has_value()) {
                    snapshot = std::move(*m_pendingSessionSave);
                    m_pendingSessionSave.reset();
                }
                if (m_pendingWorkspacesSave.has_value()) {
                    wsSnapshot = std::move(*m_pendingWorkspacesSave);
                    m_pendingWorkspacesSave.reset();
                }
                path = m_sessionPath;
                wsPath = m_workspacesPath;
                m_sessionSaveInProgress = true;
            }
            if (snapshot.has_value() && !path.empty()) {
                SaveSessionAtomic(path, *snapshot);
            }
            if (wsSnapshot.has_value() && !wsPath.empty()) {
                SaveWorkspacesAtomic(wsPath, *wsSnapshot);
            }
            {
                std::lock_guard<std::mutex> lock(m_sessionMutex);
                m_sessionSaveInProgress = false;
            }
            m_sessionCv.notify_all();
        }
    });
}

void MainWindow::StopSessionWorker() {
    std::thread workerToJoin;
    {
        std::lock_guard<std::mutex> lock(m_sessionMutex);
        m_sessionWorkerStop = true;
        if (m_sessionWorker.joinable()) {
            workerToJoin = std::move(m_sessionWorker);
        }
    }
    m_sessionCv.notify_all();
    if (workerToJoin.joinable()) {
        workerToJoin.join();
    }
}

void MainWindow::SaveSessionAsync() {
    if (m_sessionPath.empty()) return;
    SessionState snapshot = BuildSessionState();
    m_sessionDirty = false;
    SyncActiveWorkspaceIfNeeded(snapshot, true);
    {
        std::lock_guard<std::mutex> lock(m_sessionMutex);
        EnsureSessionWorkerStarted();
        m_pendingSessionSave = std::move(snapshot);
    }
    m_sessionCv.notify_one();
}

void MainWindow::ScheduleSessionSave() {
    m_sessionDirty = true;
    if (m_hwnd && IsWindow(m_hwnd) && !m_sessionPath.empty()) {
        SetTimer(m_hwnd, kSessionSaveTimerId, kSessionSaveDebounceMs, nullptr);
    }
}

SessionState MainWindow::BuildSessionState() const {
    SessionState state;
    state.active_index = m_panes[0].activeIndex.has_value() ? static_cast<int>(*m_panes[0].activeIndex) : 0;
    state.split_view = m_splitView;
    state.split_ratio = m_splitRatio;
    state.active_pane = m_activePane;
    state.right_active_index = m_panes[1].activeIndex.has_value() ? static_cast<int>(*m_panes[1].activeIndex) : 0;

    if (m_hwnd && IsWindow(m_hwnd)) {
        if (!IsIconic(m_hwnd) && !IsZoomed(m_hwnd)) {
            RECT wr{};
            if (GetWindowRect(m_hwnd, &wr)) {
                state.window.x = wr.left;
                state.window.y = wr.top;
                state.window.width = std::max<int>(480, wr.right - wr.left);
                state.window.height = std::max<int>(360, wr.bottom - wr.top);
                state.window.maximized = false;
                state.window.valid = true;
            }
        } else {
            WINDOWPLACEMENT wp{};
            wp.length = sizeof(wp);
            if (GetWindowPlacement(m_hwnd, &wp)) {
                int offX = 0;
                int offY = 0;
                HMONITOR mon = MonitorFromRect(&wp.rcNormalPosition, MONITOR_DEFAULTTONEAREST);
                MONITORINFO mi{sizeof(mi)};
                if (GetMonitorInfoW(mon, &mi)) {
                    offX = mi.rcWork.left - mi.rcMonitor.left;
                    offY = mi.rcWork.top - mi.rcMonitor.top;
                }
                state.window.x = wp.rcNormalPosition.left + offX;
                state.window.y = wp.rcNormalPosition.top + offY;
                state.window.width = std::max<int>(480, wp.rcNormalPosition.right - wp.rcNormalPosition.left);
                state.window.height = std::max<int>(360, wp.rcNormalPosition.bottom - wp.rcNormalPosition.top);
                state.window.maximized = (wp.showCmd == SW_SHOWMAXIMIZED);
                state.window.valid = true;
            }
        }
    }

    auto serializePane = [](const PaneState& pane, std::vector<SavedTab>& out) {
        out.reserve(pane.tabs.size());
        for (const auto& t : pane.tabs) {
            if (!t) continue;
            std::wstring path = t->AddressPath();
            if (t->CurrentPidl()) {
                if (auto parsing = GetDisplayNameFromPidl(t->CurrentPidl(), SIGDN_DESKTOPABSOLUTEPARSING);
                    !parsing.empty()) {
                    path = std::move(parsing);
                }
            }
            out.push_back(SavedTab{
                .path = std::move(path),
                .pinned = t->IsPinned(),
                .custom_title = t->CustomTitle(),
                .has_color = t->HasTabColor(),
                .color = t->TabColor(),
            });
        }
    };

    serializePane(m_panes[0], state.tabs);
    if (m_splitView || !m_panes[1].tabs.empty()) {
        serializePane(m_panes[1], state.right_tabs);
    }
    return state;
}

void MainWindow::SaveSessionNow() {
    if (m_sessionPath.empty()) return;
    const SessionState snapshot = BuildSessionState();
    {
        std::unique_lock<std::mutex> lock(m_sessionMutex);
        m_pendingSessionSave.reset();
        m_pendingWorkspacesSave.reset();
        m_sessionCv.wait(lock, [this]() { return !m_sessionSaveInProgress; });
        SaveSessionAtomic(m_sessionPath, snapshot);
    }
    SyncActiveWorkspaceIfNeeded(snapshot, false);
    m_sessionDirty = false;
}

bool MainWindow::SaveBookmarksNow() {
    if (m_bookmarksPath.empty()) return false;
    return m_bookmarks.SaveAtomic(m_bookmarksPath);
}

void MainWindow::ApplyWindowPlacement(const WindowPlacementState& wp) {
    if (!m_hwnd || !wp.valid) return;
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
        m_hwnd, nullptr, target.left, target.top,
        target.right - target.left, target.bottom - target.top,
        SWP_NOZORDER | SWP_NOACTIVATE);
    if (wp.maximized) {
        ShowWindow(m_hwnd, SW_MAXIMIZE);
    }
}

void MainWindow::ApplySessionState(const SessionState& state, bool applyWindowPlacement) {
    m_quickSearch.Hide(false);
    m_commandPalette.Hide(false);

    for (auto& pane : m_panes) {
        for (auto& tab : pane.tabs) {
            if (tab) tab->Destroy();
        }
        pane.tabs.clear();
        pane.activeIndex.reset();
    }

    if (applyWindowPlacement) {
        ApplyWindowPlacement(state.window);
    }

    m_splitView = state.split_view && !state.right_tabs.empty();
    m_splitRatio = std::clamp(state.split_ratio, 0.2, 0.8);
    m_activePane = m_splitView ? std::clamp(state.active_pane, 0, 1) : 0;
    if (!m_splitView) {
        m_backBuffer.Reset();
    }
    m_navBar.SetSplitViewActive(m_splitView);

    auto loadPane = [this](int pIdx, const std::vector<SavedTab>& saved) {
        for (const auto& st : saved) {
            UniquePidl pidl = ParsePathToPidl(st.path);
            const size_t idx = InsertTabInPane(pIdx, pidl.get(), st.pinned);
            if (idx < m_panes[pIdx].tabs.size() && m_panes[pIdx].tabs[idx]) {
                if (!st.custom_title.empty()) {
                    m_panes[pIdx].tabs[idx]->SetCustomTitle(st.custom_title);
                }
                if (st.has_color) {
                    m_panes[pIdx].tabs[idx]->SetTabColor(st.color);
                }
            }
        }
    };

    loadPane(0, state.tabs);
    if (m_splitView) {
        loadPane(1, state.right_tabs);
    }

    LayoutChildren();

    if (!m_panes[0].tabs.empty()) {
        const size_t leftTarget = std::min<size_t>(
            static_cast<size_t>(std::max(0, state.active_index)), m_panes[0].tabs.size() - 1);
        SwitchToTabInPane(0, leftTarget, !m_splitView || m_activePane == 0);
    }
    if (m_splitView && !m_panes[1].tabs.empty()) {
        const size_t rightTarget = std::min<size_t>(
            static_cast<size_t>(std::max(0, state.right_active_index)), m_panes[1].tabs.size() - 1);
        SwitchToTabInPane(1, rightTarget, m_activePane == 1);
    }
    SyncUiWithActiveTab();
}

bool MainWindow::RestoreSession() {
    if (m_sessionPath.empty()) return false;
    SessionState state = LoadSession(m_sessionPath);
    if (state.tabs.empty()) return false;
    ApplySessionState(state, true);
    return !m_panes[0].tabs.empty();
}

TabSession* MainWindow::ActiveTab() const noexcept {
    return PaneActiveTab(m_splitView ? m_activePane : 0);
}

TabSession* MainWindow::TabAt(size_t index) const noexcept {
    const auto& pane = ActivePane();
    if (index >= pane.tabs.size()) return nullptr;
    return pane.tabs[index].get();
}

std::optional<size_t> MainWindow::FindTabIndexById(uint64_t tabId) const noexcept {
    if (tabId == 0) return std::nullopt;
    const auto& pane = ActivePane();
    for (size_t i = 0; i < pane.tabs.size(); ++i) {
        if (pane.tabs[i] && pane.tabs[i]->Id() == tabId) {
            return i;
        }
    }
    return std::nullopt;
}

void MainWindow::BringToForeground() {
    RestoreFromTray();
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
            if (!active) return R"({"ok":false,"error":"no_active_tab"})";
            return nlohmann::json({
                {"ok", true},
                {"id", active->Id()},
                {"path", WideToUtf8Str(active->AddressPath())},
                {"title", WideToUtf8Str(active->Title())},
                {"pinned", active->IsPinned()},
            }).dump();
        }

        if (cmd == "get_all_tabs") {
            const auto& pane = ActivePane();
            nlohmann::json arr = nlohmann::json::array();
            for (const auto& t : pane.tabs) {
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
                {"active_index", pane.activeIndex.has_value() ? static_cast<int>(*pane.activeIndex) : -1},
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

            if (path.empty()) return R"({"ok":false,"error":"empty_path"})";
            UniquePidl pidl = ParsePathToPidl(path);
            if (!pidl) return R"({"ok":false,"error":"invalid_path"})";

            if (tabId != 0) {
                auto idx = FindTabIndexById(tabId);
                if (!idx.has_value()) return R"({"ok":false,"error":"tab_not_found"})";
                if (activate) SwitchToTab(*idx);
                const bool navOk = ActivePane().tabs[*idx]->NavigateToPidl(pidl.get());
                if (activate) BringToForeground();
                return nlohmann::json({{"ok", navOk}}).dump();
            }

            if (activate && m_config.activate_existing_tab_on_open && ActivateExistingTabForPath(path)) {
                BringToForeground();
                return R"({"ok":true})";
            }

            if (newTab || ActivePane().tabs.empty()) {
                OpenNewTab(pidl.get(), activate);
                if (activate) BringToForeground();
                return R"({"ok":true})";
            }

            if (auto* active = ActiveTab()) {
                const bool navOk = active->NavigateToPidl(pidl.get());
                if (activate) BringToForeground();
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

            if (path.empty()) return R"({"ok":false,"error":"empty_path"})";

            if (tabId != 0) {
                auto idx = FindTabIndexById(tabId);
                if (!idx.has_value()) return R"({"ok":false,"error":"tab_not_found"})";
                if (activate) SwitchToTab(*idx);
                const bool ok = ActivePane().tabs[*idx]->NavigateAndSelectFile(path);
                if (activate) BringToForeground();
                return nlohmann::json({{"ok", ok}}).dump();
            }

            if (newTab || ActivePane().tabs.empty()) {
                const size_t idx = OpenNewTabAndSelectFile(path, activate);
                const bool ok = (idx < ActivePane().tabs.size());
                if (activate) BringToForeground();
                return nlohmann::json({{"ok", ok}}).dump();
            }

            if (auto* active = ActiveTab()) {
                const bool ok = active->NavigateAndSelectFile(path);
                if (activate) BringToForeground();
                return nlohmann::json({{"ok", ok}}).dump();
            }
            return R"({"ok":false,"error":"no_active_tab"})";
        }

        return R"({"ok":false,"error":"unknown_cmd"})";
    } catch (...) {
        return R"({"ok":false,"error":"parse_error"})";
    }
}

bool MainWindow::OnTabNavigationPending(uint64_t tabId, PCIDLIST_ABSOLUTE pidl) {
    if (!m_splitView || m_activePane != 1 || !pidl) {
        return true;
    }
    TabSession* leftActive = PaneActiveTab(0);
    if (!leftActive || leftActive->Id() != tabId || !PaneActiveTab(1)) {
        return true;
    }
    const bool fromNavPane =
        leftActive->IsNavPaneHwnd(GetFocus()) ||
        (m_lastNavPaneInteractTick != 0 && (GetTickCount64() - m_lastNavPaneInteractTick) <= 1500);
    if (!fromNavPane) {
        return true;
    }
    m_pendingRightNavPidl = ClonePidl(pidl);
    m_lastNavPaneInteractTick = 0;
    if (m_hwnd && IsWindow(m_hwnd)) {
        PostMessageW(m_hwnd, WM_APP_REDIRECT_NAV_TO_RIGHT, 0, 0);
    }
    return false;
}

void MainWindow::OnTabStateChanged(uint64_t tabId) {
    TabSession* changedTab = nullptr;
    for (int p = 0; p < 2; ++p) {
        for (size_t i = 0; i < m_panes[p].tabs.size(); ++i) {
            if (m_panes[p].tabs[i] && m_panes[p].tabs[i]->Id() == tabId) {
                changedTab = m_panes[p].tabs[i].get();
                RecordRecentLocation(changedTab->Title(), changedTab->AddressPath());
                break;
            }
        }
        if (changedTab) break;
    }

    TabSession* active = ActiveTab();
    const bool isActiveChanged = (active && active->Id() == tabId);
    if (isActiveChanged ||
        (changedTab && !m_qsCache.folderKey.empty() &&
         NormalizePathKey(changedTab->AddressPath()) == m_qsCache.folderKey)) {
        InvalidateQuickSearchCache();
    }

    if (isActiveChanged) {
        if (m_quickSearch.IsOpen() &&
            NormalizePathKey(active->AddressPath()) != m_quickSearchFolderKey) {
            m_quickSearch.Hide(false);
        }
        SyncUiWithActiveTab();
    } else {
        RefreshTabStrip();
        if (m_splitView && m_hwnd) {
            InvalidateRect(m_hwnd, &m_paneHeaderRect[0], FALSE);
            InvalidateRect(m_hwnd, &m_paneHeaderRect[1], FALSE);
        }
    }
    ScheduleSessionSave();
}

void MainWindow::SyncUiWithActiveTab() {
    RefreshTabStrip();
    if (auto* active = ActiveTab()) {
        RecordRecentLocation(active->Title(), active->AddressPath());
        m_navBar.SetPath(active->AddressPath(), active->Title());
        m_navBar.SetBookmarked(m_bookmarks.ContainsPath(active->AddressPath()));
        m_navBar.SetFolderSizesActive(active->FolderSizesEnabled());
        m_navBar.SetNavigationState(
            active->CanGoBack(),
            active->CanGoForward(),
            !active->History().empty() || !m_recentLocations.empty(),
            active->CanCreateNewFolder());
        if (m_hwnd) {
            std::wstring title = active->DisplayTitle().empty()
                                     ? std::wstring(L"Etab")
                                     : active->DisplayTitle();
            if (!m_activeWorkspaceName.empty()) {
                title += L" [" + m_activeWorkspaceName + L"]";
            }
            if (!active->DisplayTitle().empty()) {
                title += L" - Etab";
            }
            SetWindowTextW(m_hwnd, title.c_str());
        }
    } else {
        m_navBar.SetFolderSizesActive(false);
    }
    SyncFolderSizePanel();
    if (m_splitView && m_hwnd) {
        InvalidateRect(m_hwnd, &m_paneHeaderRect[0], FALSE);
        InvalidateRect(m_hwnd, &m_paneHeaderRect[1], FALSE);
    }
}

bool MainWindow::IsActiveTabFolderSizesEnabled() const noexcept {
    const auto* active = ActiveTab();
    return active && active->FolderSizesEnabled();
}

void MainWindow::ToggleActiveTabFolderSizes() {
    auto* active = ActiveTab();
    if (!active) {
        return;
    }
    const bool enable = !active->FolderSizesEnabled();
    active->SetFolderSizesEnabled(enable);
    m_navBar.SetFolderSizesActive(enable);
    SyncFolderSizePanel(enable);
}

void MainWindow::SyncFolderSizePanel(bool forceRescan) {
    if (!m_hwnd || !IsWindow(m_hwnd)) {
        return;
    }
    TabSession* active = ActiveTab();
    const bool wantVisible = active && active->FolderSizesEnabled() && IsWindowVisible(m_hwnd);
    if (!wantVisible) {
        const bool wasVisible = m_folderSizePanel.IsVisible();
        m_folderSizeCalc.Cancel();
        m_folderSizeTabId = 0;
        m_folderSizePath.clear();
        m_folderSizePanel.SetVisible(false);
        if (wasVisible) {
            LayoutChildren();
        }
        return;
    }

    const bool wasVisible = m_folderSizePanel.IsVisible();
    m_folderSizePanel.SetVisible(true);
    if (!wasVisible) {
        LayoutChildren();
    }

    const std::wstring fsPath = active->CurrentFileSystemPath();
    if (forceRescan || m_folderSizeTabId != active->Id() ||
        _wcsicmp(m_folderSizePath.c_str(), fsPath.c_str()) != 0) {
        m_folderSizeTabId = active->Id();
        m_folderSizePath = fsPath;
        if (fsPath.empty()) {
            m_folderSizeCalc.Cancel();
            m_folderSizePanel.SetUnsupported(Tr(L"仅支持文件系统目录", L"Filesystem folders only"));
        } else {
            m_folderSizeCalc.Start(fsPath, m_hwnd, WM_APP_FOLDER_SIZE_UPDATE);
        }
    }
}

void MainWindow::RefreshTabStrip() {
    m_iconCache.FlushRetiredIcons();
    const auto& pane = ActivePane();
    std::vector<TabStripItem> items;
    items.reserve(pane.tabs.size());
    for (size_t i = 0; i < pane.tabs.size(); ++i) {
        const auto* tab = pane.tabs[i].get();
        items.push_back(TabStripItem{
            .title = tab ? tab->DisplayTitle() : L"",
            .tooltipPath = tab ? tab->AddressPath() : L"",
            .icon = tab ? tab->Icon() : nullptr,
            .active = (pane.activeIndex.has_value() && *pane.activeIndex == i),
            .pinned = tab ? tab->IsPinned() : false,
            .hasColor = tab ? tab->HasTabColor() : false,
            .color = tab ? tab->TabColor() : 0,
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

bool MainWindow::IsAnyViewContainerHwnd(HWND hwnd) const {
    if (!hwnd) return false;
    for (int p = 0; p < (m_splitView ? 2 : 1); ++p) {
        if (const auto* t = PaneActiveTab(p); t && t->ContainerHwnd()) {
            const HWND c = t->ContainerHwnd();
            if (hwnd == c || IsChild(c, hwnd)) {
                return true;
            }
        }
    }
    return false;
}

std::wstring MainWindow::GetActiveFolderFileSystemPath() const {
    if (const auto* active = ActiveTab()) {
        return active->CurrentFileSystemPath();
    }
    return {};
}

void MainWindow::OnMouseDownInWindow(HWND hwnd) {
    if (!m_splitView || !hwnd) return;
    for (int p = 0; p < 2; ++p) {
        if (const auto* t = PaneActiveTab(p); t && t->ContainerHwnd()) {
            const HWND c = t->ContainerHwnd();
            if (hwnd == c || IsChild(c, hwnd)) {
                if (p == 0 && t->IsNavPaneHwnd(hwnd)) {
                    m_lastNavPaneInteractTick = GetTickCount64();
                    return;
                }
                if (m_activePane != p) {
                    SetActivePane(p);
                }
                return;
            }
        }
    }
}

void MainWindow::RequestGoUpFromHook() {
    if (m_hwnd && IsWindow(m_hwnd)) PostMessageW(m_hwnd, WM_APP_GO_UP, 0, 0);
}

void MainWindow::RequestGoBackFromHook() {
    if (m_hwnd && IsWindow(m_hwnd)) PostMessageW(m_hwnd, WM_APP_GO_BACK, 0, 0);
}

void MainWindow::RequestGoForwardFromHook() {
    if (m_hwnd && IsWindow(m_hwnd)) PostMessageW(m_hwnd, WM_APP_GO_FORWARD, 0, 0);
}

void MainWindow::RequestOpenBackgroundFolderFromHook(const std::wstring& path) {
    if (path.empty() || !m_hwnd || !IsWindow(m_hwnd)) return;
    m_pendingBgFolders.push_back(path);
    PostMessageW(m_hwnd, WM_APP_OPEN_BG_FOLDER, 0, 0);
}

void MainWindow::RequestOpenBackgroundItemFromHook(const std::wstring& itemName,
                                                  const std::wstring& fallbackPath) {
    if ((itemName.empty() && fallbackPath.empty()) || !m_hwnd || !IsWindow(m_hwnd)) return;
    m_pendingBgItems.push_back(BgItemRequest{itemName, fallbackPath});
    PostMessageW(m_hwnd, WM_APP_OPEN_BG_ITEM, 0, 0);
}

bool MainWindow::HandleAddressEditKey(const MSG& msg) {
    return m_navBar.HandleEditKey(msg);
}

bool MainWindow::HandleQuickSearchKey(const MSG& msg) {
    return m_quickSearch.HandleKeyMessage(msg);
}

bool MainWindow::HandleCommandPaletteKey(const MSG& msg) {
    return m_commandPalette.HandleKeyMessage(msg);
}

void MainWindow::InvalidateQuickSearchCache() {
    m_qsCache.folderKey.clear();
    m_qsCache.cacheTick = 0;
    m_qsCache.itemCount = 0;
    m_qsCache.complete = false;
    std::vector<ViewItemEntry>{}.swap(m_qsCache.items);
    m_qsChunkTotalCount = 0;
    m_qsChunkNextIndex = 0;
    m_qsChunkTabId = 0;
}

void MainWindow::ProcessQuickSearchChunk() {
    if (!m_quickSearch.IsOpen() || m_qsChunkNextIndex >= m_qsChunkTotalCount) {
        return;
    }
    TabSession* active = ActiveTab();
    if (!active || active->Id() != m_qsChunkTabId ||
        NormalizePathKey(active->AddressPath()) != m_qsChunkFolderKey) {
        return;
    }
    constexpr size_t kChunkSize = 1500;
    auto chunk = active->EnumerateCurrentViewItems(kChunkSize, m_qsChunkNextIndex);
    if (!chunk.empty()) {
        m_qsChunkNextIndex += chunk.size();
        if (m_qsCache.folderKey == m_qsChunkFolderKey &&
            m_qsCache.items.size() + chunk.size() <= kQsCacheMaxItems) {
            auto cloned = CloneViewItems(chunk);
            m_qsCache.items.insert(
                m_qsCache.items.end(),
                std::make_move_iterator(cloned.begin()),
                std::make_move_iterator(cloned.end()));
            m_qsCache.cacheTick = GetTickCount64();
        }
        m_quickSearch.AppendItems(std::move(chunk));
    } else {
        m_qsChunkNextIndex = m_qsChunkTotalCount;
    }
    if (m_qsChunkNextIndex >= m_qsChunkTotalCount) {
        m_qsCache.complete = (m_qsCache.folderKey == m_qsChunkFolderKey &&
                              m_qsCache.items.size() >= m_qsChunkTotalCount);
    } else if (m_hwnd && IsWindow(m_hwnd)) {
        PostMessageW(m_hwnd, WM_APP_QS_CHUNK, 0, 0);
    }
}

bool MainWindow::OpenQuickSearch(std::wstring initialQuery, bool closeOnEmptyBackspace) {
    TabSession* active = ActiveTab();
    if (!active || !active->IsInitialized() || !m_hwnd || !IsWindow(m_hwnd)) {
        return false;
    }

    m_commandPalette.Hide(false);

    const std::wstring folderKey = NormalizePathKey(active->AddressPath());
    const std::wstring fsPath = active->CurrentFileSystemPath();
    const size_t totalCount = active->GetCurrentViewItemCount();
    const ULONGLONG nowTick = GetTickCount64();
    FILETIME ft{};
    GetDirectoryLastWriteTime(fsPath, ft);

    std::vector<ViewItemEntry> items;
    const bool cacheHit = !folderKey.empty() &&
                          m_qsCache.complete &&
                          m_qsCache.folderKey == folderKey &&
                          m_qsCache.cacheTick != 0 &&
                          (nowTick - m_qsCache.cacheTick) <= kQsCacheTtlMs &&
                          m_qsCache.itemCount == totalCount &&
                          m_qsCache.dirMtime.dwLowDateTime == ft.dwLowDateTime &&
                          m_qsCache.dirMtime.dwHighDateTime == ft.dwHighDateTime &&
                          !m_qsCache.items.empty();

    if (cacheHit) {
        items = CloneViewItems(m_qsCache.items);
        m_qsChunkTotalCount = 0;
        m_qsChunkNextIndex = 0;
    } else if (totalCount > 2500) {
        constexpr size_t kFirstBatch = 1500;
        size_t actualTotal = totalCount;
        items = active->EnumerateCurrentViewItems(kFirstBatch, 0, &actualTotal);
        m_qsCache.folderKey = folderKey;
        m_qsCache.dirMtime = ft;
        m_qsCache.cacheTick = nowTick;
        m_qsCache.itemCount = actualTotal;
        m_qsCache.items = CloneViewItems(items);
        m_qsChunkTabId = active->Id();
        m_qsChunkFolderKey = folderKey;
        m_qsChunkTotalCount = actualTotal;
        m_qsChunkNextIndex = items.size();
        m_qsCache.complete = (m_qsChunkNextIndex >= m_qsChunkTotalCount);
    } else {
        items = active->EnumerateCurrentViewItems(10000);
        m_qsCache.folderKey = folderKey;
        m_qsCache.dirMtime = ft;
        m_qsCache.cacheTick = nowTick;
        m_qsCache.itemCount = totalCount;
        const bool withinCap = (items.size() <= kQsCacheMaxItems);
        m_qsCache.items = withinCap ? CloneViewItems(items) : std::vector<ViewItemEntry>{};
        m_qsCache.complete = withinCap;
        m_qsChunkTotalCount = 0;
        m_qsChunkNextIndex = 0;
    }

    m_quickSearchFolderKey = folderKey;
    const RECT viewScreen = ComputeViewBoundsScreen();

    const bool ok = m_quickSearch.Show(
        m_hwnd,
        viewScreen,
        m_dpi,
        &m_iconCache,
        std::move(items),
        std::move(initialQuery),
        closeOnEmptyBackspace,
        QuickSearchCallbacks{
            .onHighlightItem = [this](const ViewItemEntry& item) {
                if (auto* t = ActiveTab()) {
                    if (item.absolutePidl) t->SelectItemByAbsolutePidl(item.absolutePidl.get(), false);
                    else if (!item.fullPath.empty()) t->SelectFileInCurrentView(item.fullPath, false);
                }
            },
            .onActivateItem = [this](const ViewItemEntry& item) {
                if (item.isFolder) {
                    if (auto* t = ActiveTab()) {
                        bool navOk = false;
                        if (item.absolutePidl) navOk = t->NavigateToPidl(item.absolutePidl.get());
                        else if (!item.fullPath.empty()) navOk = t->NavigateToPath(item.fullPath);
                        if (navOk) t->FocusView();
                    }
                    return;
                }
                if (auto* t = ActiveTab()) {
                    if (item.absolutePidl) t->SelectItemByAbsolutePidl(item.absolutePidl.get(), true);
                    else if (!item.fullPath.empty()) t->SelectFileInCurrentView(item.fullPath, true);
                    else t->FocusView();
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
                if (auto* t = ActiveTab()) {
                    if (item.absolutePidl) t->SelectItemByAbsolutePidl(item.absolutePidl.get(), true);
                    else if (!item.fullPath.empty()) t->SelectFileInCurrentView(item.fullPath, true);
                }
            },
            .onDeepLocatePath = [this](const std::wstring& fullPath) {
                if (auto* t = ActiveTab()) {
                    t->NavigateAndSelectFile(fullPath);
                    t->FocusView();
                }
            },
            .onCopyItemPath = [this](const ViewItemEntry& item) {
                const std::wstring& path = !item.fullPath.empty() ? item.fullPath : item.displayName;
                CopyTextToClipboard(m_hwnd, path);
            },
            .onDismissed = [this](bool restoreViewFocus) {
                m_quickSearchFolderKey.clear();
                m_qsChunkTotalCount = 0;
                if (restoreViewFocus) {
                    if (auto* t = ActiveTab()) t->FocusView();
                }
            },
        },
        fsPath);

    if (ok && m_qsChunkNextIndex < m_qsChunkTotalCount) {
        PostMessageW(m_hwnd, WM_APP_QS_CHUNK, 0, 0);
    }
    return ok;
}

bool MainWindow::OpenCommandPalette(bool commandMode) {
    if (!m_hwnd || !IsWindow(m_hwnd)) return false;
    m_quickSearch.Hide(false);
    m_bookmarkMenu.DismissAll();

    std::vector<PaletteItem> jumpItems;
    // 0. Clipboard valid path quick jump
    if (const std::wstring clipPath = TryReadClipboardExistingPath(m_hwnd); !clipPath.empty()) {
        PaletteItem it;
        it.category = Tr(L"剪贴板", L"Clipboard");
        const std::filesystem::path cp(clipPath);
        const std::wstring fname = cp.filename().wstring();
        it.title = fname.empty() ? clipPath : fname;
        it.subtitle = clipPath;
        it.keywords = L"clipboard paste jump";
        const DWORD attrs = GetFileAttributesW(clipPath.c_str());
        const bool isDir = (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0);
        it.action = [this, clipPath, isDir]() {
            if (auto* t = ActiveTab()) {
                const bool ok = isDir ? t->NavigateToPath(clipPath) : t->NavigateAndSelectFile(clipPath);
                if (ok) t->FocusView();
            }
        };
        jumpItems.push_back(std::move(it));
    }

    // 1. Open tabs across both panes
    for (int p = 0; p < (m_splitView ? 2 : 1); ++p) {
        const auto& pane = m_panes[p];
        for (size_t i = 0; i < pane.tabs.size(); ++i) {
            const auto* t = pane.tabs[i].get();
            if (!t) continue;
            PaletteItem it;
            it.category = Tr(L"标签页", L"Tab");
            it.title = t->DisplayTitle();
            it.subtitle = t->AddressPath();
            it.action = [this, p, i]() {
                if (m_splitView && m_activePane != p) SetActivePane(p);
                SwitchToTabInPane(p, i, true);
            };
            jumpItems.push_back(std::move(it));
        }
    }

    // 2. Bookmarks (flattened recursively)
    std::function<void(const std::vector<BookmarkNode>&, const std::wstring&)> collectBookmarks =
        [&](const std::vector<BookmarkNode>& nodes, const std::wstring& prefix) {
            for (const auto& node : nodes) {
                if (node.type == BookmarkNodeType::Folder) {
                    const std::wstring nextPrefix = prefix.empty() ? node.title : (prefix + L" / " + node.title);
                    collectBookmarks(node.children, nextPrefix);
                } else if (!node.path.empty()) {
                    PaletteItem it;
                    it.category = Tr(L"书签", L"Bookmark");
                    it.title = node.title.empty() ? node.path : node.title;
                    it.subtitle = prefix.empty() ? node.path : (prefix + L" · " + node.path);
                    const std::wstring targetPath = node.path;
                    it.action = [this, targetPath]() {
                        if (auto* t = ActiveTab()) {
                            if (t->NavigateToPath(targetPath)) t->FocusView();
                        }
                    };
                    jumpItems.push_back(std::move(it));
                }
            }
        };
    collectBookmarks(m_bookmarks.Roots(), L"");

    // 3. Workspaces
    for (const auto& ws : m_workspaces) {
        PaletteItem it;
        it.category = Tr(L"工作区", L"Workspace");
        it.title = ws.name;
        it.subtitle = std::to_wstring(ws.session.tabs.size()) + Tr(L" 个标签页", L" tabs");
        const std::wstring wsName = ws.name;
        it.action = [this, wsName]() { SwitchToWorkspace(wsName); };
        jumpItems.push_back(std::move(it));
    }

    // 4. Recent locations
    for (const auto& rec : m_recentLocations) {
        PaletteItem it;
        it.category = Tr(L"最近", L"Recent");
        it.title = rec.title;
        it.subtitle = rec.path;
        const std::wstring targetPath = rec.path;
        it.action = [this, targetPath]() {
            if (auto* t = ActiveTab()) {
                if (t->NavigateToPath(targetPath)) t->FocusView();
            }
        };
        jumpItems.push_back(std::move(it));
    }

    // 5. Recently closed tabs
    const size_t closedCount = std::min<size_t>(m_closedTabs.size(), 20);
    for (size_t offset = 0; offset < closedCount; ++offset) {
        const auto& entry = m_closedTabs[m_closedTabs.size() - 1 - offset];
        PaletteItem it;
        it.category = Tr(L"已关闭", L"Closed");
        it.title = entry.title.empty() ? entry.path : entry.title;
        it.subtitle = entry.path;
        it.action = [this, offset]() { ReopenClosedTabAt(offset); };
        jumpItems.push_back(std::move(it));
    }

    // Commands
    std::vector<PaletteItem> cmdItems;
    auto addCmd = [&](const wchar_t* title, const wchar_t* keywords, const wchar_t* shortcut, std::function<void()> fn) {
        PaletteItem it;
        it.category = Tr(L"命令", L"Cmd");
        it.title = title;
        it.keywords = keywords ? keywords : L"";
        it.shortcut = shortcut ? shortcut : L"";
        it.isCommand = true;
        it.action = std::move(fn);
        cmdItems.push_back(std::move(it));
    };

    addCmd(Tr(L"新建标签页", L"New Tab"), L"new tab", L"Ctrl+T", [this]() { OpenNewTab(nullptr, true); });
    addCmd(Tr(L"复制当前标签页", L"Duplicate Tab"), L"duplicate tab", L"Ctrl+Shift+K", [this]() {
        if (ActiveTabIndex().has_value()) DuplicateTab(*ActiveTabIndex());
    });
    addCmd(Tr(L"关闭当前标签页", L"Close Tab"), L"close tab", L"Ctrl+W", [this]() {
        if (ActiveTabIndex().has_value()) CloseTab(*ActiveTabIndex());
    });
    addCmd(Tr(L"重新打开已关闭标签", L"Reopen Closed Tab"), L"reopen closed tab", L"Ctrl+Shift+T", [this]() { ReopenClosedTab(); });
    addCmd(Tr(L"切换双栏分屏视图", L"Toggle Split View"), L"split dual pane", L"F3", [this]() { ToggleSplitView(); });
    addCmd(Tr(L"切换左右活动分屏", L"Switch Active Pane"), L"switch active pane", L"F6", [this]() {
        if (m_splitView) SetActivePane(1 - m_activePane);
    });
    addCmd(Tr(L"复制选中文件到对侧分栏", L"Copy Selected to Opposite Pane"), L"copy opposite dual pane",
           L"Alt+Shift+C", [this]() { TransferSelectedToOppositePane(false); });
    addCmd(Tr(L"移动选中文件到对侧分栏", L"Move Selected to Opposite Pane"), L"move opposite dual pane",
           L"Alt+Shift+M", [this]() { TransferSelectedToOppositePane(true); });
    addCmd(Tr(L"同步当前目录到对侧分栏", L"Sync Opposite Pane to Active"), L"sync opposite dual pane",
           L"Alt+Shift+S", [this]() { SyncOppositePaneToActive(); });
    addCmd(Tr(L"互换左右分栏目录", L"Swap Left & Right Pane Folders"), L"swap opposite dual pane",
           L"Alt+Shift+X", [this]() { SwapPanesFolders(); });
    addCmd(Tr(L"在对侧分栏打开选中文件夹", L"Open in Opposite Pane"), L"open opposite dual pane",
           L"Alt+Shift+O", [this]() { OpenSelectedOrCurrentInOppositePane(); });
    addCmd(Tr(L"切换左侧导航窗格", L"Toggle Navigation Pane"), L"nav pane sidebar", L"Ctrl+Shift+E", [this]() { ToggleNavPane(); });
    addCmd(Tr(L"切换预览窗格", L"Toggle Preview Pane"), L"preview pane", L"Alt+P", [this]() { TogglePreviewPane(); });
    addCmd(Tr(L"切换详细信息窗格", L"Toggle Details Pane"), L"details pane", L"Alt+Shift+P", [this]() { ToggleDetailsPane(); });
    addCmd(Tr(L"计算当前标签子目录大小", L"Calculate Current Tab Subfolder Sizes"), L"folder size disk space",
           L"Alt+Shift+Z", [this]() { ToggleActiveTabFolderSizes(); });
    addCmd(Tr(L"切换底部状态栏", L"Toggle Status Bar"), L"status bar", L"", [this]() { ToggleStatusBar(); });
    addCmd(Tr(L"切换书签栏", L"Toggle Bookmark Bar"), L"bookmark bar", L"Ctrl+Shift+B", [this]() { ToggleBookmarkBar(); });
    addCmd(Tr(L"深层搜索 / Everything 搜索", L"Deep Search / Everything"), L"everything deep search", L"Ctrl+Shift+F",
           [this]() { OpenQuickSearch(L"/", false); });
    addCmd(Tr(L"复制选中项或当前目录路径", L"Copy Selected or Folder Path"), L"copy path", L"Ctrl+Shift+C",
           [this]() { CopySelectedPathsOrCurrentFolder(); });
    addCmd(Tr(L"在此处打开终端 (CMD)", L"Open Terminal Here"), L"terminal cmd", L"", [this]() {
        const std::wstring cwd = GetActiveFolderFileSystemPath();
        if (!cwd.empty()) LaunchTerminalInFolder(cwd, L"cmd");
    });
    addCmd(Tr(L"用 VS Code 打开当前目录", L"Open Current Folder in VS Code"), L"vscode code", L"", [this]() {
        const std::wstring cwd = GetActiveFolderFileSystemPath();
        if (!cwd.empty()) LaunchTerminalInFolder(cwd, L"code");
    });
    addCmd(Tr(L"保存当前会话为工作区...", L"Save Current as Workspace..."), L"workspace save", L"", [this]() {
        auto wsName = ShowTextInputDialog(m_hwnd, Tr(L"保存工作区", L"Save Workspace"),
                                          Tr(L"工作区名称：", L"Workspace Name:"), L"Workspace");
        if (wsName && !wsName->empty()) SaveCurrentAsWorkspace(*wsName);
    });
    addCmd(Tr(L"打开设置...", L"Open Settings..."), L"settings preferences", L"", [this]() { OpenSettingsPage(); });
    addCmd(Tr(L"退出 Etab", L"Exit Etab"), L"exit quit", L"Ctrl+Q", [this]() { RequestExitApplication(); });

    RECT winScreen{};
    GetWindowRect(m_hwnd, &winScreen);
    return m_commandPalette.Show(
        m_hwnd,
        winScreen,
        m_dpi,
        commandMode,
        std::move(jumpItems),
        std::move(cmdItems),
        [this](bool restoreFocus) {
            if (restoreFocus) {
                if (auto* t = ActiveTab()) t->FocusView();
            }
        });
}

bool MainWindow::TryBeginQuickSearchFromKey(MSG& msg) {
    if (msg.message != WM_KEYDOWN || IsCtrlDown() || IsAltDown()) return false;
    if (m_quickSearch.IsOpen() || m_commandPalette.IsOpen() || m_bookmarkMenu.IsOpen()) return false;
    TabSession* active = ActiveTab();
    if (!active || !active->IsInitialized()) return false;
    if (!active->IsFileViewFocused() && GetFocus() != m_hwnd) return false;

    const WPARAM vk = msg.wParam;
    if (vk == VK_PROCESSKEY) {
        if (OpenQuickSearch(L"", true) && m_quickSearch.EditHwnd()) {
            msg.hwnd = m_quickSearch.EditHwnd();
        }
        return false;
    }

    switch (vk) {
    case VK_SPACE: case VK_RETURN: case VK_ESCAPE: case VK_TAB:
    case VK_BACK: case VK_DELETE: case VK_INSERT: case VK_HOME:
    case VK_END: case VK_PRIOR: case VK_NEXT: case VK_LEFT:
    case VK_RIGHT: case VK_UP: case VK_DOWN: case VK_SHIFT:
    case VK_LSHIFT: case VK_RSHIFT: case VK_CONTROL: case VK_LCONTROL:
    case VK_RCONTROL: case VK_MENU: case VK_LMENU: case VK_RMENU:
    case VK_LWIN: case VK_RWIN: case VK_APPS: case VK_CAPITAL:
    case VK_NUMLOCK: case VK_SCROLL: case VK_SNAPSHOT: case VK_PAUSE:
        return false;
    default: break;
    }
    if (vk >= VK_F1 && vk <= VK_F24) return false;

    const HKL hkl = GetKeyboardLayout(0);
    if ((MapVirtualKeyExW(static_cast<UINT>(vk), MAPVK_VK_TO_CHAR, hkl) & 0x80000000U) != 0) {
        return false;
    }

    BYTE keyState[256]{};
    GetKeyboardState(keyState);
    wchar_t buf[8]{};
    const UINT scanCode = static_cast<UINT>((msg.lParam >> 16) & 0xFF);
    const int rc = ToUnicodeEx(
        static_cast<UINT>(vk), scanCode, keyState, buf, static_cast<int>(std::size(buf)), 0x4, hkl);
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
        if (m_commandPalette.IsOpen()) {
            m_commandPalette.Hide(true);
            return true;
        }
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
        if (vk == 'Q' && !shift) { RequestExitApplication(); return true; }
        if (vk == 'T' && !shift) { OpenNewTab(nullptr, true); return true; }
        if (vk == 'T' && shift) { ReopenClosedTab(); return true; }
        if (vk == 'K' && shift) {
            if (ActiveTabIndex().has_value()) DuplicateTab(*ActiveTabIndex());
            return true;
        }
        if (vk == 'B' && shift) { ToggleBookmarkBar(); return true; }
        if (vk == 'E' && shift) { ToggleNavPane(); return true; }
        if (vk == 'N' && shift) { CreateNewFolderInActiveTab(); return true; }
        if (vk == 'C' && shift) { CopySelectedPathsOrCurrentFolder(); return true; }
        if (vk == 'P') { OpenCommandPalette(shift); return true; }
        if (vk == 'F' && shift) { OpenQuickSearch(L"/", false); return true; }
        if (vk == 'F' && !shift) { OpenQuickSearch(L"", false); return true; }
        if ((vk == 'W' || vk == VK_F4) && !shift) {
            if (ActiveTabIndex().has_value()) CloseTab(*ActiveTabIndex());
            return true;
        }
        if (vk == VK_TAB || vk == VK_NEXT || vk == VK_PRIOR) {
            const auto& pane = ActivePane();
            if (pane.tabs.size() > 1 && pane.activeIndex.has_value()) {
                const bool backward = (vk == VK_PRIOR) || (vk == VK_TAB && shift);
                const size_t n = pane.tabs.size();
                const size_t next = backward ? (*pane.activeIndex + n - 1) % n : (*pane.activeIndex + 1) % n;
                SwitchToTab(next);
            }
            return true;
        }
        if (vk >= '1' && vk <= '9' && !shift) {
            const auto& pane = ActivePane();
            size_t target = (vk == '9' && pane.tabs.size() > 9)
                                ? (pane.tabs.size() - 1)
                                : static_cast<size_t>(vk - '1');
            if (target < pane.tabs.size()) SwitchToTab(target);
            return true;
        }
        if (vk == 'L' && !shift) { m_navBar.FocusAddressBar(); return true; }
        if (vk == 'R' && !shift) {
            if (auto* t = ActiveTab()) {
                t->Refresh();
                if (t->FolderSizesEnabled()) SyncFolderSizePanel(true);
            }
            return true;
        }
    }

    if (alt && !ctrl) {
        if (vk == 'P' && !shift) { TogglePreviewPane(); return true; }
        if (vk == 'P' && shift) { ToggleDetailsPane(); return true; }
        if (shift) {
            if (vk == 'C') { TransferSelectedToOppositePane(false); return true; }
            if (vk == 'M') { TransferSelectedToOppositePane(true); return true; }
            if (vk == 'S') { SyncOppositePaneToActive(); return true; }
            if (vk == 'X') { SwapPanesFolders(); return true; }
            if (vk == 'O') { OpenSelectedOrCurrentInOppositePane(); return true; }
            if (vk == 'Z') { ToggleActiveTabFolderSizes(); return true; }
        }
        if (!shift) {
            if (vk == 'D') { m_navBar.FocusAddressBar(); return true; }
            if (vk == VK_LEFT) { if (auto* t = ActiveTab()) t->GoBack(); return true; }
            if (vk == VK_RIGHT) { if (auto* t = ActiveTab()) t->GoForward(); return true; }
            if (vk == VK_UP) { if (auto* t = ActiveTab()) t->GoUp(); return true; }
        }
    }

    if (!ctrl && !alt && !shift) {
        if (vk == VK_F5) {
            if (auto* t = ActiveTab()) {
                t->Refresh();
                if (t->FolderSizesEnabled()) SyncFolderSizePanel(true);
            }
            return true;
        }
        if (vk == VK_F3) { ToggleSplitView(); return true; }
        if (vk == VK_F6 && m_splitView) { SetActivePane(1 - m_activePane); return true; }
    }

    return false;
}

bool MainWindow::TranslateActiveViewAccelerator(MSG& msg) {
    if (m_splitView && m_activePane == 1) {
        if (const auto* left = PaneActiveTab(0); left && left->IsNavPaneHwnd(GetFocus())) {
            return false;
        }
    }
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
            if (defRes != 0) return defRes;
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
        if (res != HTCLIENT) return res;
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
            if (m_tabStrip.IsMaxButtonPoint(stripPt)) {
                return HTMAXBUTTON;
            }
            if (m_tabStrip.IsCaptionDragPoint(stripPt)) {
                return HTCAPTION;
            }
        }
        return HTCLIENT;
    }

    case WM_NCMOUSEMOVE: {
        const bool isMax = (wParam == HTMAXBUTTON);
        m_tabStrip.SetExternalMaxHover(isMax);
        if (isMax && !m_trackingNcMouse) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE | TME_NONCLIENT, m_hwnd, 0};
            TrackMouseEvent(&tme);
            m_trackingNcMouse = true;
        }
        return DefWindowProcW(m_hwnd, msg, wParam, lParam);
    }

    case WM_NCMOUSELEAVE:
        m_trackingNcMouse = false;
        m_maxBtnPressed = false;
        m_tabStrip.SetExternalMaxHover(false);
        return DefWindowProcW(m_hwnd, msg, wParam, lParam);

    case WM_NCLBUTTONDOWN:
        if (wParam == HTMAXBUTTON) {
            m_maxBtnPressed = true;
            return 0;
        }
        m_maxBtnPressed = false;
        return DefWindowProcW(m_hwnd, msg, wParam, lParam);

    case WM_NCLBUTTONUP:
        if (wParam == HTMAXBUTTON) {
            const bool shouldToggle = m_maxBtnPressed;
            m_maxBtnPressed = false;
            if (shouldToggle) {
                ShowWindow(m_hwnd, IsZoomed(m_hwnd) ? SW_RESTORE : SW_MAXIMIZE);
            }
            return 0;
        }
        m_maxBtnPressed = false;
        return DefWindowProcW(m_hwnd, msg, wParam, lParam);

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

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(m_hwnd, &ps);
        PaintMainWindow(hdc);
        EndPaint(m_hwnd, &ps);
        return 0;
    }

    case WM_SETCURSOR:
        if (m_splitView && LOWORD(lParam) == HTCLIENT) {
            if (m_draggingSplitter) {
                SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                return TRUE;
            }
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(m_hwnd, &pt);
            if (PtInRect(&m_splitterRect, pt)) {
                SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                return TRUE;
            }
        }
        return DefWindowProcW(m_hwnd, msg, wParam, lParam);

    case WM_MOUSEMOVE: {
        if (m_splitView) {
            if (!m_trackingMouse) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
                TrackMouseEvent(&tme);
                m_trackingMouse = true;
            }
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (m_draggingSplitter) {
                const RECT area = ComputeViewAreaBounds();
                const int totalW = std::max<int>(1, area.right - area.left);
                const int splitterW = Scale(kSplitterWidthDip);
                const int minW = std::min<int>(Scale(kMinPaneWidthDip), std::max<int>(60, (totalW - splitterW) / 2));
                const int clampedX = std::clamp(static_cast<int>(pt.x - splitterW / 2), minW, std::max(minW, totalW - minW - splitterW));
                m_splitRatio = std::clamp(static_cast<double>(clampedX) / static_cast<double>(totalW), 0.2, 0.8);
                LayoutSplitPanes();
                return 0;
            }
            const bool hov = (PtInRect(&m_splitterRect, pt) != FALSE);
            if (hov != m_hoverSplitter) {
                m_hoverSplitter = hov;
                InvalidateRect(m_hwnd, &m_splitterRect, FALSE);
            }
        }
        return DefWindowProcW(m_hwnd, msg, wParam, lParam);
    }

    case WM_MOUSELEAVE:
        m_trackingMouse = false;
        if (m_hoverSplitter) {
            m_hoverSplitter = false;
            InvalidateRect(m_hwnd, &m_splitterRect, FALSE);
        }
        return 0;

    case WM_LBUTTONDOWN:
        if (m_splitView) {
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (PtInRect(&m_splitterRect, pt)) {
                m_draggingSplitter = true;
                SetCapture(m_hwnd);
                return 0;
            }
            if (PtInRect(&m_paneCloseRightRect, pt)) {
                ToggleSplitView();
                return 0;
            }
            if (PtInRect(&m_paneHeaderRect[0], pt)) {
                SetActivePane(0);
                return 0;
            }
            if (PtInRect(&m_paneHeaderRect[1], pt)) {
                SetActivePane(1);
                return 0;
            }
        }
        return DefWindowProcW(m_hwnd, msg, wParam, lParam);

    case WM_LBUTTONUP:
        if (m_draggingSplitter) {
            m_draggingSplitter = false;
            m_hoverSplitter = false;
            ReleaseCapture();
            if (!IsRectEmpty(&m_splitterRect)) {
                InvalidateRect(m_hwnd, &m_splitterRect, FALSE);
            }
            ScheduleSessionSave();
            return 0;
        }
        return DefWindowProcW(m_hwnd, msg, wParam, lParam);

    case WM_CAPTURECHANGED:
        if (m_draggingSplitter || m_hoverSplitter) {
            m_draggingSplitter = false;
            m_hoverSplitter = false;
            if (!IsRectEmpty(&m_splitterRect)) {
                InvalidateRect(m_hwnd, &m_splitterRect, FALSE);
            }
        }
        return 0;

    case WM_ACTIVATE: {
        const bool active = (LOWORD(wParam) != WA_INACTIVE);
        const HWND otherHwnd = reinterpret_cast<HWND>(lParam);
        if (!active &&
            ((m_quickSearch.Hwnd() && otherHwnd == m_quickSearch.Hwnd()) ||
             (m_commandPalette.Hwnd() && otherHwnd == m_commandPalette.Hwnd()))) {
            m_tabStrip.SetWindowActive(true);
            return 0;
        }
        m_tabStrip.SetWindowActive(active);
        if (!active) {
            m_maxBtnPressed = false;
            m_bookmarkMenu.DismissAll();
            m_navBar.DismissAutocomplete();
            m_quickSearch.Hide(false);
            m_commandPalette.Hide(false);
        }
        return 0;
    }

    case WM_SIZE:
        m_tabStrip.SetMaximized(wParam == SIZE_MAXIMIZED);
        if (wParam == SIZE_MINIMIZED) {
            m_bookmarkMenu.DismissAll();
            m_navBar.DismissAutocomplete();
            m_quickSearch.Hide(false);
            m_commandPalette.Hide(false);
        } else {
            m_bookmarkMenu.DismissAll();
            LayoutChildren();
            m_navBar.RepositionAutocomplete();
            if (m_quickSearch.IsOpen()) {
                m_quickSearch.Reposition(ComputeViewBoundsScreen(), m_dpi);
            }
            if (m_commandPalette.IsOpen()) {
                RECT wr{};
                GetWindowRect(m_hwnd, &wr);
                m_commandPalette.Reposition(wr, m_dpi);
            }
            ScheduleSessionSave();
        }
        return 0;

    case WM_MOVE:
        m_bookmarkMenu.DismissAll();
        m_navBar.RepositionAutocomplete();
        if (m_quickSearch.IsOpen()) {
            m_quickSearch.Reposition(ComputeViewBoundsScreen(), m_dpi);
        }
        if (m_commandPalette.IsOpen()) {
            RECT wr{};
            GetWindowRect(m_hwnd, &wr);
            m_commandPalette.Reposition(wr, m_dpi);
        }
        ScheduleSessionSave();
        return 0;

    case WM_DPICHANGED: {
        m_dpi = HIWORD(wParam);
        m_bookmarkMenu.DismissAll();
        m_navBar.DismissAutocomplete();
        m_backBuffer.Reset();
        UpdateWindowIcons();
        LOGFONTW lf{};
        lf.lfHeight = -MulDiv(9, static_cast<int>(m_dpi), 72);
        lf.lfWeight = FW_SEMIBOLD;
        lf.lfCharSet = DEFAULT_CHARSET;
        lf.lfQuality = CLEARTYPE_QUALITY;
        wcscpy_s(lf.lfFaceName, L"Segoe UI");
        m_paneHeaderFont.reset(CreateFontIndirectW(&lf));

        m_tabStrip.SetDpi(m_dpi);
        m_navBar.SetDpi(m_dpi);
        m_bookmarkBar.SetDpi(m_dpi);
        m_folderSizePanel.SetDpi(m_dpi);
        m_trayIcon.UpdateDpi(m_dpi);
        const auto* suggested = reinterpret_cast<const RECT*>(lParam);
        SetWindowPos(
            m_hwnd, nullptr, suggested->left, suggested->top,
            suggested->right - suggested->left, suggested->bottom - suggested->top,
            SWP_NOZORDER | SWP_NOACTIVATE);
        LayoutChildren();
        if (m_quickSearch.IsOpen()) {
            m_quickSearch.Reposition(ComputeViewBoundsScreen(), m_dpi);
        }
        if (m_commandPalette.IsOpen()) {
            RECT wr{};
            GetWindowRect(m_hwnd, &wr);
            m_commandPalette.Reposition(wr, m_dpi);
        }
        return 0;
    }

    case WM_SETFOCUS:
        if (auto* active = ActiveTab()) active->FocusView();
        return 0;

    case WM_TIMER:
        if (wParam == kSessionSaveTimerId) {
            KillTimer(m_hwnd, kSessionSaveTimerId);
            SaveSessionAsync();
            return 0;
        }
        if (wParam == kIdleHibernateTimerId) {
            if (m_config.idle_tab_hibernate_seconds > 0) {
                HibernateIdleTabs(static_cast<ULONGLONG>(m_config.idle_tab_hibernate_seconds) * 1000ULL);
            }
            return 0;
        }
        if (wParam == kTrayHibernateTimerId) {
            KillTimer(m_hwnd, kTrayHibernateTimerId);
            if (!IsWindowVisible(m_hwnd)) {
                HibernateForTray();
            }
            return 0;
        }
        return DefWindowProcW(m_hwnd, msg, wParam, lParam);

    case WM_DEVICECHANGE:
        if (wParam == DBT_DEVICEREMOVECOMPLETE || wParam == DBT_DEVICEARRIVAL) {
            m_navBar.DismissAutocomplete();
            m_navBar.ClearAutocompleteCache();
            if (wParam == DBT_DEVICEREMOVECOMPLETE) {
                ValidateTabsAndRecoverInvalidPaths();
            }
        }
        return DefWindowProcW(m_hwnd, msg, wParam, lParam);

    case WM_APP_GO_UP:
        if (auto* active = ActiveTab()) active->GoUp();
        return 0;

    case WM_APP_GO_BACK:
        if (auto* active = ActiveTab()) active->GoBack();
        return 0;

    case WM_APP_GO_FORWARD:
        if (auto* active = ActiveTab()) active->GoForward();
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

    case WM_APP_OPEN_BG_ITEM:
        while (!m_pendingBgItems.empty()) {
            BgItemRequest req = std::move(m_pendingBgItems.front());
            m_pendingBgItems.pop_front();
            UniquePidl pidl;
            if (auto* active = ActiveTab(); active && !req.itemName.empty()) {
                pidl = active->ResolveFolderPidlByDisplayName(req.itemName);
            }
            if (pidl) {
                OpenNewTab(pidl.get(), false);
            } else if (!req.fallbackPath.empty()) {
                OpenNewTabPath(req.fallbackPath, false);
            }
        }
        return 0;

    case WM_APP_REDIRECT_NAV_TO_RIGHT: {
        UniquePidl target = std::move(m_pendingRightNavPidl);
        if (target && m_splitView) {
            if (auto* right = PaneActiveTab(1)) {
                if (!right->IsInitialized()) {
                    right->EnsureInitialized(m_hwnd, ComputePaneViewBounds(1));
                }
                right->SetVisible(true);
                right->NavigateToPidl(target.get());
            }
        }
        return 0;
    }

    case WM_APP_IPC_DISPATCH:
        m_ipcServer.ProcessPendingRequests();
        return 0;

    case WM_APP_WIN_E:
        if (!IsWindowVisible(m_hwnd)) {
            RestoreFromTray();
        } else {
            BringToForeground();
            OpenNewTab(nullptr, true);
        }
        return 0;

    case WM_APP_TRAY_ICON:
        m_trayIcon.HandleTrayMessage(lParam);
        return 0;

    case WM_APP_TAB_ICON_READY:
        RefreshTabStrip();
        return 0;

    case WM_SETTINGCHANGE:
        if (m_tabStrip.Hwnd()) InvalidateRect(m_tabStrip.Hwnd(), nullptr, FALSE);
        if (m_navBar.Hwnd()) InvalidateRect(m_navBar.Hwnd(), nullptr, FALSE);
        if (m_bookmarkBar.Hwnd()) InvalidateRect(m_bookmarkBar.Hwnd(), nullptr, FALSE);
        if (m_folderSizePanel.Hwnd() && m_folderSizePanel.IsVisible()) {
            InvalidateRect(m_folderSizePanel.Hwnd(), nullptr, FALSE);
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return DefWindowProcW(m_hwnd, msg, wParam, lParam);

    case WM_APP_QS_CHUNK:
        ProcessQuickSearchChunk();
        return 0;

    case WM_APP_FOLDER_SIZE_UPDATE: {
        const auto snap = m_folderSizeCalc.LatestSnapshot();
        if (auto* active = ActiveTab(); active && active->FolderSizesEnabled() &&
            active->Id() == m_folderSizeTabId &&
            _wcsicmp(snap.rootPath.c_str(), m_folderSizePath.c_str()) == 0) {
            m_folderSizePanel.SetSnapshot(snap);
        }
        return 0;
    }

    case WM_CLOSE:
        if (!m_forceQuit && m_config.close_to_tray) {
            SaveSessionNow();
            m_navBar.DismissAutocomplete();
            m_quickSearch.Hide(false);
            m_commandPalette.Hide(false);
            m_bookmarkMenu.DismissAll();
            ShowWindow(m_hwnd, SW_HIDE);
            UpdateTrayPresence();
            ArmTrayHibernateTimer();
            return 0;
        }
        KillTimer(m_hwnd, kSessionSaveTimerId);
        KillTimer(m_hwnd, kIdleHibernateTimerId);
        KillTimer(m_hwnd, kTrayHibernateTimerId);
        SaveSessionNow();
        DestroyWindow(m_hwnd);
        return 0;

    case WM_DESTROY:
        KillTimer(m_hwnd, kSessionSaveTimerId);
        KillTimer(m_hwnd, kIdleHibernateTimerId);
        KillTimer(m_hwnd, kTrayHibernateTimerId);
        m_backBuffer.Reset();
        m_trayIcon.Hide();
        m_bookmarkMenu.DismissAll();
        m_quickSearch.Hide(false);
        m_commandPalette.Hide(false);
        m_ipcServer.Stop();
        m_winEHook.Uninstall();
        m_mouseHook.Uninstall();
        m_bookmarkBar.Destroy();
        m_folderSizeCalc.Cancel();
        m_folderSizePanel.Destroy();
        m_tabStrip.Destroy();
        for (auto& pane : m_panes) {
            for (auto& tab : pane.tabs) {
                if (tab) tab->Destroy();
            }
            pane.tabs.clear();
            pane.activeIndex.reset();
        }
        StopSessionWorker();
        m_iconCache.Shutdown();
        PostQuitMessage(0);
        return 0;

    default:
        if (m_msgTaskbarCreated != 0 && msg == m_msgTaskbarCreated) {
            m_trayIcon.ReRegister();
            return 0;
        }
        return DefWindowProcW(m_hwnd, msg, wParam, lParam);
    }
}

void MainWindow::UpdateWindowIcons() {
    if (!m_hwnd) return;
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
