#include "shell/TabSession.h"

#include "app/I18n.h"

#include <shlobj.h>

#include <algorithm>
#include <cwctype>
#include <filesystem>

namespace etab {
namespace {

constexpr wchar_t kContainerClassName[] = L"EtabTabContainer";

std::wstring NormalizeFsPath(std::wstring_view path) {
    std::wstring s(path);
    for (auto& ch : s) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    while (s.size() > 3 && s.back() == L'\\') {
        s.pop_back();
    }
    return s;
}

std::wstring StripTrailingSlashForTarget(std::wstring_view path) {
    std::wstring s(path);
    while (s.size() > 3 && (s.back() == L'\\' || s.back() == L'/')) {
        s.pop_back();
    }
    return s;
}

}  // namespace

TabSession::TabSession(uint64_t id,
                       PCIDLIST_ABSOLUTE initialPidl,
                       bool showStatusBar,
                       StateChangedCallback onStateChanged,
                       PaneVisibilityConfig paneVis,
                       IconCache* iconCache,
                       HWND iconNotifyHwnd,
                       UINT iconNotifyMsg)
    : m_id(id),
      m_iconCache(iconCache),
      m_iconNotifyHwnd(iconNotifyHwnd),
      m_iconNotifyMsg(iconNotifyMsg),
      m_paneVis(paneVis),
      m_lastAccessTick(GetTickCount64()),
      m_onStateChanged(std::move(onStateChanged)) {
    m_paneVis.statusBar = showStatusBar;
    if (initialPidl) {
        m_currentPidl = ClonePidl(initialPidl);
    } else {
        m_currentPidl = GetKnownFolderPidl(FOLDERID_ComputerFolder);
    }
    RefreshMetadataFromPidl(m_currentPidl.get());
    if (m_currentPidl) {
        m_history.push_back(TabHistoryItem{
            .pidl = ClonePidl(m_currentPidl.get()),
            .title = m_title,
            .path = m_addressPath,
        });
        m_historyIndex = 0;
    }
}

TabSession::~TabSession() {
    Destroy();
}

void TabSession::EnsureContainerClassRegistered(HINSTANCE hInst) {
    static bool s_registered = false;
    if (s_registered) {
        return;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = &TabSession::ContainerWndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = kContainerClassName;
    if (RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
        s_registered = true;
    }
}

LRESULT CALLBACK TabSession::ContainerWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }

    auto* self = reinterpret_cast<TabSession*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_TIMER && wParam == kPendingSelectTimerId && self) {
        self->TryApplyPendingSelection();
        return 0;
    }
    if (msg == WM_ERASEBKGND && self && self->m_initialized) {
        return 1;
    }
    if (msg == WM_NCDESTROY) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool TabSession::EnsureInitialized(HWND parentHwnd, const RECT& bounds) {
    if (m_initialized) {
        return true;
    }
    if (!parentHwnd || !IsWindow(parentHwnd)) {
        return false;
    }

    const HINSTANCE hInst = GetModuleHandleW(nullptr);
    EnsureContainerClassRegistered(hInst);

    const int width = std::max<int>(1, bounds.right - bounds.left);
    const int height = std::max<int>(1, bounds.bottom - bounds.top);

    m_containerHwnd = CreateWindowExW(
        0,
        kContainerClassName,
        L"",
        WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
        bounds.left,
        bounds.top,
        width,
        height,
        parentHwnd,
        nullptr,
        hInst,
        this);
    if (!m_containerHwnd) {
        return false;
    }

    HRESULT hr = CoCreateInstance(
        CLSID_ExplorerBrowser,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&m_browser));
    if (FAILED(hr) || !m_browser) {
        Destroy();
        return false;
    }

    // EBO_SHOWFRAMES is required so ExplorerBrowser renders panes and
    // queries SID_ExplorerPaneVisibility from our site.
    m_browser->SetOptions(EBO_SHOWFRAMES | EBO_NOBORDER);

    m_site.attach(new ExplorerSite(this));
    if (auto ows = m_browser.try_query<IObjectWithSite>()) {
        ows->SetSite(static_cast<IServiceProvider*>(m_site.get()));
    }

    FOLDERSETTINGS fs{};
    fs.ViewMode = static_cast<UINT>(FVM_AUTO);
    fs.fFlags = FWF_NONE;

    RECT localRc{0, 0, width, height};
    hr = m_browser->Initialize(m_containerHwnd, &localRc, &fs);
    if (FAILED(hr)) {
        Destroy();
        return false;
    }

    hr = m_browser->Advise(static_cast<IExplorerBrowserEvents*>(m_site.get()), &m_adviseCookie);
    if (FAILED(hr)) {
        m_adviseCookie = 0;
    }

    m_initialized = true;
    Touch();

    UniquePidl fallbackPidl;
    PCIDLIST_ABSOLUTE target = m_currentPidl.get();
    if (!target) {
        fallbackPidl = GetKnownFolderPidl(FOLDERID_ComputerFolder);
        target = fallbackPidl.get();
    }
    if (!m_savedSelectedFilePath.empty() && m_pendingSelectFilePath.empty()) {
        m_pendingSelectFilePath = std::move(m_savedSelectedFilePath);
        m_pendingSelectRetries = 0;
        m_pendingSelectEdit = false;
    }
    m_savedSelectedFilePath.clear();
    if (target) {
        BrowseToIdListProgrammatic(target, SBSP_ABSOLUTE);
    }

    return true;
}

