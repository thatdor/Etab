#include "ui/SettingsDialog.h"

#include "app/I18n.h"
#include "ui/Theme.h"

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
constexpr int kIdChkNavPane = 2012;
constexpr int kIdChkPreviewPane = 2013;
constexpr int kIdChkDetailsPane = 2014;
constexpr int kIdChkDblGoUp = 2015;
constexpr int kIdChkDblTabNew = 2016;
constexpr int kIdChkRestoreSession = 2017;
constexpr int kIdChkCloseMidClick = 2018;
constexpr int kIdChkCloseToTray = 2019;
constexpr int kIdEditBmWidth = 2020;
constexpr int kIdComboClipMode = 2021;
constexpr int kIdEditMaxLive = 2022;
constexpr int kIdEditDefaultPath = 2023;
constexpr int kIdComboLang = 2025;
constexpr int kIdComboCloseLastTab = 2026;
constexpr int kIdEditIdleHibernate = 2027;
constexpr int kIdComboBmFolderIcon = 2028;
constexpr int kIdChkTakeover = 2030;
constexpr int kIdChkWinE = 2031;
constexpr int kIdChkStartWithWin = 2032;
constexpr int kIdChkActivateExisting = 2033;
constexpr int kIdChkAutoSyncWs = 2034;
constexpr int kIdChkShowTabIcons = 2035;

struct SettingsState {
    AppConfig cfg;
    bool folderTakeover = false;
    bool startWithWindows = false;
    bool accepted = false;
    bool done = false;

    UINT dpi = 96;
    wil::unique_hfont font;
    HWND owner = nullptr;
    HWND hwnd = nullptr;

    HWND chkBookmarkBar = nullptr;
    HWND chkStatusBar = nullptr;
    HWND chkNavPane = nullptr;
    HWND chkPreviewPane = nullptr;
    HWND chkDetailsPane = nullptr;
    HWND chkDblGoUp = nullptr;
    HWND chkDblTabNew = nullptr;
    HWND chkRestoreSession = nullptr;
    HWND chkCloseMidClick = nullptr;
    HWND chkCloseToTray = nullptr;
    HWND chkActivateExisting = nullptr;
    HWND chkAutoSyncWs = nullptr;
    HWND chkShowTabIcons = nullptr;
    HWND editBmWidth = nullptr;
    HWND comboClipMode = nullptr;
    HWND comboBmFolderIcon = nullptr;
    HWND editMaxLive = nullptr;
    HWND editIdleHibernate = nullptr;
    HWND editDefaultPath = nullptr;
    HWND comboLang = nullptr;
    HWND comboCloseLastTab = nullptr;
    HWND chkTakeover = nullptr;
    HWND chkWinE = nullptr;
    HWND chkStartWithWin = nullptr;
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
            st->cfg.show_nav_pane = isChecked(st->chkNavPane);
            st->cfg.show_preview_pane = isChecked(st->chkPreviewPane);
            st->cfg.show_details_pane = isChecked(st->chkDetailsPane);
            st->cfg.double_click_blank_go_up = isChecked(st->chkDblGoUp);
            st->cfg.double_click_tabbar_new_tab = isChecked(st->chkDblTabNew);
            st->cfg.restore_last_session = isChecked(st->chkRestoreSession);
            st->cfg.close_menu_on_middle_click = isChecked(st->chkCloseMidClick);
            st->cfg.close_to_tray = isChecked(st->chkCloseToTray);
            st->cfg.activate_existing_tab_on_open = isChecked(st->chkActivateExisting);
            st->cfg.auto_sync_active_workspace = isChecked(st->chkAutoSyncWs);
            st->cfg.show_tab_icons = isChecked(st->chkShowTabIcons);

            st->cfg.bookmark_max_width_dip = std::clamp(
                ParseIntOr(GetCtrlText(st->editBmWidth), st->cfg.bookmark_max_width_dip),
                40,
                400);

