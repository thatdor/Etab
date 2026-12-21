#include "input/MouseHookManager.h"

#include "ui/BookmarkPopupMenu.h"

#include <wil/resource.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iterator>

namespace etab {
namespace {

bool IsWindowClassName(HWND hwnd, const wchar_t* target) {
    if (!hwnd || !IsWindow(hwnd)) {
        return false;
    }
    wchar_t cls[64]{};
    if (GetClassNameW(hwnd, cls, static_cast<int>(std::size(cls))) == 0) {
        return false;
    }
    return _wcsicmp(cls, target) == 0;
}

}  // namespace

MouseHookManager* MouseHookManager::s_instance = nullptr;

MouseHookManager::~MouseHookManager() {
    Uninstall();
}

bool MouseHookManager::Install(IMouseHookHost* host) {
    Uninstall();
    m_host = host;
    m_lastClickTime = 0;
    m_lastClickHwnd = nullptr;
    m_hasPendingClick = false;
    m_midDownItemName.clear();
    m_midDownHwnd = nullptr;
    s_instance = this;
    m_hook = SetWindowsHookExW(WH_MOUSE, &MouseHookManager::MouseProc, nullptr, GetCurrentThreadId());
    return m_hook != nullptr;
}

void MouseHookManager::Uninstall() {
    if (m_hook) {
        UnhookWindowsHookEx(m_hook);
        m_hook = nullptr;
    }
    m_uia.reset();
    m_host = nullptr;
    m_lastClickTime = 0;
    m_lastClickHwnd = nullptr;
    m_hasPendingClick = false;
    m_midDownItemName.clear();
    m_midDownHwnd = nullptr;
    if (s_instance == this) {
        s_instance = nullptr;
    }
}

bool MouseHookManager::EnsureUiaInitialized() {
    if (m_uia) {
        return true;
    }
    HRESULT hr = CoCreateInstance(
        CLSID_CUIAutomation,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&m_uia));
    return SUCCEEDED(hr) && m_uia;
}

bool MouseHookManager::IsFileListWindow(HWND hwnd) const {
    if (!m_host || !hwnd || !IsWindow(hwnd)) {
        return false;
    }
    if (!m_host->IsAnyViewContainerHwnd(hwnd)) {
        return false;
    }
    return IsWindowClassName(hwnd, L"DirectUIHWND") || IsWindowClassName(hwnd, L"SysListView32");
}

bool MouseHookManager::IsMainWindowDescendant(HWND hwnd) const {
    if (!m_host || !hwnd || !IsWindow(hwnd)) {
        return false;
    }
    const HWND mainHwnd = m_host->GetMainHwnd();
    if (!mainHwnd) {
        return false;
    }
    return hwnd == mainHwnd || IsChild(mainHwnd, hwnd);
}

bool MouseHookManager::IsPointOnBlankFileView(POINT screenPt) {
    if (!EnsureUiaInitialized()) {
        return false;
    }
    wil::com_ptr<IUIAutomationElement> elem;
    if (FAILED(m_uia->ElementFromPoint(screenPt, &elem)) || !elem) {
        return false;
    }

    CONTROLTYPEID ctrlType = 0;
    if (FAILED(elem->get_CurrentControlType(&ctrlType))) {
        return false;
    }

    if (ctrlType == UIA_ListControlTypeId || ctrlType == UIA_PaneControlTypeId) {
        return true;
    }

    // In empty folders DirectUIHWND may show a centered static text label
    // ("This folder is empty." / "此文件夹为空。"); treat it as blank if its parent is the list.
    if (ctrlType == UIA_TextControlTypeId) {
        wil::com_ptr<IUIAutomationTreeWalker> walker;
        if (SUCCEEDED(m_uia->get_RawViewWalker(&walker)) && walker) {
            wil::com_ptr<IUIAutomationElement> cur = elem;
            for (int depth = 0; depth < 4 && cur; ++depth) {
                wil::com_ptr<IUIAutomationElement> parent;
                if (FAILED(walker->GetParentElement(cur.get(), &parent)) || !parent) {
                    break;
                }
                CONTROLTYPEID pType = 0;
                if (SUCCEEDED(parent->get_CurrentControlType(&pType))) {
                    if (pType == UIA_ListItemControlTypeId ||
                        pType == UIA_DataItemControlTypeId ||
                        pType == UIA_HeaderItemControlTypeId ||
                        pType == UIA_ButtonControlTypeId ||
                        pType == UIA_TreeItemControlTypeId) {
                        return false;
                    }
                    if (pType == UIA_ListControlTypeId) {
                        return true;
                    }
                }
                cur = std::move(parent);
            }
        }
    }

    return false;
}

