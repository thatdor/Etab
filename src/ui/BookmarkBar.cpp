#include "ui/BookmarkBar.h"

#include "app/I18n.h"
#include "shell/FileOps.h"
#include "shell/PidlUtils.h"
#include "ui/InputDialog.h"
#include "ui/Theme.h"

#include <commctrl.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>

namespace etab {
namespace {

constexpr wchar_t kBookmarkBarClassName[] = L"EtabBookmarkBar";
constexpr int kBaseHeightDip = 30;
constexpr int kPadLeftDip = 6;
constexpr int kIconSizeDip = 16;
constexpr int kIconTextGapDip = 5;
constexpr int kBookmarkRightPadDip = 8;
constexpr int kTextSafetyDip = 3;
constexpr UINT kMsgIconReady = WM_APP + 22;

constexpr UINT kCmdOpenNewTab = 1;
constexpr UINT kCmdAddCurrent = 2;
constexpr UINT kCmdNewFolder = 3;
constexpr UINT kCmdEdit = 4;
constexpr UINT kCmdRename = 5;
constexpr UINT kCmdDelete = 6;
constexpr UINT kCmdHideBar = 7;

}  // namespace

class BookmarkBar::DropTarget final : public IDropTarget {
public:
    explicit DropTarget(BookmarkBar* owner) noexcept : m_owner(owner) {}

    void Detach() noexcept { m_owner = nullptr; }

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) noexcept override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == IID_IUnknown || riid == IID_IDropTarget) {
            *ppv = static_cast<IDropTarget*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }

    IFACEMETHODIMP_(ULONG) AddRef() noexcept override {
        return m_refCount.fetch_add(1, std::memory_order_relaxed) + 1;
    }

    IFACEMETHODIMP_(ULONG) Release() noexcept override {
        const ULONG c = m_refCount.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (c == 0) {
            delete this;
        }
        return c;
    }

    IFACEMETHODIMP DragEnter(IDataObject* pDataObj, DWORD grfKeyState, POINTL pt, DWORD* pdwEffect) noexcept override {
        if (!pdwEffect) return E_POINTER;
        m_canAccept = false;
        m_dragAllDirs = false;
        m_firstDragPath.clear();
        if (pDataObj && HasValidHDrop(pDataObj)) {
            m_canAccept = true;
            FORMATETC fmt{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
            STGMEDIUM stg{};
            if (SUCCEEDED(pDataObj->GetData(&fmt, &stg))) {
                if (stg.tymed == TYMED_HGLOBAL && stg.hGlobal) {
                    HDROP hDrop = static_cast<HDROP>(GlobalLock(stg.hGlobal));
                    if (hDrop) {
                        const UINT count = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
                        m_dragAllDirs = (count > 0);
                        for (UINT i = 0; i < count; ++i) {
                            const UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
                            if (len == 0) continue;
                            std::wstring p(len + 1, L'\0');
                            if (DragQueryFileW(hDrop, i, p.data(), len + 1) > 0) {
                                p.resize(len);
                                if (m_firstDragPath.empty()) {
                                    m_firstDragPath = p;
                                }
                                if (m_dragAllDirs) {
                                    const DWORD attrs = GetFileAttributesW(p.c_str());
                                    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
                                        m_dragAllDirs = false;
                                    }
                                }
                                if (!m_dragAllDirs && !m_firstDragPath.empty()) {
                                    break;
                                }
                            }
                        }
                        GlobalUnlock(stg.hGlobal);
                    }
                }
                ReleaseStgMedium(&stg);
            }
        }
        return DragOver(grfKeyState, pt, pdwEffect);
    }

    IFACEMETHODIMP DragOver(DWORD grfKeyState, POINTL pt, DWORD* pdwEffect) noexcept override {
        if (!pdwEffect) return E_POINTER;
        const DWORD allowed = *pdwEffect;
        *pdwEffect = DROPEFFECT_NONE;
        if (!m_canAccept || !m_owner) {
            return S_OK;
        }

        const bool forceFileOp = (grfKeyState & (MK_CONTROL | MK_SHIFT)) != 0;
        if (!m_dragAllDirs || forceFileOp) {
            const std::string targetBmId = m_owner->FindFileDropBookmarkTarget(POINT{pt.x, pt.y}, !m_dragAllDirs);
            if (!targetBmId.empty()) {
                m_owner->UpdateFileTransferFeedback(targetBmId);
                bool wantMove = false;
                if (grfKeyState & MK_CONTROL) {
                    wantMove = false;
                } else if (grfKeyState & MK_SHIFT) {
                    wantMove = true;
                } else {
                    const BookmarkNode* node = m_owner->m_model ? m_owner->m_model->FindNode(targetBmId) : nullptr;
                    wantMove = (node && !m_firstDragPath.empty())
                                   ? AreOnSameVolume(m_firstDragPath, node->path)
                                   : false;
                }
                if (wantMove && (allowed & DROPEFFECT_MOVE)) {
                    *pdwEffect = DROPEFFECT_MOVE;
                } else if (allowed & DROPEFFECT_COPY) {
                    *pdwEffect = DROPEFFECT_COPY;
                } else if (allowed & DROPEFFECT_MOVE) {
                    *pdwEffect = DROPEFFECT_MOVE;
                }
                return S_OK;
            }
        }

        if (!m_dragAllDirs) {
            m_owner->ClearDropFeedback();
            return S_OK;
        }

        *pdwEffect = (allowed & DROPEFFECT_LINK) ? DROPEFFECT_LINK : DROPEFFECT_NONE;
        m_owner->UpdateDropFeedback(POINT{pt.x, pt.y});
        return S_OK;
    }

    IFACEMETHODIMP DragLeave() noexcept override {
        if (m_owner) {
            m_owner->ClearDropFeedback();
        }
        m_canAccept = false;
        m_dragAllDirs = false;
        m_firstDragPath.clear();
        return S_OK;
    }

    IFACEMETHODIMP Drop(IDataObject* pDataObj, DWORD grfKeyState, POINTL pt, DWORD* pdwEffect) noexcept override {
        if (!pdwEffect) return E_POINTER;
        const DWORD allowed = *pdwEffect;
        *pdwEffect = DROPEFFECT_NONE;
        if (!m_owner || !pDataObj) {
            return S_OK;
        }

        const bool forceFileOp = (grfKeyState & (MK_CONTROL | MK_SHIFT)) != 0;
        const std::string targetBmId =
            (!m_dragAllDirs || forceFileOp)
                ? m_owner->FindFileDropBookmarkTarget(POINT{pt.x, pt.y}, !m_dragAllDirs)
                : std::string{};

        FORMATETC fmt{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        STGMEDIUM stg{};
        if (SUCCEEDED(pDataObj->GetData(&fmt, &stg))) {
            if (stg.tymed == TYMED_HGLOBAL && stg.hGlobal) {
                HDROP hDrop = static_cast<HDROP>(GlobalLock(stg.hGlobal));
                if (hDrop) {
                    if (!targetBmId.empty()) {
                        const BookmarkNode* node = m_owner->m_model ? m_owner->m_model->FindNode(targetBmId) : nullptr;
                        if (node && !node->path.empty() && m_owner->m_callbacks.onDropFilesOnBookmark) {
                            std::vector<std::wstring> files;
                            const UINT count = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
                            for (UINT i = 0; i < count; ++i) {
                                const UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
                                if (len == 0) continue;
                                std::wstring p(len + 1, L'\0');
                                if (DragQueryFileW(hDrop, i, p.data(), len + 1) > 0) {
                                    p.resize(len);
                                    files.push_back(std::move(p));
                                }
                            }
                            if (!files.empty()) {
                                bool wantMove = false;
                                if (grfKeyState & MK_CONTROL) {
                                    wantMove = false;
                                } else if (grfKeyState & MK_SHIFT) {
                                    wantMove = true;
                                } else {
                                    wantMove = AreOnSameVolume(files.front(), node->path);
                                }
                                DWORD effect = DROPEFFECT_NONE;
                                if (wantMove && (allowed & DROPEFFECT_MOVE)) {
                                    effect = DROPEFFECT_MOVE;
                                } else if (allowed & DROPEFFECT_COPY) {
                                    effect = DROPEFFECT_COPY;
                                } else if (allowed & DROPEFFECT_MOVE) {
                                    effect = DROPEFFECT_MOVE;
                                }
                                *pdwEffect = effect;
                                m_owner->ClearDropFeedback();
                                if (effect != DROPEFFECT_NONE) {
                                    m_owner->m_callbacks.onDropFilesOnBookmark(node->path, files, effect == DROPEFFECT_MOVE);
                                }
                            }
                        }
                    } else if (m_owner->HandleDropFiles(hDrop, POINT{pt.x, pt.y})) {
                        *pdwEffect = DROPEFFECT_LINK;
                    }
                    GlobalUnlock(stg.hGlobal);
                }
            }
            ReleaseStgMedium(&stg);
        }

        m_owner->ClearDropFeedback();
        m_canAccept = false;
        m_dragAllDirs = false;
        m_firstDragPath.clear();
        return S_OK;
    }

private:
    ~DropTarget() = default;

    static bool HasValidHDrop(IDataObject* pDataObj) noexcept {
        if (!pDataObj) return false;
        FORMATETC fmt{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        return pDataObj->QueryGetData(&fmt) == S_OK;
    }

    std::atomic<ULONG> m_refCount{1};
    BookmarkBar* m_owner = nullptr;
    bool m_canAccept = false;
    bool m_dragAllDirs = false;
    std::wstring m_firstDragPath;
};

BookmarkBar::BookmarkBar() = default;

BookmarkBar::~BookmarkBar() {
    Destroy();
}

int BookmarkBar::Scale(int dip) const noexcept {
    return MulDiv(dip, static_cast<int>(m_dpi), 96);
}

int BookmarkBar::PreferredHeight() const noexcept {
    return Scale(kBaseHeightDip);
}

void BookmarkBar::EnsureClassRegistered(HINSTANCE hInst) {
    static bool s_registered = false;
    if (s_registered) {
        return;
    }
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = &BookmarkBar::WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kBookmarkBarClassName;
    if (RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
        s_registered = true;
    }
}

LRESULT CALLBACK BookmarkBar::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        auto* self = static_cast<BookmarkBar*>(cs->lpCreateParams);
        self->m_hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }

    auto* self = reinterpret_cast<BookmarkBar*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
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