            const LRESULT clipSel = st->comboClipMode
                                        ? SendMessageW(st->comboClipMode, CB_GETCURSEL, 0, 0)
                                        : 0;
            st->cfg.bookmark_clip_mode = (clipSel == 1) ? BookmarkClipMode::Right : BookmarkClipMode::Left;

            const LRESULT iconStyleSel = st->comboBmFolderIcon
                                             ? SendMessageW(st->comboBmFolderIcon, CB_GETCURSEL, 0, 0)
                                             : 1;
            switch (iconStyleSel) {
            case 0:
                st->cfg.bookmark_folder_icon_style = BookmarkFolderIconStyle::NativeStuffedFolder;
                break;
            case 1:
                st->cfg.bookmark_folder_icon_style = BookmarkFolderIconStyle::NativeOpenFolder;
                break;
            case 2:
                st->cfg.bookmark_folder_icon_style = BookmarkFolderIconStyle::NativeLibraryFolder;
                break;
            case 3:
                st->cfg.bookmark_folder_icon_style = BookmarkFolderIconStyle::OutlineOpenFolder;
                break;
            case 4:
                st->cfg.bookmark_folder_icon_style = BookmarkFolderIconStyle::OutlineFolder;
                break;
            case 5:
                st->cfg.bookmark_folder_icon_style = BookmarkFolderIconStyle::OutlineLibrary;
                break;
            case 6:
                st->cfg.bookmark_folder_icon_style = BookmarkFolderIconStyle::NativeWithBadge;
                break;
            default:
                st->cfg.bookmark_folder_icon_style = BookmarkFolderIconStyle::NativeOpenFolder;
                break;
            }

            const LRESULT langSel = st->comboLang
                                        ? SendMessageW(st->comboLang, CB_GETCURSEL, 0, 0)
                                        : 0;
            if (langSel == 1) st->cfg.language = AppLanguage::ZhCn;
            else if (langSel == 2) st->cfg.language = AppLanguage::EnUs;
            else st->cfg.language = AppLanguage::Auto;

            const LRESULT closeTabSel = st->comboCloseLastTab
                                            ? SendMessageW(st->comboCloseLastTab, CB_GETCURSEL, 0, 0)
                                            : 0;
            if (closeTabSel == 1) st->cfg.close_last_tab_behavior = CloseLastTabBehavior::OpenDefaultTab;
            else if (closeTabSel == 2) st->cfg.close_last_tab_behavior = CloseLastTabBehavior::MinimizeToTray;
            else st->cfg.close_last_tab_behavior = CloseLastTabBehavior::Exit;

            st->cfg.max_live_tabs = std::max(
                0,
                ParseIntOr(GetCtrlText(st->editMaxLive), st->cfg.max_live_tabs));
            st->cfg.idle_tab_hibernate_seconds = std::clamp(
                ParseIntOr(GetCtrlText(st->editIdleHibernate), st->cfg.idle_tab_hibernate_seconds),
                0,
                86400);
            st->cfg.default_path = GetCtrlText(st->editDefaultPath);

            st->folderTakeover = isChecked(st->chkTakeover);
            st->cfg.intercept_win_e = isChecked(st->chkWinE);
            st->startWithWindows = isChecked(st->chkStartWithWin);
            st->cfg.start_with_windows = st->startWithWindows;