std::wstring MouseHookManager::TryGetListItemNameAtPoint(POINT screenPt) {
    if (!EnsureUiaInitialized()) {
        return {};
    }
    wil::com_ptr<IUIAutomationElement> elem;
    if (FAILED(m_uia->ElementFromPoint(screenPt, &elem)) || !elem) {
        return {};
    }

    wil::com_ptr<IUIAutomationTreeWalker> walker;
    if (FAILED(m_uia->get_RawViewWalker(&walker)) || !walker) {
        return {};
    }

    wil::com_ptr<IUIAutomationElement> current = elem;
    for (int depth = 0; depth < 4 && current; ++depth) {
        CONTROLTYPEID ctrlType = 0;
        if (SUCCEEDED(current->get_CurrentControlType(&ctrlType)) &&
            (ctrlType == UIA_ListItemControlTypeId || ctrlType == UIA_DataItemControlTypeId)) {
            wil::unique_bstr name;
            if (SUCCEEDED(current->get_CurrentName(&name)) && name && name.get()[0] != L'\0') {
                return std::wstring(name.get());
            }
            return {};
        }

        wil::com_ptr<IUIAutomationElement> parent;
        if (FAILED(walker->GetParentElement(current.get(), &parent))) {
            break;
        }
        current = std::move(parent);
    }

    return {};
}

std::wstring MouseHookManager::TryGetFolderPathAtPoint(POINT screenPt) {
    if (!m_host) {
        return {};
    }
    const std::wstring baseFolder = m_host->GetActiveFolderFileSystemPath();
    if (baseFolder.empty()) {
        return {};
    }
    const std::wstring itemName = TryGetListItemNameAtPoint(screenPt);
    if (itemName.empty()) {
        return {};
    }
    const std::filesystem::path candidate = std::filesystem::path(baseFolder) / itemName;
    const DWORD attrs = GetFileAttributesW(candidate.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return candidate.wstring();
    }
    return {};
}

LRESULT CALLBACK MouseHookManager::MouseProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (s_instance && nCode == HC_ACTION) {
        try {
            LRESULT handled = s_instance->OnMouseEvent(nCode, wParam, lParam);
            if (handled != 0) {
                return handled;
            }
        } catch (...) {
        }
    }
    return CallNextHookEx(s_instance ? s_instance->m_hook : nullptr, nCode, wParam, lParam);
}