void TabSession::Hibernate() {
    if (m_initialized) {
        std::wstring saved;
        const auto selPaths = SelectedItemPaths();
        if (!selPaths.empty()) {
            saved = selPaths.front();
        } else {
            const std::wstring name = SelectedItemName();
            const std::wstring fsDir = CurrentFileSystemPath();
            if (!name.empty() && !fsDir.empty()) {
                saved = (std::filesystem::path(fsDir) / name).wstring();
            }
        }
        m_savedSelectedFilePath = std::move(saved);

        if (m_browser) {
            wil::com_ptr<IFolderView2> folderView;
            if (SUCCEEDED(m_browser->GetCurrentView(IID_PPV_ARGS(&folderView))) && folderView) {
                FOLDERVIEWMODE vm = FVM_AUTO;
                int iconSz = -1;
                if (SUCCEEDED(folderView->GetViewModeAndIconSize(&vm, &iconSz))) {
                    m_savedViewMode = vm;
                    m_savedIconSize = iconSz;
                }
            }
        }
    }
    Destroy();
}

void TabSession::Destroy() {
    ClearPendingSelection();
    if (m_site) {
        m_site->Detach();
    }

    if (m_browser) {
        if (m_adviseCookie != 0) {
            m_browser->Unadvise(m_adviseCookie);
            m_adviseCookie = 0;
        }
        if (auto ows = m_browser.try_query<IObjectWithSite>()) {
            ows->SetSite(nullptr);
        }
        m_browser->Destroy();
        m_browser.reset();
    }

    m_site.reset();

    if (m_containerHwnd && IsWindow(m_containerHwnd)) {
        DestroyWindow(m_containerHwnd);
    }
    m_containerHwnd = nullptr;
    m_initialized = false;
    m_visible = false;
}

void TabSession::ApplyPaneVisibility(const PaneVisibilityConfig& vis, HWND parentHwnd, const RECT& bounds) {
    const bool changed = (m_paneVis.statusBar != vis.statusBar ||
                          m_paneVis.navPane != vis.navPane ||
                          m_paneVis.previewPane != vis.previewPane ||
                          m_paneVis.detailsPane != vis.detailsPane);
    m_paneVis = vis;
    if (!changed || !m_initialized) {
        return;
    }

    const bool wasVisible = m_visible;
    if (!wasVisible) {
        Hibernate();
        return;
    }

    const bool hadFocus = IsFileViewFocused();
    Hibernate();
    if (EnsureInitialized(parentHwnd, bounds)) {
        SetVisible(true);
        if (hadFocus) {
            FocusView();
        }
    }
}

void TabSession::SetBounds(const RECT& bounds) {
    if (!m_containerHwnd) {
        return;
    }
    const int width = std::max<int>(1, bounds.right - bounds.left);
    const int height = std::max<int>(1, bounds.bottom - bounds.top);

    SetWindowPos(
        m_containerHwnd,
        nullptr,
        bounds.left,
        bounds.top,
        width,
        height,
        SWP_NOZORDER | SWP_NOACTIVATE);

    if (m_browser) {
        RECT localRc{0, 0, width, height};
        m_browser->SetRect(nullptr, localRc);
    }
}

void TabSession::SetVisible(bool visible) {
    m_visible = visible;
    if (m_containerHwnd && IsWindow(m_containerHwnd)) {
        ShowWindow(m_containerHwnd, visible ? SW_SHOW : SW_HIDE);
    }
}

bool TabSession::NavigateToPidl(PCIDLIST_ABSOLUTE pidl) {
    if (!pidl) {
        return false;
    }
    m_savedSelectedFilePath.clear();
    if (!m_initialized) {
        m_currentPidl = ClonePidl(pidl);
        RefreshMetadataFromPidl(m_currentPidl.get());
        if (m_onStateChanged) {
            m_onStateChanged(*this);
        }
        return true;
    }
    return SUCCEEDED(BrowseToIdListProgrammatic(pidl, SBSP_ABSOLUTE));
}

bool TabSession::NavigateToPath(std::wstring_view path) {
    ClearPendingSelection();
    m_savedSelectedFilePath.clear();
    UniquePidl pidl = ParsePathToPidl(path);
    if (!pidl) {
        return false;
    }
    return NavigateToPidl(pidl.get());
}

