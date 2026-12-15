#include "ui/SettingsDialog.h"

#include <wil/resource.h>

#include <algorithm>
#include <string>

namespace etab {
namespace {

constexpr wchar_t kSettingsDlgClassName[] = L"EtabSettingsDialog";

constexpr int kIdOk = 2001;
constexpr int kIdCancel = 2002;
constexpr int kIdChkBookmarkBar = 2010;
constexpr int kIdChkStatusBar = 2011;
constexpr int kIdChkDblGoUp = 2012;
constexpr int kIdChkDblTabNew = 2013;
constexpr int kIdChkRestoreSession = 2014;
constexpr int kIdChkCloseMidClick = 2015;
constexpr int kIdEditBmWidth = 2020;
constexpr int kIdComboClipMode = 2021;
constexpr int kIdEditMaxLive = 2022;
constexpr int kIdEditDefaultPath = 2023;
constexpr int kIdChkTakeover = 2030;
constexpr int kIdChkWinE = 2031;

struct SettingsState {
    AppConfig cfg;
    bool folderTakeover = false;
    bool accepted = false;
    bool done = false;

    UINT dpi = 96;
    wil::unique_hfont font;
    HWND hwnd = nullptr;

    HWND chkBookmarkBar = nullptr;
    HWND chkStatusBar = nullptr;
    HWND chkDblGoUp = nullptr;
    HWND chkDblTabNew = nullptr;
    HWND chkRestoreSession = nullptr;
    HWND chkCloseMidClick = nullptr;
    HWND editBmWidth = nullptr;
    HWND comboClipMode = nullptr;
    HWND editMaxLive = nullptr;
    HWND editDefaultPath = nullptr;
    HWND chkTakeover = nullptr;
    HWND chkWinE = nullptr;
};

int ScaleDip(int dip, UINT dpi) {
    return MulDiv(dip, static_cast<int>(dpi), 96);
}

std::wstring GetCtrlText(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return {};
    const int len = GetWindowTextLengthW(hwnd);
    if (len <= 0) return {};
    std::wstring buf(static_cast<size_t>(len) + 1, L'\0');
    const int copied = GetWindowTextW(hwnd, buf.data(), len + 1);
    buf.resize(static_cast<size_t>(std::max(0, copied)));
    return buf;
}

int ParseIntOr(const std::wstring& s, int fallback) {
    if (s.empty()) return fallback;
    try {
        return std::stoi(s);
    } catch (...) {
        return fallback;
    }
}

LRESULT CALLBACK SettingsDlgWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        auto* st = static_cast<SettingsState*>(cs->lpCreateParams);
        st->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
        return TRUE;
    }