LRESULT MouseHookManager::OnMouseEvent(int nCode, WPARAM wParam, LPARAM lParam) {
    if (!m_host || !lParam) {
        return 0;
    }

    const auto* mhs = reinterpret_cast<const MOUSEHOOKSTRUCT*>(lParam);

    // 0. Notify host on mouse click inside main window (for dual-pane active switch).
    if (wParam == WM_LBUTTONDOWN || wParam == WM_RBUTTONDOWN || wParam == WM_MBUTTONDOWN) {
        if (IsMainWindowDescendant(mhs->hwnd)) {
            m_host->OnMouseDownInWindow(mhs->hwnd);
        }
    }

    // 1. Dismiss open bookmark popup menu chain on clicks outside popup windows.
    if (wParam == WM_LBUTTONDOWN || wParam == WM_RBUTTONDOWN ||
        wParam == WM_MBUTTONDOWN || wParam == WM_XBUTTONDOWN ||
        wParam == WM_NCLBUTTONDOWN || wParam == WM_NCRBUTTONDOWN ||
        wParam == WM_NCMBUTTONDOWN || wParam == WM_NCXBUTTONDOWN) {
        if (auto* menuCtrl = m_host->GetBookmarkMenuController(); menuCtrl && menuCtrl->IsOpen()) {
            if (!menuCtrl->IsMenuHwnd(mhs->hwnd) && !menuCtrl->IsPointInAnyMenu(mhs->pt)) {
                menuCtrl->DismissAll();
            }
        }
    }

    // 2. Mouse side buttons (XButton1 = Back, XButton2 = Forward) anywhere inside MainWindow.
    if (wParam == WM_XBUTTONDOWN || wParam == WM_NCXBUTTONDOWN) {
        if (IsMainWindowDescendant(mhs->hwnd)) {
            return 1;
        }
    }
    if (wParam == WM_XBUTTONUP || wParam == WM_NCXBUTTONUP) {
        if (IsMainWindowDescendant(mhs->hwnd)) {
            const auto* mhsex = reinterpret_cast<const MOUSEHOOKSTRUCTEX*>(lParam);
            const WORD xbtn = HIWORD(mhsex->mouseData);
            if (xbtn == XBUTTON1) {
                m_host->RequestGoBackFromHook();
                return 1;
            }
            if (xbtn == XBUTTON2) {
                m_host->RequestGoForwardFromHook();
                return 1;
            }
        }
    }

    // 3. Double-click blank area in file list -> Go Up.
    // Lazy UIA check: first click only records coordinates/time (zero UIA overhead).
    // Only invoke IUIAutomation when a second click arrives within double-click window.
    if (wParam == WM_LBUTTONDOWN && m_host->IsBlankDoubleClickGoUpEnabled()) {
        if (IsFileListWindow(mhs->hwnd) && !IsWindowClassName(GetFocus(), L"Edit")) {
            const ULONGLONG now = GetTickCount64();
            const UINT dblTime = GetDoubleClickTime();
            const int maxDx = std::max(4, GetSystemMetrics(SM_CXDOUBLECLK) / 2);
            const int maxDy = std::max(4, GetSystemMetrics(SM_CYDOUBLECLK) / 2);

            const bool isDoubleClick =
                m_hasPendingClick &&
                (m_lastClickHwnd == mhs->hwnd) &&
                (now - m_lastClickTime <= dblTime) &&
                (std::abs(mhs->pt.x - m_lastClickPt.x) <= maxDx) &&
                (std::abs(mhs->pt.y - m_lastClickPt.y) <= maxDy);

            if (isDoubleClick) {
                m_lastClickTime = 0;
                m_lastClickHwnd = nullptr;
                m_hasPendingClick = false;
                if (IsPointOnBlankFileView(mhs->pt)) {
                    m_host->RequestGoUpFromHook();
                    return 1;
                }
            } else {
                m_lastClickTime = now;
                m_lastClickPt = mhs->pt;
                m_lastClickHwnd = mhs->hwnd;
                m_hasPendingClick = true;
            }
        } else {
            m_lastClickTime = 0;
            m_lastClickHwnd = nullptr;
            m_hasPendingClick = false;
        }
    }

    if (wParam == WM_LBUTTONUP && m_hasPendingClick) {
        const int maxDx = std::max(4, GetSystemMetrics(SM_CXDOUBLECLK) / 2);
        const int maxDy = std::max(4, GetSystemMetrics(SM_CYDOUBLECLK) / 2);
        if (std::abs(mhs->pt.x - m_lastClickPt.x) > maxDx ||
            std::abs(mhs->pt.y - m_lastClickPt.y) > maxDy) {
            m_lastClickTime = 0;
            m_lastClickHwnd = nullptr;
            m_hasPendingClick = false;
        }
    }

    if (wParam == WM_LBUTTONDBLCLK && m_host->IsBlankDoubleClickGoUpEnabled()) {
        if (IsFileListWindow(mhs->hwnd) && !IsWindowClassName(GetFocus(), L"Edit")) {
            if (IsPointOnBlankFileView(mhs->pt)) {
                m_lastClickTime = 0;
                m_lastClickHwnd = nullptr;
                m_hasPendingClick = false;
                m_host->RequestGoUpFromHook();
                return 1;
            }
        }
    }

    // 4. Middle-click folder / drive item in file list -> Open in new background tab.
    // Pair WM_MBUTTONDOWN with WM_MBUTTONUP to suppress DirectUIHWND auto-scroll circle.
    if (wParam == WM_MBUTTONDOWN) {
        m_midDownItemName.clear();
        m_midDownHwnd = nullptr;
        if (IsFileListWindow(mhs->hwnd) && !IsWindowClassName(GetFocus(), L"Edit")) {
            const std::wstring itemName = TryGetListItemNameAtPoint(mhs->pt);
            if (!itemName.empty()) {
                m_midDownItemName = itemName;
                m_midDownPt = mhs->pt;
                m_midDownHwnd = mhs->hwnd;
                return 1;
            }
        }
    }

    if (wParam == WM_MBUTTONUP) {
        if (!m_midDownItemName.empty() && m_midDownHwnd == mhs->hwnd) {
            std::wstring itemName = std::move(m_midDownItemName);
            const POINT downPt = m_midDownPt;
            m_midDownItemName.clear();
            m_midDownHwnd = nullptr;
            if (std::abs(mhs->pt.x - downPt.x) <= 16 && std::abs(mhs->pt.y - downPt.y) <= 16) {
                std::wstring fallbackPath;
                const std::wstring baseFolder = m_host->GetActiveFolderFileSystemPath();
                if (!baseFolder.empty()) {
                    const std::filesystem::path candidate = std::filesystem::path(baseFolder) / itemName;
                    const DWORD attrs = GetFileAttributesW(candidate.c_str());
                    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                        fallbackPath = candidate.wstring();
                    }
                }
                m_host->RequestOpenBackgroundItemFromHook(itemName, fallbackPath);
            }
            return 1;
        }
        m_midDownItemName.clear();
        m_midDownHwnd = nullptr;
        if (IsFileListWindow(mhs->hwnd) && !IsWindowClassName(GetFocus(), L"Edit")) {
            const std::wstring itemName = TryGetListItemNameAtPoint(mhs->pt);
            if (!itemName.empty()) {
                std::wstring fallbackPath;
                const std::wstring baseFolder = m_host->GetActiveFolderFileSystemPath();
                if (!baseFolder.empty()) {
                    const std::filesystem::path candidate = std::filesystem::path(baseFolder) / itemName;
                    const DWORD attrs = GetFileAttributesW(candidate.c_str());
                    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                        fallbackPath = candidate.wstring();
                    }
                }
                m_host->RequestOpenBackgroundItemFromHook(itemName, fallbackPath);
                return 1;
            }
        }
    }

    (void)nCode;
    return 0;
}

}  // namespace etab