bool TabSession::NavigateAndSelectFile(std::wstring_view filePath) {
    ClearPendingSelection();
    const std::wstring cleanPath = StripTrailingSlashForTarget(filePath);
    if (cleanPath.empty()) {
        return false;
    }
    std::filesystem::path target(cleanPath);
    std::filesystem::path parent = target.parent_path();
    if (parent.empty() || target.filename().empty() ||
        NormalizeFsPath(parent.wstring()) == NormalizeFsPath(cleanPath)) {
        return NavigateToPath(cleanPath);
    }

    UniquePidl parentPidl = ParsePathToPidl(parent.wstring());
    if (!parentPidl) {
        return false;
    }

    if (!m_initialized) {
        m_currentPidl = std::move(parentPidl);
        RefreshMetadataFromPidl(m_currentPidl.get());
        if (m_history.empty()) {
            m_history.push_back(TabHistoryItem{
                .pidl = ClonePidl(m_currentPidl.get()),
                .title = m_title,
                .path = m_addressPath,
            });
            m_historyIndex = 0;
        } else if (m_historyIndex >= 0 && static_cast<size_t>(m_historyIndex) < m_history.size()) {
            m_history[static_cast<size_t>(m_historyIndex)].pidl = ClonePidl(m_currentPidl.get());
            m_history[static_cast<size_t>(m_historyIndex)].title = m_title;
            m_history[static_cast<size_t>(m_historyIndex)].path = m_addressPath;
        }
        m_pendingSelectFilePath = cleanPath;
        m_pendingSelectRetries = 0;
        m_pendingSelectEdit = false;
        if (m_onStateChanged) {
            m_onStateChanged(*this);
        }
        return true;
    }

    const std::wstring curFs = CurrentFileSystemPath();
    if (!curFs.empty() && NormalizeFsPath(curFs) == NormalizeFsPath(parent.wstring())) {
        m_pendingSelectFilePath = cleanPath;
        m_pendingSelectRetries = 0;
        m_pendingSelectEdit = false;
        TryApplyPendingSelection();
        return true;
    }

    m_pendingSelectFilePath = cleanPath;
    m_pendingSelectRetries = 0;
    m_pendingSelectEdit = false;
    if (!NavigateToPidl(parentPidl.get())) {
        ClearPendingSelection();
        return false;
    }
    return true;
}

bool TabSession::SelectFileInCurrentView(std::wstring_view filePath, bool beginEdit, bool focusItem) {
    if (!m_browser || filePath.empty()) {
        return false;
    }

    wil::com_ptr<IFolderView2> folderView;
    if (FAILED(m_browser->GetCurrentView(IID_PPV_ARGS(&folderView))) || !folderView) {
        return false;
    }

    const std::wstring cleanPath = StripTrailingSlashForTarget(filePath);
    std::wstring name = std::filesystem::path(cleanPath).filename().wstring();

    UniquePidl relPidl;
    wil::com_ptr<IShellFolder> shellFolder;
    if (!name.empty() &&
        SUCCEEDED(folderView->GetFolder(IID_PPV_ARGS(&shellFolder))) &&
        shellFolder) {
        PIDLIST_RELATIVE rawRel = nullptr;
        if (SUCCEEDED(shellFolder->ParseDisplayName(
                nullptr,
                nullptr,
                name.data(),
                nullptr,
                &rawRel,
                nullptr)) &&
            rawRel) {
            relPidl.reset(rawRel);
        }
    }

    UniquePidl fullPidl;
    PCUITEMID_CHILD childPidl = nullptr;
    if (relPidl) {
        childPidl = ILFindLastID(relPidl.get());
    } else {
        fullPidl = ParsePathToPidl(cleanPath);
        if (!fullPidl) {
            return false;
        }
        childPidl = ILFindLastID(fullPidl.get());
    }
    if (!childPidl) {
        return false;
    }

    DWORD flags = SVSI_SELECT | SVSI_DESELECTOTHERS | SVSI_ENSUREVISIBLE;
    if (focusItem || beginEdit) {
        flags |= SVSI_FOCUSED;
    }
    if (beginEdit) {
        FocusView();
        flags |= SVSI_EDIT;
    }

    const HRESULT hr = folderView->SelectAndPositionItems(
        1,
        &childPidl,
        nullptr,
        flags);
    return SUCCEEDED(hr);
}

bool TabSession::CanGoBack() const noexcept {
    return m_historyIndex > 0 && static_cast<size_t>(m_historyIndex) < m_history.size();
}

bool TabSession::CanGoForward() const noexcept {
    return m_historyIndex >= 0 && static_cast<size_t>(m_historyIndex + 1) < m_history.size();
}

bool TabSession::NavigateToHistoryIndexWithOp(size_t index, PendingHistoryOp op) {
    if (index >= m_history.size() || static_cast<int>(index) == m_historyIndex) {
        return false;
    }
    if (!m_history[index].pidl) {
        return false;
    }
    ClearPendingSelection();
    if (!m_initialized) {
        m_historyIndex = static_cast<int>(index);
        m_currentPidl = ClonePidl(m_history[index].pidl.get());
        RefreshMetadataFromPidl(m_currentPidl.get());
        m_history[index].title = m_title;
        m_history[index].path = m_addressPath;
        if (m_onStateChanged) {
            m_onStateChanged(*this);
        }
        return true;
    }

    m_pendingHistoryOp = op;
    m_pendingHistoryTarget = static_cast<int>(index);
    if (FAILED(BrowseToIdListProgrammatic(m_history[index].pidl.get(), SBSP_ABSOLUTE))) {
        m_pendingHistoryOp = PendingHistoryOp::Normal;
        m_pendingHistoryTarget = -1;
        return false;
    }
    return true;
}

bool TabSession::NavigateToHistoryIndex(size_t index) {
    return NavigateToHistoryIndexWithOp(index, PendingHistoryOp::Jump);
}

