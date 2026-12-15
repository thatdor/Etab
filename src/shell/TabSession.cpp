#include "shell/TabSession.h"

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

}  // namespace

TabSession::TabSession(uint64_t id,
                       PCIDLIST_ABSOLUTE initialPidl,
                       bool showStatusBar,
                       StateChangedCallback onStateChanged)
    : m_id(id),
      m_showStatusBar(showStatusBar),
      m_lastAccessTick(GetTickCount64()),
      m_onStateChanged(std::move(onStateChanged)) {
    if (initialPidl) {
        m_currentPidl = ClonePidl(initialPidl);
    } else {
        m_currentPidl = GetKnownFolderPidl(FOLDERID_ComputerFolder);
    }
    RefreshMetadataFromPidl(m_currentPidl.get());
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

    // EBO_SHOWFRAMES is required so ExplorerBrowser renders the NavPane and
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
    if (target) {
        m_browser->BrowseToIDList(target, SBSP_ABSOLUTE);
    }

    return true;
}

void TabSession::Hibernate() {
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
    if (!m_initialized) {
        m_currentPidl = ClonePidl(pidl);
        RefreshMetadataFromPidl(m_currentPidl.get());
        if (m_onStateChanged) {
            m_onStateChanged(*this);
        }
        return true;
    }
    return SUCCEEDED(m_browser->BrowseToIDList(pidl, SBSP_ABSOLUTE));
}

bool TabSession::NavigateToPath(std::wstring_view path) {
    ClearPendingSelection();
    UniquePidl pidl = ParsePathToPidl(path);
    if (!pidl) {
        return false;
    }
    return NavigateToPidl(pidl.get());
}

bool TabSession::NavigateAndSelectFile(std::wstring_view filePath) {
    ClearPendingSelection();
    if (filePath.empty()) {
        return false;
    }
    std::filesystem::path target(filePath);
    std::filesystem::path parent = target.parent_path();
    if (parent.empty()) {
        return NavigateToPath(filePath);
    }

    if (m_initialized) {
        const std::wstring curFs = CurrentFileSystemPath();
        if (!curFs.empty() && NormalizeFsPath(curFs) == NormalizeFsPath(parent.wstring())) {
            if (SelectFileInCurrentView(filePath)) {
                return true;
            }
        }
    }

    UniquePidl parentPidl = ParsePathToPidl(parent.wstring());
    if (!parentPidl) {
        return false;
    }
    m_pendingSelectFilePath = std::wstring(filePath);
    m_pendingSelectRetries = 0;
    if (!NavigateToPidl(parentPidl.get())) {
        ClearPendingSelection();
        return false;
    }
    return true;
}

bool TabSession::SelectFileInCurrentView(std::wstring_view filePath) {
    if (!m_browser || filePath.empty()) {
        return false;
    }
    UniquePidl fullPidl = ParsePathToPidl(filePath);
    if (!fullPidl) {
        return false;
    }
    PCUITEMID_CHILD childPidl = ILFindLastID(fullPidl.get());
    if (!childPidl) {
        return false;
    }

    wil::com_ptr<IFolderView2> folderView;
    if (FAILED(m_browser->GetCurrentView(IID_PPV_ARGS(&folderView))) || !folderView) {
        return false;
    }

    const HRESULT hr = folderView->SelectAndPositionItems(
        1,
        &childPidl,
        nullptr,
        SVSI_SELECT | SVSI_DESELECTOTHERS | SVSI_ENSUREVISIBLE | SVSI_FOCUSED);
    return SUCCEEDED(hr);
}

bool TabSession::GoBack() {
    if (!m_browser) {
        return false;
    }
    return SUCCEEDED(m_browser->BrowseToIDList(nullptr, SBSP_NAVIGATEBACK));
}

bool TabSession::GoForward() {
    if (!m_browser) {
        return false;
    }
    return SUCCEEDED(m_browser->BrowseToIDList(nullptr, SBSP_NAVIGATEFORWARD));
}

bool TabSession::GoUp() {
    if (!m_browser) {
        return false;
    }
    if (SUCCEEDED(m_browser->BrowseToIDList(nullptr, SBSP_PARENT))) {
        return true;
    }
    // Fallback for namespaces where SBSP_PARENT fails (e.g. certain virtual/drive transitions):
    // clone current PIDL, strip last ID, and browse directly.
    if (m_currentPidl) {
        UniquePidl parentPidl = ClonePidl(m_currentPidl.get());
        if (parentPidl && ILRemoveLastID(parentPidl.get()) &&
            !ILIsEqual(parentPidl.get(), m_currentPidl.get())) {
            return SUCCEEDED(m_browser->BrowseToIDList(parentPidl.get(), SBSP_ABSOLUTE));
        }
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

void TabSession::OnNavigationPending(PCIDLIST_ABSOLUTE /*pidl*/) {}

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
    ++m_navCompleteCount;
    if (!m_pendingSelectFilePath.empty()) {
        TryApplyPendingSelection();
    }
    if (m_onStateChanged) {
        m_onStateChanged(*this);
    }
}

void TabSession::OnNavigationFailed(PCIDLIST_ABSOLUTE /*pidl*/) {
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
    m_pendingSelectRetries = 0;
}

void TabSession::TryApplyPendingSelection() {
    if (m_pendingSelectFilePath.empty()) {
        ClearPendingSelection();
        return;
    }

    const std::wstring targetName =
        std::filesystem::path(m_pendingSelectFilePath).filename().wstring();
    SelectFileInCurrentView(m_pendingSelectFilePath);

    const std::wstring selected = SelectedItemName();
    if (!selected.empty() && _wcsicmp(selected.c_str(), targetName.c_str()) == 0) {
        ClearPendingSelection();
        return;
    }

    if (m_containerHwnd && IsWindow(m_containerHwnd) && m_pendingSelectRetries < 50) {
        ++m_pendingSelectRetries;
        SetTimer(m_containerHwnd, kPendingSelectTimerId, 30, nullptr);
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
    m_icon = GetSmallIconFromPidl(pidl);
}

}  // namespace etab
