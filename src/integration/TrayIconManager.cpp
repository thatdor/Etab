#include "integration/TrayIconManager.h"

#include "app/I18n.h"
#include "resource.h"

#include <shellapi.h>

namespace etab {
namespace {

constexpr UINT kTrayIconId = 1;

}  // namespace

TrayIconManager::~TrayIconManager() {
    Hide();
}

bool TrayIconManager::Show(HWND ownerHwnd, UINT callbackMsg, TrayIconCallbacks callbacks) {
    if (!ownerHwnd || !IsWindow(ownerHwnd) || callbackMsg == 0) {
        return false;
    }
    m_ownerHwnd = ownerHwnd;
    m_callbackMsg = callbackMsg;
    m_callbacks = std::move(callbacks);

    if (m_visible) {
        return true;
    }

    if (!m_icon) {
        const HINSTANCE hInst = GetModuleHandleW(nullptr);
        const UINT dpi = GetDpiForWindow(ownerHwnd);
        const int smW = GetSystemMetricsForDpi(SM_CXSMICON, dpi ? dpi : 96);
        const int smH = GetSystemMetricsForDpi(SM_CYSMICON, dpi ? dpi : 96);
        m_icon.reset(static_cast<HICON>(LoadImageW(
            hInst, MAKEINTRESOURCEW(IDI_ETAB_APP), IMAGE_ICON, smW, smH, LR_DEFAULTCOLOR)));
        if (!m_icon) {
            m_icon.reset(CopyIcon(LoadIconW(nullptr, IDI_APPLICATION)));
        }
    }

    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = m_ownerHwnd;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = m_callbackMsg;
    nid.hIcon = m_icon.get();
    wcscpy_s(nid.szTip, L"Etab");

    if (!Shell_NotifyIconW(NIM_ADD, &nid)) {
        return false;
    }
    nid.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &nid);
    m_visible = true;
    return true;
}

void TrayIconManager::Hide() {
    if (m_visible && m_ownerHwnd) {
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = m_ownerHwnd;
        nid.uID = kTrayIconId;
        Shell_NotifyIconW(NIM_DELETE, &nid);
    }
    m_visible = false;
}

bool TrayIconManager::ReRegister() {
    if (!m_visible || !m_ownerHwnd || !IsWindow(m_ownerHwnd) || m_callbackMsg == 0) {
        return false;
    }
    m_visible = false;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = m_ownerHwnd;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = m_callbackMsg;
    nid.hIcon = m_icon.get();
    wcscpy_s(nid.szTip, L"Etab");

    if (!Shell_NotifyIconW(NIM_ADD, &nid)) {
        return false;
    }
    nid.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &nid);
    m_visible = true;
    return true;
}

void TrayIconManager::UpdateDpi(UINT dpi) {
    if (!m_ownerHwnd || !IsWindow(m_ownerHwnd)) {
        return;
    }
    const UINT effDpi = dpi ? dpi : 96;
    const HINSTANCE hInst = GetModuleHandleW(nullptr);
    const int smW = GetSystemMetricsForDpi(SM_CXSMICON, effDpi);
    const int smH = GetSystemMetricsForDpi(SM_CYSMICON, effDpi);
    wil::unique_hicon newIcon(static_cast<HICON>(LoadImageW(
        hInst, MAKEINTRESOURCEW(IDI_ETAB_APP), IMAGE_ICON, smW, smH, LR_DEFAULTCOLOR)));
    if (!newIcon) {
        return;
    }
    m_icon = std::move(newIcon);
    if (m_visible) {
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = m_ownerHwnd;
        nid.uID = kTrayIconId;
        nid.uFlags = NIF_ICON;
        nid.hIcon = m_icon.get();
        Shell_NotifyIconW(NIM_MODIFY, &nid);
    }
}

void TrayIconManager::ShowContextMenu() {
    if (!m_ownerHwnd || !IsWindow(m_ownerHwnd)) {
        return;
    }
    HMENU menu = CreatePopupMenu();
    if (!menu) {
        return;
    }

    enum Cmd : UINT {
        kShow = 1,
        kNewTab = 2,
        kSettings = 3,
        kExit = 4,
    };

    AppendMenuW(menu, MF_STRING, kShow, Tr(L"显示 Etab", L"Show Etab"));
    AppendMenuW(menu, MF_STRING, kNewTab, Tr(L"新建标签页", L"New Tab"));
    AppendMenuW(menu, MF_STRING, kSettings, Tr(L"设置...", L"Settings..."));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kExit, Tr(L"退出 Etab", L"Exit Etab"));
    SetMenuDefaultItem(menu, kShow, FALSE);

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(m_ownerHwnd);
    const UINT cmd = TrackPopupMenu(
        menu,
        TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
        pt.x,
        pt.y,
        0,
        m_ownerHwnd,
        nullptr);
    DestroyMenu(menu);
    PostMessageW(m_ownerHwnd, WM_NULL, 0, 0);

    switch (cmd) {
    case kShow:
        if (m_callbacks.onShowWindow) m_callbacks.onShowWindow();
        break;
    case kNewTab:
        if (m_callbacks.onNewTab) m_callbacks.onNewTab();
        break;
    case kSettings:
        if (m_callbacks.onOpenSettings) m_callbacks.onOpenSettings();
        break;
    case kExit:
        if (m_callbacks.onExit) m_callbacks.onExit();
        break;
    default:
        break;
    }
}

void TrayIconManager::HandleTrayMessage(LPARAM lParam) {
    const UINT ev = LOWORD(lParam);
    if (ev == WM_LBUTTONUP || ev == WM_LBUTTONDBLCLK || ev == NIN_SELECT || ev == NIN_KEYSELECT) {
        if (m_callbacks.onShowWindow) {
            m_callbacks.onShowWindow();
        }
    } else if (ev == WM_RBUTTONUP || ev == WM_CONTEXTMENU) {
        ShowContextMenu();
    }
}

}  // namespace etab