bool TabSession::CanCreateNewFolder() const {
    const std::wstring fs = CurrentFileSystemPath();
    if (fs.empty()) {
        return false;
    }
    const DWORD attrs = GetFileAttributesW(fs.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

bool TabSession::CreateNewFolder(std::wstring* outCreatedPath) {
    if (!CanCreateNewFolder()) {
        return false;
    }

    const std::filesystem::path dir(CurrentFileSystemPath());
    const std::wstring baseName = Tr(L"新建文件夹", L"New folder");
    std::error_code ec;
    std::filesystem::path candidate = dir / baseName;
    if (std::filesystem::exists(candidate, ec)) {
        bool found = false;
        for (int n = 2; n <= 999; ++n) {
            candidate = dir / (baseName + L" (" + std::to_wstring(n) + L")");
            ec.clear();
            if (!std::filesystem::exists(candidate, ec)) {
                found = true;
                break;
            }
        }
        if (!found) {
            return false;
        }
    }

    if (!CreateDirectoryW(candidate.c_str(), nullptr)) {
        return false;
    }

    SHChangeNotify(SHCNE_MKDIR, SHCNF_PATHW | SHCNF_FLUSHNOWAIT, candidate.c_str(), nullptr);
    if (outCreatedPath) {
        *outCreatedPath = candidate.wstring();
    }

    ClearPendingSelection();
    m_pendingSelectFilePath = candidate.wstring();
    m_pendingSelectRetries = 0;
    m_pendingSelectEdit = true;
    FocusView();
    TryApplyPendingSelection();
    return true;
}

bool TabSession::GoBack() {
    if (!m_browser) {
        return false;
    }
    if (CanGoBack()) {
        return NavigateToHistoryIndexWithOp(static_cast<size_t>(m_historyIndex - 1), PendingHistoryOp::Back);
    }
    return SUCCEEDED(BrowseToIdListProgrammatic(nullptr, SBSP_NAVIGATEBACK));
}

bool TabSession::GoForward() {
    if (!m_browser) {
        return false;
    }
    if (CanGoForward()) {
        return NavigateToHistoryIndexWithOp(static_cast<size_t>(m_historyIndex + 1), PendingHistoryOp::Forward);
    }
    return false;
}

bool TabSession::GoUp() {
    if (!m_browser) {
        return false;
    }
    const std::wstring prevFs = CurrentFileSystemPath();
    const bool selectPrev = (prevFs.size() > 3);
    if (selectPrev) {
        ClearPendingSelection();
        m_pendingSelectFilePath = prevFs;
        m_pendingSelectRetries = 0;
        m_pendingSelectEdit = false;
    }
    if (SUCCEEDED(BrowseToIdListProgrammatic(nullptr, SBSP_PARENT))) {
        return true;
    }
    // Fallback for namespaces where SBSP_PARENT fails (e.g. certain virtual/drive transitions):
    // clone current PIDL, strip last ID, and browse directly.
    if (m_currentPidl) {
        UniquePidl parentPidl = ClonePidl(m_currentPidl.get());
        if (parentPidl && ILRemoveLastID(parentPidl.get()) &&
            !ILIsEqual(parentPidl.get(), m_currentPidl.get())) {
            if (SUCCEEDED(BrowseToIdListProgrammatic(parentPidl.get(), SBSP_ABSOLUTE))) {
                return true;
            }
        }
    }
    if (selectPrev) {
        ClearPendingSelection();
    }
    return false;
}

bool TabSession::Refresh() {
    if (!m_browser) {
        return false;
    }
    wil::com_ptr<IShellView> shellView;
    if (FAILED(m_browser->GetCurrentView(IID_PPV_ARGS(&shellView))) || !shellView) {
        return false;
    }
    return SUCCEEDED(shellView->Refresh());
}

void TabSession::FocusView() {
    if (!m_browser) {
        return;
    }
    wil::com_ptr<IShellView> shellView;
    if (SUCCEEDED(m_browser->GetCurrentView(IID_PPV_ARGS(&shellView))) && shellView) {
        shellView->UIActivate(SVUIA_ACTIVATE_FOCUS);
        HWND viewHwnd = nullptr;
        if (SUCCEEDED(shellView->GetWindow(&viewHwnd)) && viewHwnd && IsWindow(viewHwnd)) {
            SetFocus(viewHwnd);
        }
    }
}

bool TabSession::TranslateAccelerator(MSG* pMsg) {
    if (!m_browser || !pMsg) {
        return false;
    }
    wil::com_ptr<IShellView> shellView;
    if (FAILED(m_browser->GetCurrentView(IID_PPV_ARGS(&shellView))) || !shellView) {
        return false;
    }
    return shellView->TranslateAccelerator(pMsg) == S_OK;
}

HRESULT TabSession::BrowseToIdListProgrammatic(PCUIDLIST_RELATIVE pidl, UINT flags) {
    if (!m_browser) {
        return E_FAIL;
    }
    ++m_programmaticNavDepth;
    const HRESULT hr = m_browser->BrowseToIDList(pidl, flags);
    --m_programmaticNavDepth;
    return hr;
}

bool TabSession::OnNavigationPending(PCIDLIST_ABSOLUTE pidl) {
    if (m_programmaticNavDepth == 0 && m_onNavigationPending && pidl) {
        if (!m_onNavigationPending(*this, pidl)) {
            return false;
        }
    }
    return true;
}

void TabSession::OnViewCreated(IShellView* /*view*/) {}

void TabSession::OnNavigationComplete(PCIDLIST_ABSOLUTE pidl) {
    if (pidl) {
        m_currentPidl = ClonePidl(pidl);
        RefreshMetadataFromPidl(m_currentPidl.get());
    } else if (m_browser) {
        wil::com_ptr<IFolderView2> fv;
        wil::com_ptr<IPersistFolder2> pf2;
        PIDLIST_ABSOLUTE curPidl = nullptr;
        if (SUCCEEDED(m_browser->GetCurrentView(IID_PPV_ARGS(&fv))) && fv &&
            SUCCEEDED(fv->GetFolder(IID_PPV_ARGS(&pf2))) && pf2 &&
            SUCCEEDED(pf2->GetCurFolder(&curPidl)) && curPidl) {
            m_currentPidl.reset(curPidl);
            RefreshMetadataFromPidl(m_currentPidl.get());
        }
    }

    if (m_pendingHistoryOp != PendingHistoryOp::Normal &&
        m_pendingHistoryTarget >= 0 &&
        static_cast<size_t>(m_pendingHistoryTarget) < m_history.size()) {
        m_historyIndex = m_pendingHistoryTarget;
        m_history[static_cast<size_t>(m_historyIndex)].title = m_title;
        m_history[static_cast<size_t>(m_historyIndex)].path = m_addressPath;
    } else if (m_currentPidl) {
        if (m_historyIndex >= 0 &&
            static_cast<size_t>(m_historyIndex) < m_history.size() &&
            m_history[static_cast<size_t>(m_historyIndex)].pidl &&
            ILIsEqual(m_history[static_cast<size_t>(m_historyIndex)].pidl.get(), m_currentPidl.get())) {
            m_history[static_cast<size_t>(m_historyIndex)].title = m_title;
            m_history[static_cast<size_t>(m_historyIndex)].path = m_addressPath;
        } else {
            if (m_historyIndex >= 0 && static_cast<size_t>(m_historyIndex + 1) < m_history.size()) {
                m_history.resize(static_cast<size_t>(m_historyIndex) + 1);
            }
            m_history.push_back(TabHistoryItem{
                .pidl = ClonePidl(m_currentPidl.get()),
                .title = m_title,
                .path = m_addressPath,
            });
            constexpr size_t kMaxTabHistory = 50;
            while (m_history.size() > kMaxTabHistory) {
                m_history.erase(m_history.begin());
            }
            m_historyIndex = static_cast<int>(m_history.size()) - 1;
        }
    }
    m_pendingHistoryOp = PendingHistoryOp::Normal;
    m_pendingHistoryTarget = -1;

    if (m_savedViewMode.has_value() && m_browser) {
        wil::com_ptr<IFolderView2> folderView;
        if (SUCCEEDED(m_browser->GetCurrentView(IID_PPV_ARGS(&folderView))) && folderView) {
            folderView->SetViewModeAndIconSize(*m_savedViewMode, m_savedIconSize);
        }
        m_savedViewMode.reset();
        m_savedIconSize = -1;
    }

    ++m_navCompleteCount;
    if (!m_pendingSelectFilePath.empty()) {
        m_pendingSelectRetries = 0;
        TryApplyPendingSelection();
    }
    if (m_onStateChanged) {
        m_onStateChanged(*this);
    }
}

void TabSession::OnNavigationFailed(PCIDLIST_ABSOLUTE /*pidl*/) {
    m_pendingHistoryOp = PendingHistoryOp::Normal;
    m_pendingHistoryTarget = -1;
    ClearPendingSelection();
    if (m_onStateChanged) {
        m_onStateChanged(*this);
    }
}

void TabSession::ClearPendingSelection() {
    if (m_containerHwnd && IsWindow(m_containerHwnd)) {
        KillTimer(m_containerHwnd, kPendingSelectTimerId);
    }
    m_pendingSelectFilePath.clear();
    m_pendingSelectChildPidl.reset();
    m_pendingSelectRetries = 0;
    m_pendingSelectEdit = false;
}

void TabSession::TryApplyPendingSelection() {
    if (m_pendingSelectFilePath.empty()) {
        ClearPendingSelection();
        return;
    }

    const std::wstring cleanPath = StripTrailingSlashForTarget(m_pendingSelectFilePath);
    if (m_pendingSelectRetries >= 5 && !m_pendingSelectEdit &&
        GetFileAttributesW(cleanPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        ClearPendingSelection();
        return;
    }

    const std::wstring targetName = std::filesystem::path(cleanPath).filename().wstring();
    bool selectedOk = false;
    if (m_pendingSelectChildPidl && m_browser) {
        wil::com_ptr<IFolderView2> folderView;
        if (SUCCEEDED(m_browser->GetCurrentView(IID_PPV_ARGS(&folderView))) && folderView) {
            PCUITEMID_CHILD childPidl = ILFindLastID(m_pendingSelectChildPidl.get());
            if (childPidl) {
                DWORD flags = SVSI_SELECT | SVSI_DESELECTOTHERS | SVSI_ENSUREVISIBLE | SVSI_FOCUSED;
                if (m_pendingSelectEdit) {
                    FocusView();
                    flags |= SVSI_EDIT;
                }
                selectedOk = SUCCEEDED(folderView->SelectAndPositionItems(1, &childPidl, nullptr, flags));
            }
        }
    } else {
        if (m_browser && !targetName.empty()) {
            wil::com_ptr<IFolderView2> folderView;
            wil::com_ptr<IShellFolder> shellFolder;
            if (SUCCEEDED(m_browser->GetCurrentView(IID_PPV_ARGS(&folderView))) && folderView &&
                SUCCEEDED(folderView->GetFolder(IID_PPV_ARGS(&shellFolder))) && shellFolder) {
                PIDLIST_RELATIVE rawRel = nullptr;
                std::wstring nameCopy = targetName;
                if (SUCCEEDED(shellFolder->ParseDisplayName(
                        nullptr, nullptr, nameCopy.data(), nullptr, &rawRel, nullptr)) && rawRel) {
                    m_pendingSelectChildPidl.reset(rawRel);
                }
            }
        }
        selectedOk = SelectFileInCurrentView(m_pendingSelectFilePath, m_pendingSelectEdit);
    }

    if (selectedOk) {
        const std::wstring selected = SelectedItemName();
        if (!selected.empty() && _wcsicmp(selected.c_str(), targetName.c_str()) == 0) {
            if (!m_pendingSelectEdit) {
                FocusView();
            }
            ClearPendingSelection();
            return;
        }
    }

    if (m_containerHwnd && IsWindow(m_containerHwnd) && m_pendingSelectRetries < 45) {
        ++m_pendingSelectRetries;
        const UINT delayMs = (m_pendingSelectRetries < 10) ? 30 : ((m_pendingSelectRetries < 25) ? 60 : 120);
        SetTimer(m_containerHwnd, kPendingSelectTimerId, delayMs, nullptr);
    } else {
        ClearPendingSelection();
    }
}

std::wstring TabSession::CurrentFileSystemPath() const {
    if (!m_currentPidl) {
        return {};
    }
    return GetDisplayNameFromPidl(m_currentPidl.get(), SIGDN_FILESYSPATH);
}

std::wstring TabSession::SelectedItemName() const {
    if (!m_browser) {
        return {};
    }
    wil::com_ptr<IFolderView2> folderView;
    if (FAILED(m_browser->GetCurrentView(IID_PPV_ARGS(&folderView))) || !folderView) {
        return {};
    }
    wil::com_ptr<IShellItemArray> items;
    if (FAILED(folderView->GetSelection(FALSE, &items)) || !items) {
        return {};
    }
    DWORD count = 0;
    if (FAILED(items->GetCount(&count)) || count == 0) {
        return {};
    }
    wil::com_ptr<IShellItem> first;
    if (FAILED(items->GetItemAt(0, &first)) || !first) {
        return {};
    }
    wil::unique_cotaskmem_string name;
    if (SUCCEEDED(first->GetDisplayName(SIGDN_PARENTRELATIVEPARSING, &name)) && name) {
        return std::wstring(name.get());
    }
    if (SUCCEEDED(first->GetDisplayName(SIGDN_NORMALDISPLAY, &name)) && name) {
        return std::wstring(name.get());
    }
    return {};
}

std::vector<std::wstring> TabSession::SelectedItemPaths() const {
    std::vector<std::wstring> result;
    if (!m_browser) {
        return result;
    }
    wil::com_ptr<IFolderView2> folderView;
    if (FAILED(m_browser->GetCurrentView(IID_PPV_ARGS(&folderView))) || !folderView) {
        return result;
    }
    wil::com_ptr<IShellItemArray> items;
    if (FAILED(folderView->GetSelection(FALSE, &items)) || !items) {
        return result;
    }
    DWORD count = 0;
    if (FAILED(items->GetCount(&count)) || count == 0) {
        return result;
    }

    result.reserve(count);
    for (DWORD i = 0; i < count; ++i) {
        wil::com_ptr<IShellItem> item;
        if (FAILED(items->GetItemAt(i, &item)) || !item) {
            continue;
        }
        wil::unique_cotaskmem_string path;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path && path.get()[0] != L'\0') {
            result.emplace_back(path.get());
            continue;
        }
        if (SUCCEEDED(item->GetDisplayName(SIGDN_DESKTOPABSOLUTEPARSING, &path)) && path && path.get()[0] != L'\0') {
            result.emplace_back(path.get());
            continue;
        }
        if (SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &path)) && path && path.get()[0] != L'\0') {
            result.emplace_back(path.get());
        }
    }
    return result;
}

