#include "input/MouseHookManager.h"

#include "ui/BookmarkPopupMenu.h"

#include <wil/resource.h>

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
    const HWND container = m_host->GetActiveViewContainerHwnd();
    if (!container || (hwnd != container && !IsChild(container, hwnd))) {
        return false;
    }
    return IsWindowClassName(hwnd, L"DirectUIHWND") || IsWindowClassName(hwnd, L"SysListView32");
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

    return ctrlType == UIA_ListControlTypeId || ctrlType == UIA_PaneControlTypeId;
}

std::wstring MouseHookManager::TryGetFolderPathAtPoint(POINT screenPt) {
    if (!m_host || !EnsureUiaInitialized()) {
        return {};
    }
    const std::wstring baseFolder = m_host->GetActiveFolderFileSystemPath();
    if (baseFolder.empty()) {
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
                std::error_code ec;
                const std::filesystem::path candidate = std::filesystem::path(baseFolder) / name.get();
                const DWORD attrs = GetFileAttributesW(candidate.c_str());
                if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                    return candidate.wstring();
                }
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

LRESULT MouseHookManager::OnMouseEvent(int /*nCode*/, WPARAM wParam, LPARAM lParam) {
    if (!m_host || !lParam) {
        return 0;
    }

    const auto* mhs = reinterpret_cast<const MOUSEHOOKSTRUCT*>(lParam);

    // 1. Dismiss open bookmark popup menu chain on clicks outside popup windows.
    if (wParam == WM_LBUTTONDOWN || wParam == WM_RBUTTONDOWN ||
        wParam == WM_MBUTTONDOWN || wParam == WM_NCLBUTTONDOWN ||
        wParam == WM_NCRBUTTONDOWN || wParam == WM_NCMBUTTONDOWN) {
        if (auto* menuCtrl = m_host->GetBookmarkMenuController(); menuCtrl && menuCtrl->IsOpen()) {
            if (!menuCtrl->IsMenuHwnd(mhs->hwnd) && !menuCtrl->IsPointInAnyMenu(mhs->pt)) {
                menuCtrl->DismissAll();
            }
        }
    }

    // 2. Double-click blank area in file list -> Go Up.
    if (wParam == WM_LBUTTONDBLCLK && m_host->IsBlankDoubleClickGoUpEnabled()) {
        if (IsFileListWindow(mhs->hwnd) && !IsWindowClassName(GetFocus(), L"Edit")) {
            if (IsPointOnBlankFileView(mhs->pt)) {
                m_host->RequestGoUpFromHook();
                return 1;
            }
        }
    }

    // 3. Middle-click folder item in file list -> Open in new background tab.
    if (wParam == WM_MBUTTONUP) {
        if (IsFileListWindow(mhs->hwnd) && !IsWindowClassName(GetFocus(), L"Edit")) {
            std::wstring folderPath = TryGetFolderPathAtPoint(mhs->pt);
            if (!folderPath.empty()) {
                m_host->RequestOpenBackgroundFolderFromHook(folderPath);
                return 1;
            }
        }
    }

    return 0;
}

}  // namespace etab