            st->accepted = true;
            st->done = true;
            if (st->owner && IsWindow(st->owner)) {
                EnableWindow(st->owner, TRUE);
            }
            DestroyWindow(hwnd);
            return 0;
        }
        if (id == kIdCancel || id == IDCANCEL) {
            st->accepted = false;
            st->done = true;
            if (st->owner && IsWindow(st->owner)) {
                EnableWindow(st->owner, TRUE);
            }
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    }

    case WM_CLOSE:
        st->accepted = false;
        st->done = true;
        if (st->owner && IsWindow(st->owner)) {
            EnableWindow(st->owner, TRUE);
        }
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
    bool currentFolderTakeover,
    bool currentStartWithWindows) {
    const HINSTANCE hInst = GetModuleHandleW(nullptr);
    EnsureSettingsClassRegistered(hInst);

    SettingsState st;
    st.cfg = currentConfig;
    st.folderTakeover = currentFolderTakeover;
    st.startWithWindows = currentStartWithWindows;
    st.owner = (owner && IsWindow(owner)) ? owner : nullptr;
    st.dpi = st.owner ? GetDpiForWindow(st.owner) : 96;
    if (st.dpi == 0) st.dpi = 96;

    LOGFONTW lf{};
    lf.lfHeight = -MulDiv(9, static_cast<int>(st.dpi), 72);
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(lf.lfFaceName, L"Segoe UI");
    st.font.reset(CreateFontIndirectW(&lf));

    const int clientW = ScaleDip(520, st.dpi);
    const int clientH = ScaleDip(678, st.dpi);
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

        HMONITOR mon = MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{sizeof(mi)};
        if (GetMonitorInfoW(mon, &mi)) {
            const RECT& wa = mi.rcWork;
            x = std::clamp<int>(x, wa.left, std::max<int>(wa.left, wa.right - winW));
            y = std::clamp<int>(y, wa.top, std::max<int>(wa.top, wa.bottom - winH));
        }
    }

    HWND dlg = CreateWindowExW(
        exStyle,
        kSettingsDlgClassName,
        Tr(L"Etab 设置", L"Etab Settings"),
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
    const int halfW = (fullW - ScaleDip(8, st.dpi)) / 2;
    const int chkH = ScaleDip(22, st.dpi);
    const int rowGap = ScaleDip(3, st.dpi);
    const int labelW = ScaleDip(230, st.dpi);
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

    // 2x2 grid for view panes
    st.chkBookmarkBar = makeCtrl(L"BUTTON", Tr(L"显示书签栏 (Ctrl+Shift+B)", L"Bookmark Bar (Ctrl+Shift+B)"),
                                 WS_TABSTOP | BS_AUTOCHECKBOX, 0, pad, yPos, halfW, chkH, kIdChkBookmarkBar);
    if (st.cfg.show_bookmark_bar) SendMessageW(st.chkBookmarkBar, BM_SETCHECK, BST_CHECKED, 0);
    st.chkStatusBar = makeCtrl(L"BUTTON", Tr(L"显示底部状态栏", L"Status Bar"),
                               WS_TABSTOP | BS_AUTOCHECKBOX, 0, pad + halfW + ScaleDip(8, st.dpi), yPos, halfW, chkH, kIdChkStatusBar);
    if (st.cfg.show_status_bar) SendMessageW(st.chkStatusBar, BM_SETCHECK, BST_CHECKED, 0);
    yPos += chkH + rowGap;

    st.chkNavPane = makeCtrl(L"BUTTON", Tr(L"左侧导航窗格 (Ctrl+Shift+E)", L"Navigation Pane (Ctrl+Shift+E)"),
                             WS_TABSTOP | BS_AUTOCHECKBOX, 0, pad, yPos, halfW, chkH, kIdChkNavPane);
    if (st.cfg.show_nav_pane) SendMessageW(st.chkNavPane, BM_SETCHECK, BST_CHECKED, 0);
    st.chkPreviewPane = makeCtrl(L"BUTTON", Tr(L"预览窗格 (Alt+P)", L"Preview Pane (Alt+P)"),
                                 WS_TABSTOP | BS_AUTOCHECKBOX, 0, pad + halfW + ScaleDip(8, st.dpi), yPos, halfW, chkH, kIdChkPreviewPane);
    if (st.cfg.show_preview_pane) SendMessageW(st.chkPreviewPane, BM_SETCHECK, BST_CHECKED, 0);
    yPos += chkH + rowGap;

    st.chkDetailsPane = makeCtrl(L"BUTTON", Tr(L"详细信息窗格 (Alt+Shift+P)", L"Details Pane (Alt+Shift+P)"),
                                 WS_TABSTOP | BS_AUTOCHECKBOX, 0, pad, yPos, halfW, chkH, kIdChkDetailsPane);
    if (st.cfg.show_details_pane) SendMessageW(st.chkDetailsPane, BM_SETCHECK, BST_CHECKED, 0);
    st.chkShowTabIcons = makeCtrl(L"BUTTON", Tr(L"标签页标题显示图标", L"Show icons in tab titles"),
                                  WS_TABSTOP | BS_AUTOCHECKBOX, 0, pad + halfW + ScaleDip(8, st.dpi), yPos, halfW, chkH, kIdChkShowTabIcons);
    if (st.cfg.show_tab_icons) SendMessageW(st.chkShowTabIcons, BM_SETCHECK, BST_CHECKED, 0);
    yPos += chkH + rowGap;

    st.chkDblGoUp = addCheck(Tr(L"双击文件区空白处返回上一级", L"Double-click blank area to go up"), kIdChkDblGoUp, st.cfg.double_click_blank_go_up);
    st.chkDblTabNew = addCheck(Tr(L"双击标签栏空白处新建标签", L"Double-click tab strip for new tab"), kIdChkDblTabNew, st.cfg.double_click_tabbar_new_tab);
    st.chkRestoreSession = addCheck(Tr(L"启动时自动恢复上次会话", L"Restore last session on startup"), kIdChkRestoreSession, st.cfg.restore_last_session);
    st.chkCloseMidClick = addCheck(Tr(L"中键点击嵌套书签后自动关闭菜单", L"Close bookmark menu after middle-click"), kIdChkCloseMidClick, st.cfg.close_menu_on_middle_click);
    st.chkCloseToTray = addCheck(Tr(L"关闭主窗口时最小化到系统托盘", L"Minimize to system tray on close"), kIdChkCloseToTray, st.cfg.close_to_tray);
    st.chkActivateExisting = addCheck(Tr(L"外部打开已存在路径时直接激活原标签 (避免重复标签)", L"Activate existing tab if path already open"),
                                      kIdChkActivateExisting, st.cfg.activate_existing_tab_on_open);
    st.chkAutoSyncWs = addCheck(Tr(L"切换工作区后自动同步修改到该工作区", L"Auto-sync changes into active workspace"),
                                kIdChkAutoSyncWs, st.cfg.auto_sync_active_workspace);

    yPos += ScaleDip(4, st.dpi);

    auto addComboRow = [&](const wchar_t* label, int id) -> HWND {
        makeCtrl(L"STATIC", label, SS_CENTERIMAGE, 0, pad, yPos, labelW, editH, 0);
        HWND cb = makeCtrl(L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, 0,
                           pad + labelW + ScaleDip(8, st.dpi), yPos, ctrlW, ScaleDip(240, st.dpi), id);
        yPos += editH + ScaleDip(6, st.dpi);
        return cb;
    };

    // Language
    st.comboLang = addComboRow(Tr(L"界面语言：", L"Language:"), kIdComboLang);
    if (st.comboLang) {
        SendMessageW(st.comboLang, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(L"自动跟随系统", L"Auto")));
        SendMessageW(st.comboLang, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"简体中文"));
        SendMessageW(st.comboLang, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"English"));
        int sel = 0;
        if (st.cfg.language == AppLanguage::ZhCn) sel = 1;
        else if (st.cfg.language == AppLanguage::EnUs) sel = 2;
        SendMessageW(st.comboLang, CB_SETCURSEL, sel, 0);
    }

    // Close last tab behavior
    st.comboCloseLastTab = addComboRow(Tr(L"关闭最后一个标签页时：", L"When closing last tab:"), kIdComboCloseLastTab);
    if (st.comboCloseLastTab) {
        SendMessageW(st.comboCloseLastTab, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(L"退出 / 关闭窗口", L"Exit / Close window")));
        SendMessageW(st.comboCloseLastTab, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(L"打开默认主页", L"Open default tab")));
        SendMessageW(st.comboCloseLastTab, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(L"最小化到托盘", L"Minimize to tray")));
        int sel = 0;
        if (st.cfg.close_last_tab_behavior == CloseLastTabBehavior::OpenDefaultTab) sel = 1;
        else if (st.cfg.close_last_tab_behavior == CloseLastTabBehavior::MinimizeToTray) sel = 2;
        SendMessageW(st.comboCloseLastTab, CB_SETCURSEL, sel, 0);
    }

    // Bookmark max width
    makeCtrl(L"STATIC", Tr(L"书签项最大宽度 (40-400 px)：", L"Bookmark max width (40-400 px):"),
             SS_CENTERIMAGE, 0, pad, yPos, labelW, editH, 0);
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
    yPos += editH + ScaleDip(6, st.dpi);

    // Bookmark clip mode
    st.comboClipMode = addComboRow(Tr(L"书签超宽裁切显示方式：", L"Bookmark overflow clip:"), kIdComboClipMode);
    if (st.comboClipMode) {
        SendMessageW(st.comboClipMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(L"显示最左侧 (裁切右侧)", L"Show Left (Clip Right)")));
        SendMessageW(st.comboClipMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(L"显示最右侧 (裁切左侧)", L"Show Right (Clip Left)")));
        SendMessageW(
            st.comboClipMode,
            CB_SETCURSEL,
            st.cfg.bookmark_clip_mode == BookmarkClipMode::Right ? 1 : 0,
            0);
    }

    // Bookmark folder icon style
    st.comboBmFolderIcon = addComboRow(Tr(L"书签目录图标样式：", L"Bookmark folder icon:"), kIdComboBmFolderIcon);
    if (st.comboBmFolderIcon) {
        SendMessageW(st.comboBmFolderIcon, CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(Tr(L"原生 · 装满内容的文件夹", L"Native · Stuffed Folder")));
        SendMessageW(st.comboBmFolderIcon, CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(Tr(L"原生 · 打开状态的文件夹", L"Native · Open Folder")));
        SendMessageW(st.comboBmFolderIcon, CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(Tr(L"原生 · 系统库文件夹", L"Native · Library Folder")));
        SendMessageW(st.comboBmFolderIcon, CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(Tr(L"线框 · 打开的细线文件夹", L"Outline · Open Folder")));
        SendMessageW(st.comboBmFolderIcon, CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(Tr(L"线框 · 经典细线文件夹", L"Outline · Classic Folder")));
        SendMessageW(st.comboBmFolderIcon, CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(Tr(L"线框 · 书架 / 分组库", L"Outline · Library")));
        SendMessageW(st.comboBmFolderIcon, CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(Tr(L"原生 · 文件夹 + 主题色角标", L"Native · Folder + Accent Badge")));
        int sel = 1;
        switch (st.cfg.bookmark_folder_icon_style) {
        case BookmarkFolderIconStyle::NativeStuffedFolder: sel = 0; break;
        case BookmarkFolderIconStyle::NativeOpenFolder: sel = 1; break;
        case BookmarkFolderIconStyle::NativeLibraryFolder: sel = 2; break;
        case BookmarkFolderIconStyle::OutlineOpenFolder: sel = 3; break;
        case BookmarkFolderIconStyle::OutlineFolder: sel = 4; break;
        case BookmarkFolderIconStyle::OutlineLibrary: sel = 5; break;
        case BookmarkFolderIconStyle::NativeWithBadge: sel = 6; break;
        }
        SendMessageW(st.comboBmFolderIcon, CB_SETCURSEL, sel, 0);
    }

    // Max live tabs
    makeCtrl(L"STATIC", Tr(L"最大活跃标签数 (0=不休眠)：", L"Max live tabs (0=never hibernate):"),
             SS_CENTERIMAGE, 0, pad, yPos, labelW, editH, 0);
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
    yPos += editH + ScaleDip(6, st.dpi);

    // Idle hibernate seconds
    makeCtrl(L"STATIC", Tr(L"后台闲置自动休眠秒数 (0=关闭)：", L"Idle tab auto-hibernate sec (0=off):"),
             SS_CENTERIMAGE, 0, pad, yPos, labelW, editH, 0);
    st.editIdleHibernate = makeCtrl(
        L"EDIT",
        std::to_wstring(st.cfg.idle_tab_hibernate_seconds).c_str(),
        WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL,
        WS_EX_CLIENTEDGE,
        pad + labelW + ScaleDip(8, st.dpi),
        yPos,
        ctrlW,
        editH,
        kIdEditIdleHibernate);
    yPos += editH + ScaleDip(6, st.dpi);

    // Default path
    makeCtrl(L"STATIC", Tr(L"新建标签默认路径 (空=此电脑)：", L"Default new tab path (empty=This PC):"),
             SS_CENTERIMAGE, 0, pad, yPos, labelW, editH, 0);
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
    yPos += editH + ScaleDip(8, st.dpi);

    st.chkTakeover = addCheck(Tr(L"[可选] 接管默认文件夹打开 (仅当前用户 HKCU)", L"[Optional] Take over default folder open (HKCU)"),
                              kIdChkTakeover, st.folderTakeover);
    st.chkWinE = addCheck(Tr(L"[可选] 接管 Win+E 快捷键", L"[Optional] Intercept Win+E shortcut"),
                          kIdChkWinE, st.cfg.intercept_win_e);
    st.chkStartWithWin = addCheck(Tr(L"[可选] 开机自动启动 (HKCU Run)", L"[Optional] Start with Windows (HKCU Run)"),
                                  kIdChkStartWithWin, st.startWithWindows);

    yPos += ScaleDip(6, st.dpi);
    const int btnW = ScaleDip(88, st.dpi);
    const int btnH = ScaleDip(28, st.dpi);
    const int btnGap = ScaleDip(8, st.dpi);
    makeCtrl(
        L"BUTTON",
        Tr(L"保存", L"Save"),
        WS_TABSTOP | BS_DEFPUSHBUTTON,
        0,
        clientW - pad - btnW * 2 - btnGap,
        yPos,
        btnW,
        btnH,
        kIdOk);
    makeCtrl(
        L"BUTTON",
        Tr(L"取消", L"Cancel"),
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
    BOOL gm = 0;
    while (!st.done && (gm = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
        if (msg.message == WM_KEYDOWN) {
            const HWND focus = GetFocus();
            bool inDroppedCombo = false;
            for (HWND cur = focus; cur && cur != dlg; cur = GetParent(cur)) {
                wchar_t cls[32]{};
                if (GetClassNameW(cur, cls, static_cast<int>(std::size(cls))) > 0 &&
                    _wcsicmp(cls, L"ComboBox") == 0) {
                    inDroppedCombo = (SendMessageW(cur, CB_GETDROPPEDSTATE, 0, 0) != 0);
                    break;
                }
            }
            if (!inDroppedCombo) {
                if (msg.wParam == VK_RETURN && GetDlgCtrlID(focus) != kIdCancel) {
                    SendMessageW(dlg, WM_COMMAND, MAKEWPARAM(kIdOk, 0), 0);
                    continue;
                }
                if (msg.wParam == VK_ESCAPE) {
                    SendMessageW(dlg, WM_COMMAND, MAKEWPARAM(kIdCancel, 0), 0);
                    continue;
                }
            }
        }
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    if (gm == 0) {
        PostQuitMessage(static_cast<int>(msg.wParam));
    }

    if (owner && IsWindow(owner)) {
        EnableWindow(owner, TRUE);
        if (gm != 0) {
            SetActiveWindow(owner);
        }
    }
    if (st.hwnd && IsWindow(st.hwnd)) {
        DestroyWindow(st.hwnd);
    }

    if (!st.accepted) {
        return std::nullopt;
    }
    return SettingsDialogResult{
        .config = std::move(st.cfg),
        .folderTakeoverEnabled = st.folderTakeover,
        .startWithWindowsEnabled = st.startWithWindows,
    };
}

}  // namespace etab