size_t TabSession::GetCurrentViewItemCount() const {
    if (!m_browser) {
        return 0;
    }
    wil::com_ptr<IFolderView2> folderView;
    if (FAILED(m_browser->GetCurrentView(IID_PPV_ARGS(&folderView))) || !folderView) {
        return 0;
    }
    int count = 0;
    if (FAILED(folderView->ItemCount(SVGIO_ALLVIEW, &count)) || count < 0) {
        return 0;
    }
    return static_cast<size_t>(count);
}

std::vector<ViewItemEntry> TabSession::EnumerateCurrentViewItems(size_t maxItems,
                                                                 size_t startIndex,
                                                                 size_t* outTotalCount) const {
    std::vector<ViewItemEntry> result;
    if (outTotalCount) {
        *outTotalCount = 0;
    }
    if (!m_browser || maxItems == 0) {
        return result;
    }

    // Fast path for regular filesystem directories: avoids per-item COM/IShellItem overhead.
    const std::wstring fsDir = CurrentFileSystemPath();
    if (!fsDir.empty()) {
        std::wstring base = fsDir;
        if (base.back() != L'\\' && base.back() != L'/') {
            base.push_back(L'\\');
        }
        const std::wstring pattern = base + L"*";
        SHELLSTATE ss{};
        SHGetSetSettings(&ss, SSF_SHOWALLOBJECTS | SSF_SHOWSUPERHIDDEN, FALSE);
        const bool showHidden = (ss.fShowAllObjects != FALSE);
        const bool showSuperHidden = (ss.fShowSuperHidden != FALSE);

        WIN32_FIND_DATAW ffd{};
        HANDLE hFind = FindFirstFileExW(
            pattern.c_str(), FindExInfoBasic, &ffd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (hFind != INVALID_HANDLE_VALUE) {
            size_t total = 0;
            const size_t endIndex = startIndex + maxItems;
            result.reserve(std::min<size_t>(maxItems, 512));
            do {
                const wchar_t* name = ffd.cFileName;
                if (name[0] == L'.' && (name[1] == L'\0' || (name[1] == L'.' && name[2] == L'\0'))) {
                    continue;
                }
                const DWORD attrs = ffd.dwFileAttributes;
                const bool isHidden = (attrs & FILE_ATTRIBUTE_HIDDEN) != 0;
                const bool isSystem = (attrs & FILE_ATTRIBUTE_SYSTEM) != 0;
                if (isHidden && isSystem && !showSuperHidden) {
                    continue;
                }
                if (isHidden && !showHidden) {
                    continue;
                }
                if (total >= startIndex && total < endIndex) {
                    ViewItemEntry entry;
                    entry.displayName = name;
                    entry.parsingName = name;
                    entry.fullPath = base + name;
                    entry.isFolder = (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
                    result.push_back(std::move(entry));
                }
                ++total;
            } while (FindNextFileW(hFind, &ffd));
            FindClose(hFind);
            if (outTotalCount) {
                *outTotalCount = total;
            }
            return result;
        }
    }

    wil::com_ptr<IFolderView2> folderView;
    if (FAILED(m_browser->GetCurrentView(IID_PPV_ARGS(&folderView))) || !folderView) {
        return result;
    }
    wil::com_ptr<IShellItemArray> items;
    if (FAILED(folderView->Items(SVGIO_ALLVIEW, IID_PPV_ARGS(&items))) || !items) {
        return result;
    }
    DWORD count = 0;
    if (FAILED(items->GetCount(&count)) || count == 0) {
        return result;
    }
    if (outTotalCount) {
        *outTotalCount = static_cast<size_t>(count);
    }
    if (startIndex >= count) {
        return result;
    }

    const size_t endIndex = std::min<size_t>(count, startIndex + maxItems);
    result.reserve(endIndex - startIndex);
    for (DWORD i = static_cast<DWORD>(startIndex); i < static_cast<DWORD>(endIndex); ++i) {
        wil::com_ptr<IShellItem> item;
        if (FAILED(items->GetItemAt(i, &item)) || !item) {
            continue;
        }
        ViewItemEntry entry;
        wil::unique_cotaskmem_string str;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_PARENTRELATIVEPARSING, &str)) && str) {
            entry.parsingName = str.get();
        }
        str.reset();
        if (SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &str)) && str) {
            entry.displayName = str.get();
        }
        if (entry.parsingName.empty()) {
            entry.parsingName = entry.displayName;
        }
        if (entry.displayName.empty()) {
            entry.displayName = entry.parsingName;
        }
        if (entry.displayName.empty()) {
            continue;
        }
        str.reset();
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &str)) && str) {
            entry.fullPath = str.get();
        }
        SFGAOF attrs = 0;
        if (SUCCEEDED(item->GetAttributes(SFGAO_FOLDER | SFGAO_STREAM, &attrs))) {
            entry.isFolder = ((attrs & SFGAO_FOLDER) != 0) && ((attrs & SFGAO_STREAM) == 0);
        }
        if (entry.fullPath.empty()) {
            PIDLIST_ABSOLUTE rawPidl = nullptr;
            if (SUCCEEDED(SHGetIDListFromObject(item.get(), &rawPidl)) && rawPidl) {
                entry.absolutePidl.reset(rawPidl);
            }
        }
        result.push_back(std::move(entry));
    }
    return result;
}