bool BookmarkBar::Create(HWND parentHwnd,
                         UINT dpi,
                         BookmarkModel* model,
                         IconCache* iconCache,
                         BookmarkMenuController* menuController,
                         int maxButtonWidthDip,
                         BookmarkClipMode clipMode,
                         bool closeMenuOnMiddleClick,
                         BookmarkBarCallbacks callbacks) {
    m_dpi = dpi ? dpi : 96;
    m_model = model;
    m_iconCache = iconCache;
    m_menuController = menuController;
    m_maxButtonWidthDip = std::clamp(maxButtonWidthDip, 40, 400);
    m_clipMode = clipMode;
    m_closeMenuOnMiddleClick = closeMenuOnMiddleClick;
    m_callbacks = std::move(callbacks);

    const HINSTANCE hInst = GetModuleHandleW(nullptr);
    EnsureClassRegistered(hInst);
    RebuildFont();

    HWND hwnd = CreateWindowExW(
        0,
        kBookmarkBarClassName,
        L"",
        WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
        0,
        0,
        100,
        PreferredHeight(),
        parentHwnd,
        nullptr,
        hInst,
        this);
    if (!hwnd) {
        return false;
    }

    m_tooltipHwnd = CreateWindowExW(
        WS_EX_TOPMOST,
        TOOLTIPS_CLASSW,
        nullptr,
        WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        m_hwnd,
        nullptr,
        hInst,
        nullptr);
    if (m_tooltipHwnd) {
        TOOLINFOW ti{};
        ti.cbSize = sizeof(ti);
        ti.uFlags = TTF_SUBCLASS | TTF_IDISHWND;
        ti.hwnd = m_hwnd;
        ti.uId = reinterpret_cast<UINT_PTR>(m_hwnd);
        ti.lpszText = const_cast<LPWSTR>(L"");
        SendMessageW(m_tooltipHwnd, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
    }

    m_dropTarget = new DropTarget(this);
    RegisterDragDrop(m_hwnd, m_dropTarget);

    RecomputeLayouts();
    return true;
}

void BookmarkBar::Destroy() {
    if (m_dropTarget) {
        m_dropTarget->Detach();
    }
    if (m_hwnd && IsWindow(m_hwnd)) {
        RevokeDragDrop(m_hwnd);
        if (m_tooltipHwnd && IsWindow(m_tooltipHwnd)) {
            DestroyWindow(m_tooltipHwnd);
        }
        DestroyWindow(m_hwnd);
    }
    m_tooltipHwnd = nullptr;
    m_hwnd = nullptr;
    if (m_dropTarget) {
        m_dropTarget->Release();
        m_dropTarget = nullptr;
    }
}

void BookmarkBar::RebuildFont() {
    LOGFONTW lf{};
    lf.lfHeight = -MulDiv(9, static_cast<int>(m_dpi), 72);
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(lf.lfFaceName, L"Segoe UI");
    m_font.reset(CreateFontIndirectW(&lf));

    LOGFONTW iconLf{};
    iconLf.lfHeight = -MulDiv(11, static_cast<int>(m_dpi), 72);
    iconLf.lfWeight = FW_NORMAL;
    iconLf.lfCharSet = DEFAULT_CHARSET;
    iconLf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(iconLf.lfFaceName, L"Segoe MDL2 Assets");
    m_iconFont.reset(CreateFontIndirectW(&iconLf));
}

void BookmarkBar::SetBounds(int x, int y, int width, int height) {
    if (!m_hwnd) {
        return;
    }
    SetWindowPos(m_hwnd, nullptr, x, y, std::max(1, width), std::max(1, height), SWP_NOZORDER | SWP_NOACTIVATE);
    RecomputeLayouts();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void BookmarkBar::SetVisible(bool visible) {
    if (m_hwnd && IsWindow(m_hwnd)) {
        ShowWindow(m_hwnd, visible ? SW_SHOW : SW_HIDE);
    }
}

void BookmarkBar::SetDpi(UINT dpi) {
    m_dpi = dpi ? dpi : 96;
    RebuildFont();
    RecomputeLayouts();
    if (m_hwnd) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void BookmarkBar::SetMaxButtonWidthDip(int dip) {
    m_maxButtonWidthDip = std::clamp(dip, 40, 400);
    RecomputeLayouts();
    if (m_hwnd) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void BookmarkBar::SetClipMode(BookmarkClipMode mode) {
    if (m_clipMode != mode) {
        m_clipMode = mode;
        if (m_hwnd && IsWindow(m_hwnd)) {
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
    }
}

void BookmarkBar::SetFolderIconStyle(BookmarkFolderIconStyle style) {
    if (m_folderIconStyle != style) {
        m_folderIconStyle = style;
        if (m_hwnd && IsWindow(m_hwnd)) {
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
    }
}

void BookmarkBar::SetCloseMenuOnMiddleClick(bool closeOnMiddle) {
    m_closeMenuOnMiddleClick = closeOnMiddle;
}

void BookmarkBar::Refresh() {
    RecomputeLayouts();
    if (m_hwnd && IsWindow(m_hwnd)) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void BookmarkBar::RecomputeLayouts() {
    m_layouts.clear();
    m_visibleCount = 0;
    m_hasOverflow = false;
    m_overflowRect = {};
    if (!m_hwnd || !m_model) {
        return;
    }

    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    const int clientW = rc.right - rc.left;
    const int clientH = rc.bottom - rc.top;
    const int padX = Scale(6);
    const int btnTop = Scale(3);
    const int btnBottom = std::max(btnTop + 1, clientH - Scale(3));
    const int gap = Scale(4);
    const int overflowW = Scale(24);
    const int maxBtnW = Scale(m_maxButtonWidthDip);

    const auto& roots = m_model->Roots();
    const int rightLimitWithOverflow = std::max(padX, clientW - padX - overflowW - gap);
    const int rightLimitNoOverflow = std::max(padX, clientW - padX);

    HDC hdc = GetDC(m_hwnd);
    HGDIOBJ oldFont = (hdc && m_font) ? SelectObject(hdc, m_font.get()) : nullptr;

    int curX = padX;
    for (size_t i = 0; i < roots.size(); ++i) {
        const auto& node = roots[i];
        const std::wstring& label = node.title.empty() ? node.path : node.title;
        int textW = Scale(48);
        if (hdc && !label.empty()) {
            RECT tr{};
            DrawTextW(hdc, label.c_str(), static_cast<int>(label.size()), &tr, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
            textW = tr.right - tr.left;
        }
        const int leftChrome = Scale(kPadLeftDip + kIconSizeDip + kIconTextGapDip);
        const int rightChrome = Scale(kBookmarkRightPadDip);
        const int minBtnW = std::min(Scale(44), maxBtnW);
        const int btnW = std::clamp(leftChrome + textW + Scale(kTextSafetyDip) + rightChrome, minBtnW, maxBtnW);
        const bool isLast = (i + 1 == roots.size());
        const int limit = isLast ? rightLimitNoOverflow : rightLimitWithOverflow;

        if (curX + btnW > limit && !m_layouts.empty()) {
            m_hasOverflow = true;
            break;
        }
        if (curX + btnW > limit && isLast && m_layouts.empty()) {
            // Even single button might fit clipped or trigger overflow if window is super narrow
            if (curX + Scale(44) > rightLimitNoOverflow) {
                m_hasOverflow = true;
                break;
            }
        }

        if (limit <= curX + Scale(24)) {
            m_hasOverflow = true;
            break;
        }

        m_layouts.push_back(ButtonLayout{
            .rootIndex = i,
            .rect = RECT{curX, btnTop, std::min(curX + btnW, limit), btnBottom},
        });
        curX += btnW + gap;
        ++m_visibleCount;
    }

    if (hdc && oldFont) {
        SelectObject(hdc, oldFont);
    }
    if (hdc) {
        ReleaseDC(m_hwnd, hdc);
    }

    if (m_visibleCount < roots.size()) {
        m_hasOverflow = true;
    }
    if (m_hasOverflow) {
        const int ox = std::min(curX, std::max(padX, clientW - padX - overflowW));
        m_overflowRect = RECT{ox, btnTop, ox + overflowW, btnBottom};
    }
}

BookmarkBar::HitResult BookmarkBar::HitTest(POINT pt) const noexcept {
    for (const auto& lay : m_layouts) {
        if (PtInRect(&lay.rect, pt)) {
            return {HitKind::Item, lay.rootIndex};
        }
    }
    if (m_hasOverflow && PtInRect(&m_overflowRect, pt)) {
        return {HitKind::Overflow, 0};
    }
    return {HitKind::None, 0};
}

RECT BookmarkBar::RectForHit(const HitResult& hit) const noexcept {
    if (hit.kind == HitKind::Overflow) {
        return m_overflowRect;
    }
    if (hit.kind == HitKind::Item) {
        for (const auto& lay : m_layouts) {
            if (lay.rootIndex == hit.rootIndex) {
                return lay.rect;
            }
        }
    }
    return {};
}

void BookmarkBar::Paint(HDC hdc) {
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) {
        return;
    }

    const ThemePalette& pal = GetThemePalette();

    HDC memDc = m_backBuffer.Begin(hdc, w, h);
    if (!memDc) {
        return;
    }
    HGDIOBJ oldFont = m_font ? SelectObject(memDc, m_font.get()) : nullptr;

    FillSolidRect(memDc, rc, pal.barBg);
    DrawLineSolid(memDc, 0, h - 1, w, h - 1, pal.barDivider);

    SetBkMode(memDc, TRANSPARENT);
    const int iconSize = Scale(kIconSizeDip);

    if (m_model) {
        const auto& roots = m_model->Roots();
        for (const auto& lay : m_layouts) {
            if (lay.rootIndex >= roots.size()) continue;
            const auto& node = roots[lay.rootIndex];
            const bool hovered = (m_hover.kind == HitKind::Item && m_hover.rootIndex == lay.rootIndex);
            const bool dropFolderTarget = m_dragOverActive && !m_dropTargetFolderId.empty() && m_dropTargetFolderId == node.id;
            const bool dropFileTarget = m_dragOverActive && !m_dropTargetBookmarkId.empty() && m_dropTargetBookmarkId == node.id;

            COLORREF btnBg = pal.barBg;
            if (dropFolderTarget || dropFileTarget) {
                btnBg = pal.accentFill;
                FillSolidRect(memDc, lay.rect, btnBg);
                if (dropFileTarget) {
                    FrameSolidRect(memDc, lay.rect, pal.dropTargetHighlight);
                }
            } else if (hovered) {
                btnBg = pal.btnHoverBg;
                FillSolidRect(memDc, lay.rect, btnBg);
            }

            const int iy = lay.rect.top + ((lay.rect.bottom - lay.rect.top) - iconSize) / 2;
            const RECT iconRc{lay.rect.left + Scale(kPadLeftDip), iy,
                              lay.rect.left + Scale(kPadLeftDip) + iconSize, iy + iconSize};
            if (node.type == BookmarkNodeType::Folder) {
                if (m_folderIconStyle == BookmarkFolderIconStyle::MinimalOutline && m_iconFont) {
                    SelectObject(memDc, m_iconFont.get());
                    SetTextColor(memDc, pal.iconEnabled);
                    RECT glyphRc = iconRc;
                    DrawTextW(memDc, L"\uE838", 1, &glyphRc,
                              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                    if (m_font) SelectObject(memDc, m_font.get());
                } else if (m_folderIconStyle == BookmarkFolderIconStyle::NativeWithBadge) {
                    HICON icon = m_iconCache ? m_iconCache->GetFolderIcon() : nullptr;
                    if (icon) {
                        DrawIconEx(memDc, iconRc.left, iconRc.top, icon, iconSize, iconSize, 0, nullptr, DI_NORMAL);
                    }
                    DrawFolderCornerBadge(memDc, iconRc, pal.accent, btnBg);
                } else {
                    HICON icon = m_iconCache ? m_iconCache->GetOpenFolderIcon() : nullptr;
                    if (icon) {
                        DrawIconEx(memDc, iconRc.left, iconRc.top, icon, iconSize, iconSize, 0, nullptr, DI_NORMAL);
                    }
                }
            } else {
                HICON icon = m_iconCache ? m_iconCache->GetIconOrRequest(node.path, m_hwnd, kMsgIconReady) : nullptr;
                if (icon) {
                    DrawIconEx(memDc, iconRc.left, iconRc.top, icon, iconSize, iconSize, 0, nullptr, DI_NORMAL);
                }
            }

            const int textLeft = iconRc.right + Scale(kIconTextGapDip);
            const int rightPad = Scale(kBookmarkRightPadDip);
            RECT tr{textLeft, lay.rect.top, lay.rect.right - rightPad, lay.rect.bottom};
            SetTextColor(memDc, pal.textPrimary);
            const std::wstring& label = node.title.empty() ? node.path : node.title;
            if (tr.right > tr.left && !label.empty()) {
                RECT calcRc{};
                DrawTextW(
                    memDc,
                    label.c_str(),
                    static_cast<int>(label.size()),
                    &calcRc,
                    DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
                const int textW = calcRc.right - calcRc.left;
                const int availTextW = tr.right - tr.left;

                const int savedDc = SaveDC(memDc);
                IntersectClipRect(memDc, tr.left, tr.top, tr.right, tr.bottom);
                RECT drawRc = tr;
                if (textW > availTextW && m_clipMode == BookmarkClipMode::Right) {
                    drawRc.left = tr.right - textW;
                } else {
                    drawRc.right = std::max(tr.right, tr.left + textW);
                }
                DrawTextW(
                    memDc,
                    label.c_str(),
                    static_cast<int>(label.size()),
                    &drawRc,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                RestoreDC(memDc, savedDc);
            }
        }
    }

    if (m_hasOverflow) {
        if (m_hover.kind == HitKind::Overflow) {
            FillSolidRect(memDc, m_overflowRect, pal.btnHoverBg);
        }
        RECT orRc = m_overflowRect;
        SetTextColor(memDc, pal.textPrimary);
        DrawTextW(memDc, L"\u00BB", 1, &orRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }

    if (m_dragOverActive && m_dropInsertX >= 0) {
        const int lw = std::max(1, Scale(2));
        RECT insRc{m_dropInsertX - lw / 2, Scale(3), m_dropInsertX - lw / 2 + lw, h - Scale(4)};
        FillSolidRect(memDc, insRc, pal.dropTargetHighlight);
    }

    m_backBuffer.End(hdc, 0, 0, w, h);
    if (oldFont) {
        SelectObject(memDc, oldFont);
    }
}

void BookmarkBar::UpdateTooltip(const HitResult& hit) {
    if (!m_tooltipHwnd || !m_model) {
        return;
    }
    std::wstring tip;
    if (hit.kind == HitKind::Item && hit.rootIndex < m_model->Roots().size()) {
        const auto& node = m_model->Roots()[hit.rootIndex];
        tip = (node.type == BookmarkNodeType::Bookmark) ? node.path : node.title;
    } else if (hit.kind == HitKind::Overflow) {
        tip = Tr(L"更多书签", L"More Bookmarks");
    }

    if (tip == m_lastTooltipText) {
        return;
    }
    m_lastTooltipText = std::move(tip);

    SendMessageW(m_tooltipHwnd, TTM_POP, 0, 0);
    TOOLINFOW ti{};
    ti.cbSize = sizeof(ti);
    ti.hwnd = m_hwnd;
    ti.uId = reinterpret_cast<UINT_PTR>(m_hwnd);
    ti.lpszText = const_cast<LPWSTR>(m_lastTooltipText.c_str());
    SendMessageW(m_tooltipHwnd, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&ti));
}

BookmarkPopupCallbacks BookmarkBar::MakePopupCallbacks(const std::string& contextFolderId) {
    return BookmarkPopupCallbacks{
        .onOpenCurrentTab = m_callbacks.onOpenCurrentTab,
        .onOpenNewTabBackground = m_callbacks.onOpenNewTabBackground,
        .onContextMenu = [this, contextFolderId](const std::string& nodeId, POINT screenPt) {
            ShowNodeContextMenu(nodeId, contextFolderId, screenPt);
        },
        .onMoveNode = [this](const std::string& nodeId, const std::string& targetFolderId, int targetIndex) -> bool {
            if (!m_model || !m_model->MoveNode(nodeId, targetFolderId, targetIndex)) {
                return false;
            }
            if (m_menuController) {
                m_menuController->RefreshFromModel(m_model);
            }
            OnBookmarkMutated();
            return true;
        },
        .onExternalDragMove = [this](const std::string& nodeId, POINT screenPt) {
            if (!m_hwnd || !IsWindow(m_hwnd) || !IsWindowVisible(m_hwnd)) {
                ClearDropFeedback();
                return;
            }
            RECT barRc{};
            GetWindowRect(m_hwnd, &barRc);
            if (!PtInRect(&barRc, screenPt)) {
                ClearDropFeedback();
                return;
            }
            UpdateDropFeedback(screenPt, nodeId);
        },
        .onExternalDragDrop = [this](const std::string& nodeId, POINT screenPt) -> bool {
            if (!m_hwnd || !IsWindow(m_hwnd) || !IsWindowVisible(m_hwnd) || !m_model) {
                ClearDropFeedback();
                return false;
            }
            RECT barRc{};
            GetWindowRect(m_hwnd, &barRc);
            if (!PtInRect(&barRc, screenPt)) {
                ClearDropFeedback();
                return false;
            }
            UpdateDropFeedback(screenPt, nodeId);
            const std::string dstFolder = m_dropTargetFolderId;
            const int dstIdx = m_dropInsertIndex;
            ClearDropFeedback();
            if (m_menuController) {
                m_menuController->DismissAll();
            }
            if (!m_model->MoveNode(nodeId, dstFolder, dstIdx)) {
                return false;
            }
            OnBookmarkMutated();
            return true;
        },
        .onExternalDragCancel = [this]() {
            ClearDropFeedback();
        },
        .isDescendantOrSelf = [this](const std::string& ancestorId, const std::string& candidateId) -> bool {
            return m_model && m_model->IsDescendantOrSelf(ancestorId, candidateId);
        },
    };
}

void BookmarkBar::ShowFolderPopup(size_t rootIndex) {
    if (!m_model || !m_menuController || rootIndex >= m_model->Roots().size()) {
        return;
    }
    const auto& folder = m_model->Roots()[rootIndex];
    if (folder.type != BookmarkNodeType::Folder) {
        return;
    }

    std::vector<const BookmarkNode*> items;
    items.reserve(folder.children.size());
    for (const auto& c : folder.children) {
        items.push_back(&c);
    }

    RECT r{};
    for (const auto& lay : m_layouts) {
        if (lay.rootIndex == rootIndex) {
            r = lay.rect;
            break;
        }
    }
    MapWindowPoints(m_hwnd, nullptr, reinterpret_cast<POINT*>(&r), 2);
    POINT pos{r.left, r.bottom + 1};

    m_menuController->Show(
        GetParent(m_hwnd),
        pos,
        &r,
        m_dpi,
        std::move(items),
        m_iconCache,
        m_closeMenuOnMiddleClick,
        MakePopupCallbacks(folder.id),
        folder.id,
        0);
}

void BookmarkBar::ShowOverflowPopup() {
    if (!m_model || !m_menuController) {
        return;
    }
    const auto& roots = m_model->Roots();
    if (m_visibleCount >= roots.size()) {
        return;
    }

    std::vector<const BookmarkNode*> items;
    items.reserve(roots.size() - m_visibleCount);
    for (size_t i = m_visibleCount; i < roots.size(); ++i) {
        items.push_back(&roots[i]);
    }

    RECT r = m_overflowRect;
    MapWindowPoints(m_hwnd, nullptr, reinterpret_cast<POINT*>(&r), 2);
    POINT pos{r.left, r.bottom + 1};

    m_menuController->Show(
        GetParent(m_hwnd),
        pos,
        &r,
        m_dpi,
        std::move(items),
        m_iconCache,
        m_closeMenuOnMiddleClick,
        MakePopupCallbacks(""),
        "",
        m_visibleCount);
}

void BookmarkBar::ShowNodeContextMenu(const std::string& nodeId,
                                      const std::string& parentFolderId,
                                      POINT screenPt) {
    if (!m_model) {
        return;
    }
    const std::string safeNodeId(nodeId);
    const std::string safeParentId(parentFolderId);
    const BookmarkNode* node = safeNodeId.empty() ? nullptr : m_model->FindNode(safeNodeId);

    HMENU menu = CreatePopupMenu();
    if (!menu) {
        return;
    }

    if (node && node->type == BookmarkNodeType::Bookmark) {
        AppendMenuW(menu, MF_STRING, kCmdOpenNewTab, Tr(L"在新标签打开", L"Open in New Tab"));
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }
    AppendMenuW(menu, MF_STRING, kCmdAddCurrent, Tr(L"添加当前文件夹", L"Add Current Folder"));
    AppendMenuW(menu, MF_STRING, kCmdNewFolder, Tr(L"新建文件夹", L"New Folder"));
    if (node) {
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        if (node->type == BookmarkNodeType::Bookmark) {
            AppendMenuW(menu, MF_STRING, kCmdEdit, Tr(L"编辑书签...", L"Edit Bookmark..."));
        }
        AppendMenuW(menu, MF_STRING, kCmdRename, Tr(L"重命名...", L"Rename..."));
        AppendMenuW(menu, MF_STRING, kCmdDelete, Tr(L"删除", L"Delete"));
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdHideBar, Tr(L"隐藏书签栏", L"Hide Bookmark Bar"));

    HWND owner = GetParent(m_hwnd);
    const UINT cmd = TrackPopupMenu(
        menu,
        TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
        screenPt.x,
        screenPt.y,
        0,
        owner,
        nullptr);
    DestroyMenu(menu);

    node = safeNodeId.empty() ? nullptr : m_model->FindNode(safeNodeId);
    std::string targetFolderId = safeParentId;
    if (node && node->type == BookmarkNodeType::Folder) {
        targetFolderId = node->id;
    }

    switch (cmd) {
    case kCmdOpenNewTab:
        if (node && node->type == BookmarkNodeType::Bookmark && m_callbacks.onOpenNewTabBackground) {
            m_callbacks.onOpenNewTabBackground(node->path);
        }
        break;

    case kCmdAddCurrent:
        if (m_callbacks.getCurrentFolderInfo) {
            auto [title, path] = m_callbacks.getCurrentFolderInfo();
            if (!path.empty()) {
                m_model->AddBookmark(targetFolderId, -1, title.empty() ? path : title, path);
                OnBookmarkMutated();
            }
        }
        break;

    case kCmdNewFolder: {
        auto name = ShowTextInputDialog(
            owner,
            Tr(L"新建书签文件夹", L"New Bookmark Folder"),
            Tr(L"文件夹名称：", L"Folder name:"),
            Tr(L"新建文件夹", L"New Folder"));
        if (name && !name->empty()) {
            m_model->AddFolder(targetFolderId, -1, *name);
            OnBookmarkMutated();
        }
        break;
    }

    case kCmdEdit:
        if (node && node->type == BookmarkNodeType::Bookmark) {
            auto edited = ShowBookmarkEditDialog(
                owner, Tr(L"编辑书签", L"Edit Bookmark"), node->title, node->path);
            if (edited && !edited->first.empty() && !edited->second.empty() &&
                m_model->FindNode(safeNodeId) != nullptr) {
                m_model->UpdateBookmark(safeNodeId, edited->first, edited->second);
                OnBookmarkMutated();
            }
        }
        break;

    case kCmdRename:
        if (node) {
            auto renamed = ShowTextInputDialog(
                owner, Tr(L"重命名", L"Rename"), Tr(L"新名称：", L"New name:"), node->title);
            if (renamed && !renamed->empty() &&
                m_model->FindNode(safeNodeId) != nullptr) {
                m_model->RenameNode(safeNodeId, *renamed);
                OnBookmarkMutated();
            }
        }
        break;

    case kCmdDelete:
        if (node) {
            m_model->DeleteNode(safeNodeId);
            OnBookmarkMutated();
        }
        break;

    case kCmdHideBar:
        if (m_callbacks.onHideBookmarkBar) {
            m_callbacks.onHideBookmarkBar();
        }
        break;

    default:
        break;
    }
}

void BookmarkBar::OnBookmarkMutated() {
    Refresh();
    if (m_callbacks.onBookmarksChanged) {
        m_callbacks.onBookmarksChanged();
    }
}

std::string BookmarkBar::FindFileDropBookmarkTarget(POINT screenPt, bool requireCenter) const {
    if (!m_hwnd || !m_model) {
        return {};
    }
    POINT pt = screenPt;
    ScreenToClient(m_hwnd, &pt);
    const HitResult hit = HitTest(pt);
    if (hit.kind != HitKind::Item || hit.rootIndex >= m_model->Roots().size()) {
        return {};
    }
    const auto& node = m_model->Roots()[hit.rootIndex];
    if (node.type != BookmarkNodeType::Bookmark || node.path.empty()) {
        return {};
    }
    const DWORD attrs = GetFileAttributesW(node.path.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        return {};
    }
    if (!requireCenter) {
        for (const auto& lay : m_layouts) {
            if (lay.rootIndex == hit.rootIndex) {
                const int w = std::max<int>(1, lay.rect.right - lay.rect.left);
                const int edge = std::clamp(w * 20 / 100, Scale(5), Scale(12));
                if (pt.x <= lay.rect.left + edge || pt.x >= lay.rect.right - edge) {
                    return {};
                }
                break;
            }
        }
    }
    return node.id;
}

void BookmarkBar::UpdateFileTransferFeedback(const std::string& targetBookmarkId) {
    if (m_dragOverActive && m_dropTargetBookmarkId == targetBookmarkId &&
        m_dropInsertX == -1 && m_dropTargetFolderId.empty()) {
        return;
    }
    m_dragOverActive = true;
    m_dropInsertX = -1;
    m_dropInsertIndex = -1;
    m_dropTargetFolderId.clear();
    m_dropTargetBookmarkId = targetBookmarkId;
    if (m_hwnd && IsWindow(m_hwnd)) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void BookmarkBar::UpdateDropFeedback(POINT screenPt, const std::string& dragNodeId) {
    if (!m_hwnd || !m_model) {
        return;
    }
    POINT pt = screenPt;
    ScreenToClient(m_hwnd, &pt);

    m_dragOverActive = true;
    m_dropInsertX = -1;
    m_dropInsertIndex = -1;
    m_dropTargetFolderId.clear();
    m_dropTargetBookmarkId.clear();

    const auto& roots = m_model->Roots();
    for (const auto& lay : m_layouts) {
        if (lay.rootIndex >= roots.size()) continue;
        const auto& node = roots[lay.rootIndex];
        if (node.type == BookmarkNodeType::Folder &&
            pt.x >= lay.rect.left && pt.x <= lay.rect.right) {
            const bool canDropInto =
                dragNodeId.empty() || !m_model->IsDescendantOrSelf(dragNodeId, node.id);
            if (canDropInto) {
                if (dragNodeId.empty()) {
                    if (PtInRect(&lay.rect, pt)) {
                        m_dropTargetFolderId = node.id;
                        InvalidateRect(m_hwnd, nullptr, FALSE);
                        return;
                    }
                } else {
                    const int w = std::max<int>(1, lay.rect.right - lay.rect.left);
                    const int edge = std::clamp(w * 18 / 100, Scale(5), Scale(12));
                    if (pt.x > lay.rect.left + edge && pt.x < lay.rect.right - edge) {
                        m_dropTargetFolderId = node.id;
                        InvalidateRect(m_hwnd, nullptr, FALSE);
                        return;
                    }
                }
            }
        }
    }

    int insertIdx = static_cast<int>(m_layouts.size());
    int insertX = m_layouts.empty() ? Scale(6) : static_cast<int>(m_layouts.back().rect.right + Scale(2));
    for (size_t i = 0; i < m_layouts.size(); ++i) {
        const RECT& r = m_layouts[i].rect;
        const int mid = (r.left + r.right) / 2;
        if (pt.x < mid) {
            insertIdx = static_cast<int>(m_layouts[i].rootIndex);
            insertX = std::max<int>(Scale(4), static_cast<int>(r.left - Scale(2)));
            break;
        }
    }
    m_dropInsertIndex = insertIdx;
    m_dropInsertX = insertX;
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void BookmarkBar::ClearDropFeedback() {
    if (!m_dragOverActive) {
        return;
    }
    m_dragOverActive = false;
    m_dropInsertX = -1;
    m_dropInsertIndex = -1;
    m_dropTargetFolderId.clear();
    m_dropTargetBookmarkId.clear();
    if (m_hwnd && IsWindow(m_hwnd)) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

bool BookmarkBar::HandleDropFiles(HDROP hDrop, POINT screenPt) {
    if (!m_model || !hDrop) {
        return false;
    }
    UpdateDropFeedback(screenPt);

    const UINT count = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
    if (count == 0) {
        return false;
    }

    int insertIndex = m_dropInsertIndex;
    bool addedAny = false;
    for (UINT i = 0; i < count; ++i) {
        const UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
        if (len == 0) continue;
        std::wstring path(len + 1, L'\0');
        if (DragQueryFileW(hDrop, i, path.data(), len + 1) == 0) continue;
        path.resize(len);

        const DWORD attrs = GetFileAttributesW(path.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            continue;
        }

        std::filesystem::path fsPath(path);
        std::wstring title = fsPath.filename().wstring();
        if (title.empty()) {
            title = path;
        }
        m_model->AddBookmark(m_dropTargetFolderId, insertIndex, std::move(title), std::move(path));
        if (insertIndex >= 0) {
            ++insertIndex;
        }
        addedAny = true;
    }

    if (addedAny) {
        OnBookmarkMutated();
    }
    return addedAny;
}

void BookmarkBar::UpdateExternalDropFeedback(POINT screenPt) {
    if (!m_hwnd || !IsWindow(m_hwnd) || !IsWindowVisible(m_hwnd)) {
        ClearDropFeedback();
        return;
    }
    RECT barRc{};
    GetWindowRect(m_hwnd, &barRc);
    if (!PtInRect(&barRc, screenPt)) {
        ClearDropFeedback();
        return;
    }
    UpdateDropFeedback(screenPt);
}

bool BookmarkBar::CommitExternalBookmarkDrop(const std::wstring& title, const std::wstring& path, POINT screenPt) {
    if (!m_hwnd || !IsWindow(m_hwnd) || !IsWindowVisible(m_hwnd) || !m_model || path.empty()) {
        ClearDropFeedback();
        return false;
    }
    RECT barRc{};
    GetWindowRect(m_hwnd, &barRc);
    if (!PtInRect(&barRc, screenPt)) {
        ClearDropFeedback();
        return false;
    }
    UpdateDropFeedback(screenPt);
    const std::wstring finalTitle = title.empty() ? path : title;
    m_model->AddBookmark(m_dropTargetFolderId, m_dropInsertIndex, finalTitle, path);
    ClearDropFeedback();
    OnBookmarkMutated();
    return true;
}

void BookmarkBar::ClearExternalDropFeedback() {
    ClearDropFeedback();
}

std::optional<RECT> BookmarkBar::ItemRectForRootIndex(size_t rootIndex) const noexcept {
    for (const auto& lay : m_layouts) {
        if (lay.rootIndex == rootIndex) {
            return lay.rect;
        }
    }
    return std::nullopt;
}

LRESULT BookmarkBar::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;

    case WM_DESTROY:
        if (m_dropTarget) {
            m_dropTarget->Detach();
        }
        RevokeDragDrop(m_hwnd);
        m_backBuffer.Reset();
        if (m_tooltipHwnd && IsWindow(m_tooltipHwnd)) {
            DestroyWindow(m_tooltipHwnd);
            m_tooltipHwnd = nullptr;
        }
        return 0;

    case kMsgIconReady:
        InvalidateRect(m_hwnd, nullptr, FALSE);
        if (m_menuController) {
            m_menuController->NotifyIconsUpdated();
        }
        return 0;

    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(m_hwnd, &ps);
        Paint(hdc);
        EndPaint(m_hwnd, &ps);
        return 0;
    }

    case WM_MOUSEMOVE: {
        if (!m_trackingMouse) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
            TrackMouseEvent(&tme);
            m_trackingMouse = true;
        }
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};

        if (m_mouseDownItem && (wParam & MK_LBUTTON) && !m_dragNodeId.empty()) {
            if (!m_draggingBookmark) {
                const int thresh = std::max(5, GetSystemMetrics(SM_CXDRAG));
                if (std::abs(pt.x - m_dragStartPt.x) >= thresh ||
                    std::abs(pt.y - m_dragStartPt.y) >= thresh) {
                    m_draggingBookmark = true;
                    SetCapture(m_hwnd);
                }
            }
            if (m_draggingBookmark) {
                POINT screenPt = pt;
                ClientToScreen(m_hwnd, &screenPt);
                if (m_menuController && m_menuController->IsOpen() &&
                    m_menuController->UpdateDragOver(m_dragNodeId, screenPt)) {
                    ClearDropFeedback();
                    return 0;
                }
                RECT barRc{};
                GetWindowRect(m_hwnd, &barRc);
                InflateRect(&barRc, 0, Scale(12));
                if (PtInRect(&barRc, screenPt)) {
                    UpdateDropFeedback(screenPt, m_dragNodeId);
                } else {
                    ClearDropFeedback();
                }
                return 0;
            }
        }

        HitResult hit = HitTest(pt);
        if (hit.kind != m_hover.kind || hit.rootIndex != m_hover.rootIndex) {
            const RECT oldRc = RectForHit(m_hover);
            const RECT newRc = RectForHit(hit);
            m_hover = hit;
            UpdateTooltip(hit);
            if (!IsRectEmpty(&oldRc)) {
                InvalidateRect(m_hwnd, &oldRc, FALSE);
            }
            if (!IsRectEmpty(&newRc) && !EqualRect(&oldRc, &newRc)) {
                InvalidateRect(m_hwnd, &newRc, FALSE);
            }
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        m_trackingMouse = false;
        if (m_hover.kind != HitKind::None) {
            const RECT oldRc = RectForHit(m_hover);
            m_hover = {};
            UpdateTooltip(m_hover);
            if (!IsRectEmpty(&oldRc)) {
                InvalidateRect(m_hwnd, &oldRc, FALSE);
            }
        }
        return 0;

    case WM_LBUTTONDOWN: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        HitResult hit = HitTest(pt);
        if (hit.kind == HitKind::Overflow) {
            ShowOverflowPopup();
            return 0;
        }
        if (hit.kind == HitKind::Item && m_model && hit.rootIndex < m_model->Roots().size()) {
            const auto& node = m_model->Roots()[hit.rootIndex];
            m_mouseDownItem = true;
            m_draggingBookmark = false;
            m_pressRootIndex = hit.rootIndex;
            m_dragNodeId = node.id;
            m_dragStartPt = pt;
        } else if (m_menuController) {
            m_menuController->DismissAll();
        }
        return 0;
    }

    case WM_LBUTTONUP: {
        const bool wasDown = m_mouseDownItem;
        const bool wasDragging = m_draggingBookmark;
        const size_t pressIdx = m_pressRootIndex;
        const std::string dragId = std::move(m_dragNodeId);
        m_mouseDownItem = false;
        m_draggingBookmark = false;
        m_dragNodeId.clear();

        if (wasDragging) {
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ClientToScreen(m_hwnd, &pt);

            bool hasPopupDrop = false;
            if (m_menuController && m_menuController->IsOpen() &&
                m_menuController->IsPointInAnyMenu(pt)) {
                hasPopupDrop = true;
            }

            if (!hasPopupDrop) {
                RECT barRc{};
                GetWindowRect(m_hwnd, &barRc);
                InflateRect(&barRc, 0, Scale(12));
                if (PtInRect(&barRc, pt)) {
                    UpdateDropFeedback(pt, dragId);
                }
            }

            const bool hadDrop = m_dragOverActive;
            const std::string dstFolder = m_dropTargetFolderId;
            const int dstIdx = m_dropInsertIndex;

            // ReleaseCapture synchronously triggers WM_CAPTURECHANGED which clears drop state,
            // so we snapshot dstFolder/dstIdx BEFORE calling ReleaseCapture().
            ReleaseCapture();

            if (hasPopupDrop) {
                m_menuController->CommitDragDrop(dragId, pt);
                ClearDropFeedback();
                return 0;
            }

            ClearDropFeedback();
            if (hadDrop && m_model && m_model->MoveNode(dragId, dstFolder, dstIdx)) {
                if (m_menuController) {
                    m_menuController->DismissAll();
                }
                OnBookmarkMutated();
            }
            if (m_menuController) {
                m_menuController->ClearAllDragFeedback();
            }
            return 0;
        }

        if (wasDown && m_model && pressIdx < m_model->Roots().size()) {
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            HitResult hit = HitTest(pt);
            if (hit.kind == HitKind::Item && hit.rootIndex == pressIdx) {
                const auto& node = m_model->Roots()[pressIdx];
                if (node.type == BookmarkNodeType::Folder) {
                    ShowFolderPopup(pressIdx);
                } else {
                    if (m_menuController) {
                        m_menuController->DismissAll();
                    }
                    if (m_callbacks.onOpenCurrentTab && !node.path.empty()) {
                        m_callbacks.onOpenCurrentTab(node.path);
                    }
                }
            }
        }
        return 0;
    }

    case WM_CAPTURECHANGED:
        m_mouseDownItem = false;
        m_draggingBookmark = false;
        m_dragNodeId.clear();
        ClearDropFeedback();
        if (m_menuController) {
            m_menuController->ClearAllDragFeedback();
        }
        return 0;

    case WM_MBUTTONDOWN: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        HitResult hit = HitTest(pt);
        if (hit.kind == HitKind::Item && m_model && hit.rootIndex < m_model->Roots().size()) {
            const auto& node = m_model->Roots()[hit.rootIndex];
            if (node.type == BookmarkNodeType::Bookmark && !node.path.empty() && m_callbacks.onOpenNewTabBackground) {
                m_callbacks.onOpenNewTabBackground(node.path);
            }
        }
        return 0;
    }

    case WM_RBUTTONUP: {
        if (m_menuController) {
            m_menuController->DismissAll();
        }
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        HitResult hit = HitTest(pt);
        POINT screenPt = pt;
        ClientToScreen(m_hwnd, &screenPt);
        if (hit.kind == HitKind::Item && m_model && hit.rootIndex < m_model->Roots().size()) {
            ShowNodeContextMenu(m_model->Roots()[hit.rootIndex].id, "", screenPt);
        } else {
            ShowNodeContextMenu("", "", screenPt);
        }
        return 0;
    }

    default:
        return DefWindowProcW(m_hwnd, msg, wParam, lParam);
    }
}

}  // namespace etab
