#include "ui/InputDialog.h"

#include "app/I18n.h"

#include <wil/resource.h>

#include <algorithm>

namespace etab {
namespace {

constexpr wchar_t kInputDlgClassName[] = L"EtabInputDialog";
constexpr int kIdOk = 1001;
constexpr int kIdCancel = 1002;
constexpr int kIdEdit1 = 1003;
constexpr int kIdEdit2 = 1004;

struct DialogState {
    bool twoFields = false;
    std::wstring label1;
    std::wstring value1;
    std::wstring label2;
    std::wstring value2;
    bool accepted = false;
    bool done = false;

    UINT dpi = 96;
    wil::unique_hfont font;
    HWND owner = nullptr;
    HWND hwnd = nullptr;
    HWND edit1 = nullptr;
    HWND edit2 = nullptr;
};

int ScaleDip(int dip, UINT dpi) {
    return MulDiv(dip, static_cast<int>(dpi), 96);
}

std::wstring GetControlText(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) {
        return {};
    }
    const int len = GetWindowTextLengthW(hwnd);
    if (len <= 0) {
        return {};
    }
    std::wstring buf(static_cast<size_t>(len) + 1, L'\0');
    const int copied = GetWindowTextW(hwnd, buf.data(), len + 1);
    buf.resize(static_cast<size_t>(std::max(0, copied)));
    return buf;
}

LRESULT CALLBACK InputDlgWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        auto* st = static_cast<DialogState*>(cs->lpCreateParams);
        st->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
        return TRUE;
    }

    auto* st = reinterpret_cast<DialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!st) {
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    switch (msg) {
    case WM_COMMAND: {
        const int id = LOWORD(wParam);
        if (id == kIdOk || id == IDOK) {
            st->value1 = GetControlText(st->edit1);
            if (st->twoFields) {
                st->value2 = GetControlText(st->edit2);
            }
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

void EnsureDialogClassRegistered(HINSTANCE hInst) {
    static bool s_registered = false;
    if (s_registered) {
        return;
    }
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &InputDlgWndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = kInputDlgClassName;
    if (RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
        s_registered = true;
    }
}

bool RunDialog(HWND owner, std::wstring_view caption, DialogState& st) {
    const HINSTANCE hInst = GetModuleHandleW(nullptr);
    EnsureDialogClassRegistered(hInst);

    st.owner = (owner && IsWindow(owner)) ? owner : nullptr;
    st.dpi = st.owner ? GetDpiForWindow(st.owner) : 96;
    if (st.dpi == 0) {
        st.dpi = 96;
    }

    LOGFONTW lf{};
    lf.lfHeight = -MulDiv(9, static_cast<int>(st.dpi), 72);
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(lf.lfFaceName, L"Segoe UI");
    st.font.reset(CreateFontIndirectW(&lf));

    const int clientW = ScaleDip(380, st.dpi);
    const int clientH = ScaleDip(st.twoFields ? 176 : 120, st.dpi);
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
        kInputDlgClassName,
        std::wstring(caption).c_str(),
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
        return false;
    }

    const int pad = ScaleDip(14, st.dpi);
    const int ctrlW = clientW - pad * 2;
    const int labelH = ScaleDip(18, st.dpi);
    const int editH = ScaleDip(24, st.dpi);
    int curY = pad;

    auto makeChild = [&](const wchar_t* cls,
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

    makeChild(L"STATIC", st.label1.c_str(), 0, 0, pad, curY, ctrlW, labelH, 0);
    curY += labelH + ScaleDip(4, st.dpi);
    st.edit1 = makeChild(
        L"EDIT",
        st.value1.c_str(),
        WS_TABSTOP | ES_AUTOHSCROLL,
        WS_EX_CLIENTEDGE,
        pad,
        curY,
        ctrlW,
        editH,
        kIdEdit1);
    curY += editH + ScaleDip(10, st.dpi);

    if (st.twoFields) {
        makeChild(L"STATIC", st.label2.c_str(), 0, 0, pad, curY, ctrlW, labelH, 0);
        curY += labelH + ScaleDip(4, st.dpi);
        st.edit2 = makeChild(
            L"EDIT",
            st.value2.c_str(),
            WS_TABSTOP | ES_AUTOHSCROLL,
            WS_EX_CLIENTEDGE,
            pad,
            curY,
            ctrlW,
            editH,
            kIdEdit2);
        curY += editH + ScaleDip(12, st.dpi);
    } else {
        curY += ScaleDip(2, st.dpi);
    }

    const int btnW = ScaleDip(82, st.dpi);
    const int btnH = ScaleDip(28, st.dpi);
    const int btnGap = ScaleDip(8, st.dpi);
    makeChild(
        L"BUTTON",
        Tr(L"确定", L"OK"),
        WS_TABSTOP | BS_DEFPUSHBUTTON,
        0,
        clientW - pad - btnW * 2 - btnGap,
        curY,
        btnW,
        btnH,
        kIdOk);
    makeChild(
        L"BUTTON",
        Tr(L"取消", L"Cancel"),
        WS_TABSTOP | BS_PUSHBUTTON,
        0,
        clientW - pad - btnW,
        curY,
        btnW,
        btnH,
        kIdCancel);

    if (owner && IsWindow(owner)) {
        EnableWindow(owner, FALSE);
    }

    ShowWindow(dlg, SW_SHOW);
    UpdateWindow(dlg);
    if (st.edit1) {
        SetFocus(st.edit1);
        SendMessageW(st.edit1, EM_SETSEL, 0, -1);
    }

    MSG msg{};
    BOOL gm = 0;
    while (!st.done && (gm = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
        if (msg.message == WM_KEYDOWN) {
            const HWND focus = GetFocus();
            if (msg.wParam == VK_RETURN) {
                if (GetDlgCtrlID(focus) != kIdCancel) {
                    SendMessageW(dlg, WM_COMMAND, MAKEWPARAM(kIdOk, 0), 0);
                    continue;
                }
            } else if (msg.wParam == VK_ESCAPE) {
                SendMessageW(dlg, WM_COMMAND, MAKEWPARAM(kIdCancel, 0), 0);
                continue;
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

    return st.accepted;
}

}  // namespace

std::optional<std::wstring> ShowTextInputDialog(
    HWND owner,
    std::wstring_view caption,
    std::wstring_view label,
    std::wstring_view initialValue) {
    DialogState st;
    st.twoFields = false;
    st.label1.assign(label);
    st.value1.assign(initialValue);
    if (!RunDialog(owner, caption, st)) {
        return std::nullopt;
    }
    return st.value1;
}

std::optional<std::pair<std::wstring, std::wstring>> ShowBookmarkEditDialog(
    HWND owner,
    std::wstring_view caption,
    std::wstring_view initialTitle,
    std::wstring_view initialPath) {
    DialogState st;
    st.twoFields = true;
    st.label1 = Tr(L"名称：", L"Name:");
    st.value1.assign(initialTitle);
    st.label2 = Tr(L"路径：", L"Path:");
    st.value2.assign(initialPath);
    if (!RunDialog(owner, caption, st)) {
        return std::nullopt;
    }
    return std::make_pair(std::move(st.value1), std::move(st.value2));
}

}  // namespace etab