UniquePidl TabSession::ResolveFolderPidlByDisplayName(std::wstring_view displayName) const {
    if (!m_browser || displayName.empty()) {
        return nullptr;
    }
    wil::com_ptr<IFolderView2> folderView;
    if (FAILED(m_browser->GetCurrentView(IID_PPV_ARGS(&folderView))) || !folderView) {
        return nullptr;
    }
    wil::com_ptr<IShellItemArray> items;
    if (FAILED(folderView->Items(SVGIO_ALLVIEW, IID_PPV_ARGS(&items))) || !items) {
        return nullptr;
    }
    DWORD count = 0;
    if (FAILED(items->GetCount(&count)) || count == 0) {
        return nullptr;
    }

    const std::wstring target(displayName);
    for (DWORD i = 0; i < count; ++i) {
        wil::com_ptr<IShellItem> item;
        if (FAILED(items->GetItemAt(i, &item)) || !item) {
            continue;
        }

        SFGAOF attrs = 0;
        if (FAILED(item->GetAttributes(SFGAO_FOLDER | SFGAO_STREAM, &attrs))) {
            continue;
        }
        if ((attrs & SFGAO_FOLDER) == 0 || (attrs & SFGAO_STREAM) != 0) {
            continue;
        }

        bool matched = false;
        wil::unique_cotaskmem_string str;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &str)) && str &&
            _wcsicmp(str.get(), target.c_str()) == 0) {
            matched = true;
        }
        if (!matched) {
            str.reset();
            if (SUCCEEDED(item->GetDisplayName(SIGDN_PARENTRELATIVEPARSING, &str)) && str &&
                _wcsicmp(str.get(), target.c_str()) == 0) {
                matched = true;
            }
        }
        if (matched) {
            PIDLIST_ABSOLUTE rawPidl = nullptr;
            if (SUCCEEDED(SHGetIDListFromObject(item.get(), &rawPidl)) && rawPidl) {
                return UniquePidl(rawPidl);
            }
        }
    }
    return nullptr;
}