    auto* st = reinterpret_cast<SettingsState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!st) {
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    switch (msg) {
    case WM_COMMAND: {
        const int id = LOWORD(wParam);
        if (id == kIdOk || id == IDOK) {
            auto isChecked = [](HWND h) {
                return h && SendMessageW(h, BM_GETCHECK, 0, 0) == BST_CHECKED;
            };
            st->cfg.show_bookmark_bar = isChecked(st->chkBookmarkBar);
            st->cfg.show_status_bar = isChecked(st->chkStatusBar);
            st->cfg.double_click_blank_go_up = isChecked(st->chkDblGoUp);
            st->cfg.double_click_tabbar_new_tab = isChecked(st->chkDblTabNew);
            st->cfg.restore_last_session = isChecked(st->chkRestoreSession);
            st->cfg.close_menu_on_middle_click = isChecked(st->chkCloseMidClick);

            st->cfg.bookmark_max_width_dip = std::clamp(
                ParseIntOr(GetCtrlText(st->editBmWidth), st->cfg.bookmark_max_width_dip),
                40,
                400);

            const LRESULT sel = st->comboClipMode
                                    ? SendMessageW(st->comboClipMode, CB_GETCURSEL, 0, 0)
                                    : 0;
            st->cfg.bookmark_clip_mode = (sel == 1) ? BookmarkClipMode::Right : BookmarkClipMode::Left;

            st->cfg.max_live_tabs = std::max(
                0,
                ParseIntOr(GetCtrlText(st->editMaxLive), st->cfg.max_live_tabs));
            st->cfg.default_path = GetCtrlText(st->editDefaultPath);

            st->folderTakeover = isChecked(st->chkTakeover);
            st->cfg.intercept_win_e = isChecked(st->chkWinE);

            st->accepted = true;
            st->done = true;
            DestroyWindow(hwnd);
            return 0;
        }
        if (id == kIdCancel || id == IDCANCEL) {
            st->accepted = false;
            st->done = true;
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    }

    case WM_CLOSE:
        st->accepted = false;
        st->done = true;
        DestroyWindow(hwnd);
        return 0;

    case WM_NCDESTROY:
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        st->hwnd = nullptr;
        break;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void EnsureSettingsClassRegistered(HINSTANCE hInst) {
    static bool s_registered = false;
    if (s_registered) return;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &SettingsDlgWndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = kSettingsDlgClassName;
    if (RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
        s_registered = true;
    }
}

}  // namespace

std::optional<SettingsDialogResult> ShowSettingsDialog(
    HWND owner,
    const AppConfig& currentConfig,
    bool currentFolderTakeover) {
    const HINSTANCE hInst = GetModuleHandleW(nullptr);
    EnsureSettingsClassRegistered(hInst);

    SettingsState st;
    st.cfg = currentConfig;
    st.folderTakeover = currentFolderTakeover;
    st.dpi = (owner && IsWindow(owner)) ? GetDpiForWindow(owner) : 96;
    if (st.dpi == 0) st.dpi = 96;

    LOGFONTW lf{};
    lf.lfHeight = -MulDiv(9, static_cast<int>(st.dpi), 72);
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(lf.lfFaceName, L"Segoe UI");
    st.font.reset(CreateFontIndirectW(&lf));

    const int clientW = ScaleDip(460, st.dpi);
    const int clientH = ScaleDip(408, st.dpi);
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    const DWORD exStyle = WS_EX_DLGMODALFRAME;

    RECT wr{0, 0, clientW, clientH};
    AdjustWindowRectExForDpi(&wr, style, FALSE, exStyle, st.dpi);
    const int winW = wr.right - wr.left;
    const int winH = wr.bottom - wr.top;

    int x = CW_USEDEFAULT;
    int y = CW_USEDEFAULT;
    if (owner && IsWindow(owner)) {
        RECT ownerRc{};
        GetWindowRect(owner, &ownerRc);
        x = ownerRc.left + ((ownerRc.right - ownerRc.left) - winW) / 2;
        y = ownerRc.top + ((ownerRc.bottom - ownerRc.top) - winH) / 2;
    }

    HWND dlg = CreateWindowExW(
        exStyle,
        kSettingsDlgClassName,
        L"Etab 设置",
        style,
        x,
        y,
        winW,
        winH,
        owner,
        nullptr,
        hInst,
        &st);
    if (!dlg) {
        return std::nullopt;
    }

    auto makeCtrl = [&](const wchar_t* cls,
                        const wchar_t* text,
                        DWORD cstyle,
                        DWORD cexStyle,
                        int cx,
                        int cy,
                        int cw,
                        int ch,
                        int id) -> HWND {
        HWND h = CreateWindowExW(
            cexStyle,
            cls,
            text,
            WS_CHILD | WS_VISIBLE | cstyle,
            cx,
            cy,
            cw,
            ch,
            dlg,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
            hInst,
            nullptr);
        if (h && st.font) {
            SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(st.font.get()), FALSE);
        }
        return h;
    };

    const int pad = ScaleDip(16, st.dpi);
    const int fullW = clientW - pad * 2;
    const int chkH = ScaleDip(22, st.dpi);
    const int rowGap = ScaleDip(4, st.dpi);
    const int labelW = ScaleDip(210, st.dpi);
    const int ctrlW = fullW - labelW - ScaleDip(8, st.dpi);
    const int editH = ScaleDip(24, st.dpi);
    int yPos = pad;

    auto addCheck = [&](const wchar_t* label, int id, bool checked) -> HWND {
        HWND h = makeCtrl(L"BUTTON", label, WS_TABSTOP | BS_AUTOCHECKBOX, 0, pad, yPos, fullW, chkH, id);
        if (h && checked) {
            SendMessageW(h, BM_SETCHECK, BST_CHECKED, 0);
        }
        yPos += chkH + rowGap;
        return h;
    };

    st.chkBookmarkBar = addCheck(L"显示书签栏 (Ctrl+Shift+B)", kIdChkBookmarkBar, st.cfg.show_bookmark_bar);
    st.chkStatusBar = addCheck(L"显示底部状态栏 (新标签生效)", kIdChkStatusBar, st.cfg.show_status_bar);
    st.chkDblGoUp = addCheck(L"双击文件区空白处返回上一级", kIdChkDblGoUp, st.cfg.double_click_blank_go_up);
    st.chkDblTabNew = addCheck(L"双击标签栏空白处新建标签", kIdChkDblTabNew, st.cfg.double_click_tabbar_new_tab);
    st.chkRestoreSession = addCheck(L"启动时自动恢复上次会话", kIdChkRestoreSession, st.cfg.restore_last_session);
    st.chkCloseMidClick = addCheck(L"中键点击嵌套书签后自动关闭菜单", kIdChkCloseMidClick, st.cfg.close_menu_on_middle_click);

    yPos += ScaleDip(6, st.dpi);

    // Bookmark max width
    makeCtrl(L"STATIC", L"书签项最大宽度 (40-400 px)：", SS_CENTERIMAGE, 0, pad, yPos, labelW, editH, 0);
    st.editBmWidth = makeCtrl(
        L"EDIT",
        std::to_wstring(st.cfg.bookmark_max_width_dip).c_str(),
        WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL,
        WS_EX_CLIENTEDGE,
        pad + labelW + ScaleDip(8, st.dpi),
        yPos,
        ctrlW,
        editH,
        kIdEditBmWidth);
    yPos += editH + ScaleDip(8, st.dpi);

    // Bookmark clip mode (Left or Right, no ellipsis)
    makeCtrl(L"STATIC", L"书签超宽裁切显示方式：", SS_CENTERIMAGE, 0, pad, yPos, labelW, editH, 0);
    st.comboClipMode = makeCtrl(
        L"COMBOBOX",
        L"",
        WS_TABSTOP | CBS_DROPDOWNLIST,
        0,
        pad + labelW + ScaleDip(8, st.dpi),
        yPos,
        ctrlW,
        ScaleDip(120, st.dpi),
        kIdComboClipMode);
    if (st.comboClipMode) {
        SendMessageW(st.comboClipMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"显示最左侧 (裁切右侧)"));
        SendMessageW(st.comboClipMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"显示最右侧 (裁切左侧)"));
        SendMessageW(
            st.comboClipMode,
            CB_SETCURSEL,
            st.cfg.bookmark_clip_mode == BookmarkClipMode::Right ? 1 : 0,
            0);
    }
    yPos += editH + ScaleDip(8, st.dpi);

    // Max live tabs
    makeCtrl(L"STATIC", L"最大活跃标签数 (0=不休眠)：", SS_CENTERIMAGE, 0, pad, yPos, labelW, editH, 0);
    st.editMaxLive = makeCtrl(
        L"EDIT",
        std::to_wstring(st.cfg.max_live_tabs).c_str(),
        WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL,
        WS_EX_CLIENTEDGE,
        pad + labelW + ScaleDip(8, st.dpi),
        yPos,
        ctrlW,
        editH,
        kIdEditMaxLive);
    yPos += editH + ScaleDip(8, st.dpi);

    // Default path
    makeCtrl(L"STATIC", L"新建标签默认路径 (空=此电脑)：", SS_CENTERIMAGE, 0, pad, yPos, labelW, editH, 0);
    st.editDefaultPath = makeCtrl(
        L"EDIT",
        st.cfg.default_path.c_str(),
        WS_TABSTOP | ES_AUTOHSCROLL,
        WS_EX_CLIENTEDGE,
        pad + labelW + ScaleDip(8, st.dpi),
        yPos,
        ctrlW,
        editH,
        kIdEditDefaultPath);
    yPos += editH + ScaleDip(10, st.dpi);

    st.chkTakeover = addCheck(L"[可选] 接管默认文件夹打开 (仅当前用户 HKCU)", kIdChkTakeover, st.folderTakeover);
    st.chkWinE = addCheck(L"[可选] 接管 Win+E 快捷键", kIdChkWinE, st.cfg.intercept_win_e);

    yPos += ScaleDip(8, st.dpi);
    const int btnW = ScaleDip(88, st.dpi);
    const int btnH = ScaleDip(28, st.dpi);
    const int btnGap = ScaleDip(8, st.dpi);
    makeCtrl(
        L"BUTTON",
        L"保存",
        WS_TABSTOP | BS_DEFPUSHBUTTON,
        0,
        clientW - pad - btnW * 2 - btnGap,
        yPos,
        btnW,
        btnH,
        kIdOk);
    makeCtrl(
        L"BUTTON",
        L"取消",
        WS_TABSTOP | BS_PUSHBUTTON,
        0,
        clientW - pad - btnW,
        yPos,
        btnW,
        btnH,
        kIdCancel);

    if (owner && IsWindow(owner)) {
        EnableWindow(owner, FALSE);
    }

    ShowWindow(dlg, SW_SHOW);
    UpdateWindow(dlg);
    if (st.chkBookmarkBar) {
        SetFocus(st.chkBookmarkBar);
    }

    MSG msg{};
    while (!st.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN) {
            if (msg.wParam == VK_RETURN) {
                SendMessageW(dlg, WM_COMMAND, MAKEWPARAM(kIdOk, 0), 0);
                continue;
            }
            if (msg.wParam == VK_ESCAPE) {
                SendMessageW(dlg, WM_COMMAND, MAKEWPARAM(kIdCancel, 0), 0);
                continue;
            }
        }
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    if (owner && IsWindow(owner)) {
        EnableWindow(owner, TRUE);
        SetActiveWindow(owner);
    }

    if (!st.accepted) {
        return std::nullopt;
    }
    return SettingsDialogResult{
        .config = std::move(st.cfg),
        .folderTakeoverEnabled = st.folderTakeover,
    };
}

}  // namespace etab