bool TabSession::SelectItemByAbsolutePidl(PCIDLIST_ABSOLUTE absPidl, bool focusView, bool focusItem) {
    if (!m_browser || !absPidl) {
        return false;
    }
    PCUITEMID_CHILD childPidl = ILFindLastID(absPidl);
    if (!childPidl) {
        return false;
    }
    wil::com_ptr<IFolderView2> folderView;
    if (FAILED(m_browser->GetCurrentView(IID_PPV_ARGS(&folderView))) || !folderView) {
        return false;
    }
    DWORD flags = SVSI_SELECT | SVSI_DESELECTOTHERS | SVSI_ENSUREVISIBLE;
    if (focusItem || focusView) {
        flags |= SVSI_FOCUSED;
    }
    const HRESULT hr = folderView->SelectAndPositionItems(
        1,
        &childPidl,
        nullptr,
        flags);
    if (SUCCEEDED(hr) && focusView) {
        FocusView();
    }
    return SUCCEEDED(hr);
}

bool TabSession::IsFileViewFocused() const {
    if (!m_initialized || !m_containerHwnd || !IsWindow(m_containerHwnd)) {
        return false;
    }
    const HWND focus = GetFocus();
    if (!focus) {
        return false;
    }
    if (focus != m_containerHwnd && !IsChild(m_containerHwnd, focus)) {
        return false;
    }
    wchar_t cls[64]{};
    if (GetClassNameW(focus, cls, static_cast<int>(std::size(cls))) > 0) {
        if (_wcsicmp(cls, L"Edit") == 0 || _wcsicmp(cls, L"SysTreeView32") == 0) {
            return false;
        }
    }
    return true;
}

bool TabSession::IsNavPaneHwnd(HWND hwnd) const {
    if (!m_initialized || !m_containerHwnd || !hwnd || !IsWindow(m_containerHwnd)) {
        return false;
    }
    if (hwnd != m_containerHwnd && !IsChild(m_containerHwnd, hwnd)) {
        return false;
    }
    HWND cur = hwnd;
    while (cur && cur != m_containerHwnd) {
        wchar_t cls[64]{};
        if (GetClassNameW(cur, cls, static_cast<int>(std::size(cls))) > 0) {
            if (_wcsicmp(cls, L"SysTreeView32") == 0 ||
                _wcsicmp(cls, L"NamespaceTreeControl") == 0 ||
                _wcsicmp(cls, L"ProperTreeHost") == 0) {
                return true;
            }
        }
        cur = GetParent(cur);
    }
    return false;
}

HICON TabSession::Icon() const {
    if (m_iconCache && m_currentPidl) {
        return m_iconCache->GetIconForPidlOrRequest(
            m_currentPidl.get(), m_addressPath, m_iconNotifyHwnd, m_iconNotifyMsg);
    }
    return m_icon.get();
}

void TabSession::RefreshMetadataFromPidl(PCIDLIST_ABSOLUTE pidl) {
    if (!pidl) {
        m_title = L"New Tab";
        m_addressPath.clear();
        m_icon.reset();
        return;
    }

    auto display = GetDisplayNameFromPidl(pidl, SIGDN_NORMALDISPLAY);
    m_title = display.empty() ? L"Folder" : std::move(display);
    m_addressPath = GetEditablePathFromPidl(pidl);
    if (m_iconCache) {
        m_icon.reset();
        m_iconCache->GetIconForPidlOrRequest(pidl, m_addressPath, m_iconNotifyHwnd, m_iconNotifyMsg);
    } else {
        m_icon = GetSmallIconFromPidl(pidl);
    }
}

}  // namespace etab
