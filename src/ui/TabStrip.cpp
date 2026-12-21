#include "ui/TabStrip.h"

#include "shell/FileOps.h"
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

constexpr wchar_t kTabStripClassName[] = L"EtabTabStrip";
constexpr int kBaseHeightDip = 30;
constexpr int kPinnedTabWidthDip = 34;
constexpr int kTabCompactMinDip = 48;
constexpr int kTabShrinkMinWithIconDip = 72;
constexpr int kTabShrinkMinNoIconDip = 56;
constexpr int kTabMaxWidthDip = 240;
constexpr int kNewBtnWidthDip = 28;
constexpr int kListBtnWidthDip = 24;
constexpr int kCaptionBtnWidthDip = 46;
constexpr UINT_PTR kDragSwitchTimerId = 401;
constexpr UINT kDragSwitchDelayMs = 450;

std::vector<std::wstring> ExtractDropFiles(IDataObject* pDataObj) {
    std::vector<std::wstring> files;
    if (!pDataObj) return files;
    FORMATETC fmt{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM stg{};
    if (SUCCEEDED(pDataObj->GetData(&fmt, &stg))) {
        if (stg.tymed == TYMED_HGLOBAL && stg.hGlobal) {
            HDROP hDrop = static_cast<HDROP>(GlobalLock(stg.hGlobal));
            if (hDrop) {
                const UINT count = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
                files.reserve(count);
                for (UINT i = 0; i < count; ++i) {
                    const UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
                    if (len == 0) continue;
                    std::wstring p(len + 1, L'\0');
                    if (DragQueryFileW(hDrop, i, p.data(), len + 1) > 0) {
                        p.resize(len);
                        files.push_back(std::move(p));
                    }
                }
                GlobalUnlock(stg.hGlobal);
            }
        }
        ReleaseStgMedium(&stg);
    }
    return files;
}

}  // namespace

class TabStrip::DropTarget final : public IDropTarget {
public:
    explicit DropTarget(TabStrip* owner) noexcept : m_owner(owner) {}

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
        m_firstFile.clear();
        m_hasFiles = false;
        if (pDataObj) {
            FORMATETC fmt{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
            STGMEDIUM stg{};
            if (SUCCEEDED(pDataObj->GetData(&fmt, &stg))) {
                if (stg.tymed == TYMED_HGLOBAL && stg.hGlobal) {
                    HDROP hDrop = static_cast<HDROP>(GlobalLock(stg.hGlobal));
                    if (hDrop) {
                        const UINT count = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
                        if (count > 0) {
                            m_hasFiles = true;
                            const UINT len = DragQueryFileW(hDrop, 0, nullptr, 0);
                            if (len > 0) {
                                m_firstFile.resize(len + 1);
                                if (DragQueryFileW(hDrop, 0, m_firstFile.data(), len + 1) > 0) {
                                    m_firstFile.resize(len);
                                } else {
                                    m_firstFile.clear();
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
        if (!m_owner || !m_hasFiles || !m_owner->m_hwnd) {
            return S_OK;
        }

        POINT clientPt{pt.x, pt.y};
        ScreenToClient(m_owner->m_hwnd, &clientPt);
        const HitResult hit = m_owner->HitTest(clientPt);
        if (hit.zone != HitZone::Tab && hit.zone != HitZone::CloseButton) {
            m_owner->ClearFileDropTarget();
            return S_OK;
        }

        const int tabIdx = static_cast<int>(hit.index);
        m_owner->UpdateFileDropTarget(POINT{pt.x, pt.y}, tabIdx);

        std::wstring destPath;
        if (m_owner->m_callbacks.getTabFileSystemPath) {
            destPath = m_owner->m_callbacks.getTabFileSystemPath(hit.index);
        }
        if (destPath.empty()) {
            // Even if tab isn't a filesystem folder (e.g. This PC), allow hover auto-switch!
            return S_OK;
        }

        bool wantMove = false;
        if (grfKeyState & MK_CONTROL) {
            wantMove = false;
        } else if (grfKeyState & MK_SHIFT) {
            wantMove = true;
        } else {
            wantMove = AreOnSameVolume(m_firstFile, destPath);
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

    IFACEMETHODIMP DragLeave() noexcept override {
        if (m_owner) {
            m_owner->ClearFileDropTarget();
        }
        m_hasFiles = false;
        m_firstFile.clear();
        return S_OK;
    }

    IFACEMETHODIMP Drop(IDataObject* pDataObj, DWORD grfKeyState, POINTL pt, DWORD* pdwEffect) noexcept override {
        if (!pdwEffect) return E_POINTER;
        const DWORD allowed = *pdwEffect;
        *pdwEffect = DROPEFFECT_NONE;
        if (!m_owner || !pDataObj || !m_owner->m_hwnd) {
            return S_OK;
        }

        POINT clientPt{pt.x, pt.y};
        ScreenToClient(m_owner->m_hwnd, &clientPt);
        const HitResult hit = m_owner->HitTest(clientPt);
        m_owner->ClearFileDropTarget();

        if (hit.zone != HitZone::Tab && hit.zone != HitZone::CloseButton) {
            return S_OK;
        }

        auto files = ExtractDropFiles(pDataObj);
        if (files.empty()) {
            return S_OK;
        }

        std::wstring destPath;
        if (m_owner->m_callbacks.getTabFileSystemPath) {
            destPath = m_owner->m_callbacks.getTabFileSystemPath(hit.index);
        }
        if (destPath.empty()) {
            return S_OK;
        }

        bool wantMove = false;
        if (grfKeyState & MK_CONTROL) {
            wantMove = false;
        } else if (grfKeyState & MK_SHIFT) {
            wantMove = true;
        } else {
            wantMove = AreOnSameVolume(files.front(), destPath);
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
        if (effect != DROPEFFECT_NONE && m_owner->m_callbacks.onDropFilesOnTab) {
            m_owner->m_callbacks.onDropFilesOnTab(hit.index, files, effect == DROPEFFECT_MOVE);
        }
        m_hasFiles = false;
        m_firstFile.clear();
        return S_OK;
    }

private:
    ~DropTarget() = default;

    std::atomic<ULONG> m_refCount{1};
    TabStrip* m_owner = nullptr;
    bool m_hasFiles = false;
    std::wstring m_firstFile;
};

TabStrip::~TabStrip() {
    Destroy();
}

void TabStrip::Destroy() {
    if (m_dropTarget) {
        m_dropTarget->Detach();
    }
    if (m_hwnd && IsWindow(m_hwnd)) {
        KillTimer(m_hwnd, kDragSwitchTimerId);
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

int TabStrip::Scale(int dip) const noexcept {
    return MulDiv(dip, static_cast<int>(m_dpi), 96);
}

int TabStrip::PreferredHeight() const noexcept {
    return Scale(kBaseHeightDip);
}

void TabStrip::EnsureClassRegistered(HINSTANCE hInst) {
    static bool s_registered = false;
    if (s_registered) {
        return;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = &TabStrip::WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kTabStripClassName;
    if (RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
        s_registered = true;
    }
}

LRESULT CALLBACK TabStrip::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        auto* self = static_cast<TabStrip*>(cs->lpCreateParams);
        self->m_hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }

    auto* self = reinterpret_cast<TabStrip*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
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

bool TabStrip::Create(HWND parentHwnd, UINT dpi, TabStripCallbacks callbacks) {
    m_dpi = dpi ? dpi : 96;
    m_callbacks = std::move(callbacks);

    const HINSTANCE hInst = GetModuleHandleW(nullptr);
    EnsureClassRegistered(hInst);
    RebuildFont();

    HWND hwnd = CreateWindowExW(
        0,
        kTabStripClassName,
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
        SendMessageW(m_tooltipHwnd, TTM_SETMAXTIPWIDTH, 0, Scale(520));
    }

    m_dropTarget = new DropTarget(this);
    RegisterDragDrop(m_hwnd, m_dropTarget);

    return true;
}

void TabStrip::SetBounds(int x, int y, int width, int height) {
    if (!m_hwnd) {
        return;
    }
    SetWindowPos(m_hwnd, nullptr, x, y, std::max(1, width), std::max(1, height), SWP_NOZORDER | SWP_NOACTIVATE);
    RecomputeLayouts();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void TabStrip::SetDpi(UINT dpi) {
    m_dpi = dpi ? dpi : 96;
    RebuildFont();
    RecomputeLayouts();
    if (m_tooltipHwnd && IsWindow(m_tooltipHwnd)) {
        SendMessageW(m_tooltipHwnd, TTM_SETMAXTIPWIDTH, 0, Scale(520));
    }
    if (m_hwnd) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void TabStrip::SetItems(std::vector<TabStripItem> items) {
    m_items = std::move(items);
    RecomputeLayouts();
    EnsureActiveTabVisible();
    if (m_hwnd) {
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void TabStrip::SetShowTabIcons(bool show) {
    if (m_showTabIcons != show) {
        m_showTabIcons = show;
        RecomputeLayouts();
        EnsureActiveTabVisible();
        if (m_hwnd) {
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
    }
}

std::optional<RECT> TabStrip::TabRectAt(size_t index) const noexcept {
    if (index >= m_layouts.size()) {
        return std::nullopt;
    }
    return m_layouts[index].tabRect;
}

void TabStrip::SetMaximized(bool maximized) {
    if (m_maximized != maximized) {
        m_maximized = maximized;
        if (m_hwnd) {
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
    }
}

void TabStrip::SetWindowActive(bool active) {
    if (m_windowActive != active) {
        m_windowActive = active;
        if (m_hwnd) {
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
    }
}

bool TabStrip::IsCaptionDragPoint(POINT clientPt) const noexcept {
    if (!m_maximized && clientPt.y < Scale(4)) {
        return false;
    }
    return HitTest(clientPt).zone == HitZone::None;
}

bool TabStrip::IsMaxButtonPoint(POINT clientPt) const noexcept {
    return PtInRect(&m_maxRect, clientPt) != FALSE;
}

void TabStrip::SetExternalMaxHover(bool hover) {
    if (m_externalMaxHover != hover) {
        m_externalMaxHover = hover;
        if (m_hwnd && IsWindow(m_hwnd)) {
            InvalidateRect(m_hwnd, &m_maxRect, FALSE);
        }
    }
}

void TabStrip::RebuildFont() {
    LOGFONTW lf{};
    lf.lfHeight = -MulDiv(9, static_cast<int>(m_dpi), 72);
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(lf.lfFaceName, L"Segoe UI");
    m_font.reset(CreateFontIndirectW(&lf));

    LOGFONTW iconLf{};
    iconLf.lfHeight = -MulDiv(8, static_cast<int>(m_dpi), 72);
    iconLf.lfWeight = FW_NORMAL;
    iconLf.lfCharSet = DEFAULT_CHARSET;
    iconLf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(iconLf.lfFaceName, L"Segoe MDL2 Assets");
    m_iconFont.reset(CreateFontIndirectW(&iconLf));
}

void TabStrip::RecomputeLayouts() {
    m_layouts.clear();
    m_newTabRect = {};
    m_tabListBtnRect = {};
    m_minRect = {};
    m_maxRect = {};
    m_closeWinRect = {};
    m_hasOverflow = false;
    m_maxScrollOffsetPx = 0;
    if (!m_hwnd) {
        return;
    }

    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    const int clientW = rc.right - rc.left;
    const int clientH = rc.bottom - rc.top;
    const int topPad = Scale(4);
    const int leftPad = Scale(6);
    const int gap = Scale(2);
    const int newBtnW = Scale(kNewBtnWidthDip);
    const int listBtnW = Scale(kListBtnWidthDip);
    const int closeSize = Scale(16);
    const int capW = Scale(kCaptionBtnWidthDip);
    const int capTotalW = capW * 3;
    const int dragReserve = Scale(24);

    m_closeWinRect = RECT{clientW - capW, 0, clientW, clientH};
    m_maxRect = RECT{clientW - capW * 2, 0, clientW - capW, clientH};
    m_minRect = RECT{clientW - capW * 3, 0, clientW - capW * 2, clientH};

    const int pinnedW = Scale(kPinnedTabWidthDip);
    int pinnedCount = 0;
    int normalCount = 0;
    for (const auto& item : m_items) {
        if (item.pinned) {
            ++pinnedCount;
        } else {
            ++normalCount;
        }
    }

    const int compactMinW = Scale(kTabCompactMinDip);
    const int shrinkMinW = Scale(m_showTabIcons ? kTabShrinkMinWithIconDip : kTabShrinkMinNoIconDip);
    const int maxTabW = Scale(kTabMaxWidthDip);
    const int iconSize = Scale(16);
    const int normalChromeW =
        Scale(8) + (m_showTabIcons ? (iconSize + Scale(6)) : 0) + Scale(4) + Scale(4) + closeSize + Scale(6);
    const int pinnedTotalW = pinnedCount * (pinnedW + gap);
    const int rightReserveNoOverflow = capTotalW + newBtnW + dragReserve;
    const int availNormalNoOverflow = std::max(0, clientW - leftPad - pinnedTotalW - rightReserveNoOverflow);

    std::vector<int> naturalW(m_items.size(), 0);
    std::vector<int> floorW(m_items.size(), 0);
    std::vector<int> tabWidths(m_items.size(), 0);

    int sumNatural = 0;
    int sumFloor = 0;
    if (normalCount > 0) {
        HDC hdc = GetDC(m_hwnd);
        HGDIOBJ oldFont = (hdc && m_font) ? SelectObject(hdc, m_font.get()) : nullptr;
        for (size_t i = 0; i < m_items.size(); ++i) {
            if (m_items[i].pinned) {
                continue;
            }
            int textW = 0;
            if (hdc && !m_items[i].title.empty()) {
                RECT tr{};
                DrawTextW(
                    hdc,
                    m_items[i].title.c_str(),
                    static_cast<int>(m_items[i].title.size()),
                    &tr,
                    DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
                textW = tr.right - tr.left;
            }
            naturalW[i] = std::clamp(normalChromeW + textW, compactMinW, maxTabW);
            floorW[i] = std::min(naturalW[i], shrinkMinW);
            sumNatural += naturalW[i];
            sumFloor += floorW[i];
        }
        if (hdc && oldFont) {
            SelectObject(hdc, oldFont);
        }
        if (hdc) {
            ReleaseDC(m_hwnd, hdc);
        }

        const int totalGap = std::max(0, normalCount - 1) * gap;
        if (sumNatural + totalGap <= availNormalNoOverflow) {
            m_hasOverflow = false;
            for (size_t i = 0; i < m_items.size(); ++i) {
                if (!m_items[i].pinned) tabWidths[i] = naturalW[i];
            }
        } else if (sumFloor + totalGap <= availNormalNoOverflow) {
            m_hasOverflow = false;
            const int surplus = availNormalNoOverflow - totalGap - sumFloor;
            const int totalSlack = std::max(1, sumNatural - sumFloor);
            int distributed = 0;
            size_t lastNormalIdx = m_items.size();
            for (size_t i = 0; i < m_items.size(); ++i) {
                if (m_items[i].pinned) continue;
                lastNormalIdx = i;
                const int slack = naturalW[i] - floorW[i];
                const int add = (slack > 0) ? MulDiv(surplus, slack, totalSlack) : 0;
                tabWidths[i] = std::min(naturalW[i], floorW[i] + add);
                distributed += (tabWidths[i] - floorW[i]);
            }
            int leftover = surplus - distributed;
            if (leftover > 0 && lastNormalIdx < m_items.size()) {
                for (size_t i = 0; i < m_items.size() && leftover > 0; ++i) {
                    if (m_items[i].pinned) continue;
                    const int room = naturalW[i] - tabWidths[i];
                    if (room > 0) {
                        const int give = std::min(room, leftover);
                        tabWidths[i] += give;
                        leftover -= give;
                    }
                }
            }
        } else {
            m_hasOverflow = true;
            for (size_t i = 0; i < m_items.size(); ++i) {
                if (!m_items[i].pinned) tabWidths[i] = floorW[i];
            }
        }
    }

    const int newBtnH = Scale(22);
    const int btnTop = topPad + ((clientH - topPad) - newBtnH) / 2;

    if (m_hasOverflow) {
        const int listBtnX = std::max(leftPad, clientW - capTotalW - listBtnW - Scale(6));
        const int newBtnX = std::max(leftPad, listBtnX - newBtnW - Scale(2));
        m_tabListBtnRect = RECT{listBtnX, btnTop, listBtnX + listBtnW, btnTop + newBtnH};
        m_newTabRect = RECT{newBtnX, btnTop, newBtnX + newBtnW, btnTop + newBtnH};
        m_scrollViewportRight = std::max(leftPad, newBtnX - Scale(4));
    } else {
        m_scrollViewportRight = std::max(leftPad, clientW - capTotalW - newBtnW - Scale(6));
        m_scrollOffsetPx = 0;
    }

    m_pinnedEndX = leftPad + pinnedTotalW;
    int normalTotalW = 0;
    if (normalCount > 0) {
        for (size_t i = 0; i < m_items.size(); ++i) {
            if (!m_items[i].pinned) normalTotalW += tabWidths[i];
        }
        normalTotalW += (normalCount - 1) * gap;
    }
    const int normalViewportW = std::max(0, m_scrollViewportRight - m_pinnedEndX);
    m_maxScrollOffsetPx = std::max(0, normalTotalW - normalViewportW);
    m_scrollOffsetPx = std::clamp(m_scrollOffsetPx, 0, m_maxScrollOffsetPx);

    m_layouts.reserve(m_items.size());
    int pinnedX = leftPad;
    int normalX = m_pinnedEndX - m_scrollOffsetPx;
    int maxVisibleRight = m_pinnedEndX;

    for (size_t i = 0; i < m_items.size(); ++i) {
        const bool isPinned = m_items[i].pinned;
        const int w = isPinned ? pinnedW : tabWidths[i];
        TabLayout layout{};
        if (isPinned) {
            layout.tabRect = RECT{pinnedX, topPad, pinnedX + w, clientH};
            pinnedX += w + gap;
            maxVisibleRight = std::max<int>(maxVisibleRight, layout.tabRect.right);
        } else {
            layout.tabRect = RECT{normalX, topPad, normalX + w, clientH};
            const int closeRight = layout.tabRect.right - Scale(6);
            const int closeTop = topPad + ((clientH - topPad) - closeSize) / 2;
            layout.closeRect = RECT{closeRight - closeSize, closeTop, closeRight, closeTop + closeSize};
            normalX += w + gap;
            maxVisibleRight = std::max<int>(maxVisibleRight, layout.tabRect.right);
        }
        m_layouts.push_back(layout);
    }

    if (!m_hasOverflow) {
        const int btnX = std::min(maxVisibleRight + Scale(4), m_scrollViewportRight);
        m_newTabRect = RECT{btnX, btnTop, btnX + newBtnW, btnTop + newBtnH};
    }
}

void TabStrip::EnsureActiveTabVisible() {
    if (!m_hasOverflow || m_layouts.size() != m_items.size()) {
        return;
    }
    for (size_t i = 0; i < m_items.size(); ++i) {
        if (!m_items[i].active || m_items[i].pinned) {
            continue;
        }
        const RECT& r = m_layouts[i].tabRect;
        if (r.left < m_pinnedEndX) {
            m_scrollOffsetPx = std::max<int>(0, m_scrollOffsetPx - (m_pinnedEndX - r.left));
            RecomputeLayouts();
        } else if (r.right > m_scrollViewportRight) {
            m_scrollOffsetPx = std::min<int>(m_maxScrollOffsetPx, m_scrollOffsetPx + (r.right - m_scrollViewportRight));
            RecomputeLayouts();
        }
        break;
    }
}

TabStrip::HitResult TabStrip::HitTest(POINT pt) const noexcept {
    if (PtInRect(&m_closeWinRect, pt)) {
        return {HitZone::CloseWinButton, 0};
    }
    if (PtInRect(&m_maxRect, pt)) {
        return {HitZone::MaxButton, 0};
    }
    if (PtInRect(&m_minRect, pt)) {
        return {HitZone::MinButton, 0};
    }
    if (m_hasOverflow && PtInRect(&m_tabListBtnRect, pt)) {
        return {HitZone::TabListButton, 0};
    }
    if (PtInRect(&m_newTabRect, pt)) {
        return {HitZone::NewTabButton, 0};
    }
    for (size_t i = 0; i < m_layouts.size() && i < m_items.size(); ++i) {
        RECT clipped = m_layouts[i].tabRect;
        if (m_items[i].pinned) {
            clipped.right = std::min<int>(clipped.right, m_scrollViewportRight);
            if (clipped.right <= clipped.left) {
                continue;
            }
        } else if (m_hasOverflow) {
            clipped.left = std::max<int>(clipped.left, m_pinnedEndX);
            clipped.right = std::min<int>(clipped.right, m_scrollViewportRight);
            if (clipped.right <= clipped.left) {
                continue;
            }
        }
        if (PtInRect(&clipped, pt)) {
            if (!IsRectEmpty(&m_layouts[i].closeRect) && PtInRect(&m_layouts[i].closeRect, pt)) {
                return {HitZone::CloseButton, i};
            }
            return {HitZone::Tab, i};
        }
    }
    return {HitZone::None, 0};
}

RECT TabStrip::RectForHit(const HitResult& hit) const noexcept {
    switch (hit.zone) {
    case HitZone::Tab:
    case HitZone::CloseButton:
        if (hit.index < m_layouts.size()) {
            return m_layouts[hit.index].tabRect;
        }
        return {};
    case HitZone::NewTabButton:
        return m_newTabRect;
    case HitZone::TabListButton:
        return m_tabListBtnRect;
    case HitZone::MinButton:
        return m_minRect;
    case HitZone::MaxButton:
        return m_maxRect;
    case HitZone::CloseWinButton:
        return m_closeWinRect;
    case HitZone::None:
    default:
        return {};
    }
}

void TabStrip::UpdateTooltip(const HitResult& hit) {
    if (!m_tooltipHwnd || !m_hwnd) {
        return;
    }
    std::wstring tip;
    if ((hit.zone == HitZone::Tab || hit.zone == HitZone::CloseButton) && hit.index < m_items.size()) {
        const auto& item = m_items[hit.index];
        if (!item.tooltipPath.empty() && _wcsicmp(item.tooltipPath.c_str(), item.title.c_str()) != 0) {
            tip = item.title + L"\r\n" + item.tooltipPath;
        } else {
            tip = !item.title.empty() ? item.title : item.tooltipPath;
        }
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

void TabStrip::DrawCaptionGlyph(HDC hdc, HitZone zone, const RECT& rc, COLORREF color) const {
    const int cx = (rc.left + rc.right) / 2;
    const int cy = (rc.top + rc.bottom) / 2;
    const int s = Scale(5);

    HGDIOBJ oldPen = SelectObject(hdc, GetStockObject(DC_PEN));
    HGDIOBJ oldBr = SelectObject(hdc, GetStockObject(NULL_BRUSH));
    const COLORREF prevPen = SetDCPenColor(hdc, color);

    if (zone == HitZone::MinButton) {
        MoveToEx(hdc, cx - s, cy, nullptr);
        LineTo(hdc, cx + s + 1, cy);
    } else if (zone == HitZone::MaxButton) {
        if (m_maximized) {
            const int off = Scale(2);
            Rectangle(hdc, cx - s + off, cy - s, cx + s + 1, cy + s - off + 1);
            Rectangle(hdc, cx - s, cy - s + off, cx + s - off + 1, cy + s + 1);
        } else {
            Rectangle(hdc, cx - s, cy - s, cx + s + 1, cy + s + 1);
        }
    } else if (zone == HitZone::CloseWinButton) {
        MoveToEx(hdc, cx - s, cy - s, nullptr);
        LineTo(hdc, cx + s + 1, cy + s + 1);
        MoveToEx(hdc, cx + s, cy - s, nullptr);
        LineTo(hdc, cx - s - 1, cy + s + 1);
    }

    if (prevPen != CLR_INVALID) {
        SetDCPenColor(hdc, prevPen);
    }
    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldPen);
}

void TabStrip::Paint(HDC hdc) {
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

    const COLORREF stripBg = m_windowActive ? pal.stripBgActive : pal.stripBgInactive;
    FillSolidRect(memDc, rc, stripBg);

    // Bottom hairline divider
    DrawLineSolid(memDc, 0, h - 1, w, h - 1, pal.stripBorder);

    SetBkMode(memDc, TRANSPARENT);
    const int iconSize = Scale(16);

    auto drawTab = [&](size_t i) {
        const auto& item = m_items[i];
        const auto& layout = m_layouts[i];
        const bool isTabHovered =
            (m_hover.zone == HitZone::Tab || m_hover.zone == HitZone::CloseButton) &&
            m_hover.index == i;
        const bool isFileDrop = (m_fileDropTabIndex == static_cast<int>(i));

        COLORREF fillColor = stripBg;
        if (isFileDrop) {
            fillColor = pal.accentFill;
        } else if (item.active) {
            fillColor = pal.tabActiveBg;
        } else if (isTabHovered) {
            fillColor = pal.tabHoverBg;
        }

        FillSolidRect(memDc, layout.tabRect, fillColor);

        if (item.hasColor) {
            RECT colorBar{layout.tabRect.left + 1, layout.tabRect.top, layout.tabRect.right - 1, layout.tabRect.top + Scale(3)};
            FillSolidRect(memDc, colorBar, item.color);
        }

        if (isFileDrop) {
            const int bw = std::max(1, Scale(2));
            FillSolidRect(memDc, {layout.tabRect.left, layout.tabRect.top, layout.tabRect.right, layout.tabRect.top + bw}, pal.dropTargetHighlight);
            FillSolidRect(memDc, {layout.tabRect.left, layout.tabRect.bottom - bw, layout.tabRect.right, layout.tabRect.bottom}, pal.dropTargetHighlight);
            FillSolidRect(memDc, {layout.tabRect.left, layout.tabRect.top, layout.tabRect.left + bw, layout.tabRect.bottom}, pal.dropTargetHighlight);
            FillSolidRect(memDc, {layout.tabRect.right - bw, layout.tabRect.top, layout.tabRect.right, layout.tabRect.bottom}, pal.dropTargetHighlight);
        } else if (item.active) {
            HGDIOBJ prevPen = SelectObject(memDc, GetStockObject(DC_PEN));
            const COLORREF prevColor = SetDCPenColor(memDc, pal.stripBorder);
            MoveToEx(memDc, layout.tabRect.left, layout.tabRect.bottom - 1, nullptr);
            LineTo(memDc, layout.tabRect.left, layout.tabRect.top);
            LineTo(memDc, layout.tabRect.right - 1, layout.tabRect.top);
            LineTo(memDc, layout.tabRect.right - 1, layout.tabRect.bottom);
            if (prevColor != CLR_INVALID) SetDCPenColor(memDc, prevColor);
            SelectObject(memDc, prevPen);
        } else {
            DrawLineSolid(memDc, layout.tabRect.right, layout.tabRect.top + Scale(4),
                          layout.tabRect.right, layout.tabRect.bottom - Scale(5), pal.tabSep);
        }

        if (item.pinned) {
            if (item.icon) {
                const int iconX = layout.tabRect.left + ((layout.tabRect.right - layout.tabRect.left) - iconSize) / 2;
                const int iconY = layout.tabRect.top + ((layout.tabRect.bottom - layout.tabRect.top) - iconSize) / 2;
                DrawIconEx(memDc, iconX, iconY, item.icon, iconSize, iconSize, 0, nullptr, DI_NORMAL);
            } else if (!item.title.empty()) {
                RECT chRc = layout.tabRect;
                SetTextColor(memDc, item.active ? pal.tabTextActive : pal.tabTextInactive);
                DrawTextW(memDc, item.title.data(), 1, &chRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }
        } else {
            int textLeft = layout.tabRect.left + Scale(8);
            if (m_showTabIcons) {
                if (item.icon) {
                    const int iconTop = layout.tabRect.top + ((layout.tabRect.bottom - layout.tabRect.top) - iconSize) / 2;
                    DrawIconEx(memDc, textLeft, iconTop, item.icon, iconSize, iconSize, 0, nullptr, DI_NORMAL);
                }
                textLeft += iconSize + Scale(6);
            }

            RECT textRect{
                textLeft,
                layout.tabRect.top,
                layout.closeRect.left - Scale(4),
                layout.tabRect.bottom};
            SetTextColor(memDc, item.active ? pal.tabTextActive : pal.tabTextInactive);
            DrawTextW(
                memDc,
                item.title.c_str(),
                static_cast<int>(item.title.size()),
                &textRect,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

            const bool isCloseHover = m_hover.zone == HitZone::CloseButton && m_hover.index == i;
            if (isCloseHover) {
                FillSolidRect(memDc, layout.closeRect, pal.closeHoverBg);
            }
            RECT closeRc = layout.closeRect;
            SetTextColor(memDc, isCloseHover ? pal.closeIconHover : pal.closeIcon);
            DrawTextW(memDc, L"\u00D7", 1, &closeRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
    };

    // Draw pinned tabs first, clipped so they never overlap '+'/'v'/caption buttons
    {
        const int savedPinDc = SaveDC(memDc);
        IntersectClipRect(memDc, 0, 0, m_scrollViewportRight, h);
        for (size_t i = 0; i < m_layouts.size() && i < m_items.size(); ++i) {
            if (m_items[i].pinned && m_layouts[i].tabRect.left < m_scrollViewportRight) {
                drawTab(i);
            }
        }
        RestoreDC(memDc, savedPinDc);
    }

    // Draw scrollable normal tabs inside viewport clip
    if (m_hasOverflow) {
        const int savedDc = SaveDC(memDc);
        IntersectClipRect(memDc, m_pinnedEndX, 0, m_scrollViewportRight, h);
        for (size_t i = 0; i < m_layouts.size() && i < m_items.size(); ++i) {
            if (!m_items[i].pinned &&
                m_layouts[i].tabRect.right > m_pinnedEndX &&
                m_layouts[i].tabRect.left < m_scrollViewportRight) {
                drawTab(i);
            }
        }
        RestoreDC(memDc, savedDc);
    } else {
        for (size_t i = 0; i < m_layouts.size() && i < m_items.size(); ++i) {
            if (!m_items[i].pinned) {
                drawTab(i);
            }
        }
    }

    // '+' New Tab button
    if (m_hover.zone == HitZone::NewTabButton) {
        FillSolidRect(memDc, m_newTabRect, pal.captionHoverBg);
    }
    RECT plusRc = m_newTabRect;
    SetTextColor(memDc, pal.tabTextInactive);
    DrawTextW(memDc, L"+", 1, &plusRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    // 'v' Tab List overflow button
    if (m_hasOverflow) {
        if (m_hover.zone == HitZone::TabListButton) {
            FillSolidRect(memDc, m_tabListBtnRect, pal.captionHoverBg);
        }
        if (m_iconFont) {
            SelectObject(memDc, m_iconFont.get());
        }
        RECT listRc = m_tabListBtnRect;
        SetTextColor(memDc, pal.tabTextInactive);
        DrawTextW(memDc, L"\uE70D", 1, &listRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        if (m_font) {
            SelectObject(memDc, m_font.get());
        }
    }

    // Caption buttons (Minimize, Maximize/Restore, Close)
    const COLORREF capGlyphColor = m_windowActive ? pal.captionGlyph : pal.captionGlyphInactive;
    auto paintCapBtn = [&](HitZone zone, const RECT& r, bool isClose) {
        const bool hov = (m_hover.zone == zone) || (zone == HitZone::MaxButton && m_externalMaxHover);
        if (hov) {
            FillSolidRect(memDc, r, isClose ? pal.captionCloseHoverBg : pal.captionHoverBg);
        }
        DrawCaptionGlyph(memDc, zone, r, (hov && isClose) ? RGB(255, 255, 255) : capGlyphColor);
    };
    paintCapBtn(HitZone::MinButton, m_minRect, false);
    paintCapBtn(HitZone::MaxButton, m_maxRect, false);
    paintCapBtn(HitZone::CloseWinButton, m_closeWinRect, true);

    m_backBuffer.End(hdc, 0, 0, w, h);

    if (oldFont) {
        SelectObject(memDc, oldFont);
    }
}

void TabStrip::UpdateFileDropTarget(POINT /*screenPt*/, int targetTabIndex) {
    if (m_fileDropTabIndex == targetTabIndex) {
        return;
    }
    m_fileDropTabIndex = targetTabIndex;
    if (m_hwnd && IsWindow(m_hwnd)) {
        KillTimer(m_hwnd, kDragSwitchTimerId);
        if (targetTabIndex >= 0 && static_cast<size_t>(targetTabIndex) < m_items.size() &&
            !m_items[static_cast<size_t>(targetTabIndex)].active) {
            SetTimer(m_hwnd, kDragSwitchTimerId, kDragSwitchDelayMs, nullptr);
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void TabStrip::ClearFileDropTarget() {
    if (m_hwnd && IsWindow(m_hwnd)) {
        KillTimer(m_hwnd, kDragSwitchTimerId);
    }
    if (m_fileDropTabIndex != -1) {
        m_fileDropTabIndex = -1;
        if (m_hwnd && IsWindow(m_hwnd)) {
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
    }
}

LRESULT TabStrip::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;

    case WM_DESTROY:
        if (m_dropTarget) {
            m_dropTarget->Detach();
        }
        KillTimer(m_hwnd, kDragSwitchTimerId);
        RevokeDragDrop(m_hwnd);
        m_backBuffer.Reset();
        if (m_tooltipHwnd && IsWindow(m_tooltipHwnd)) {
            DestroyWindow(m_tooltipHwnd);
            m_tooltipHwnd = nullptr;
        }
        return 0;

    case WM_TIMER:
        if (wParam == kDragSwitchTimerId) {
            KillTimer(m_hwnd, kDragSwitchTimerId);
            if (m_fileDropTabIndex >= 0 &&
                static_cast<size_t>(m_fileDropTabIndex) < m_items.size() &&
                !m_items[static_cast<size_t>(m_fileDropTabIndex)].active &&
                m_callbacks.onSelectTab) {
                m_callbacks.onSelectTab(static_cast<size_t>(m_fileDropTabIndex));
            }
            return 0;
        }
        break;

    case WM_NCHITTEST: {
        POINT screenPt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        POINT pt = screenPt;
        ScreenToClient(m_hwnd, &pt);
        if (!m_maximized && pt.y < Scale(4)) {
            return HTTRANSPARENT;
        }
        const HitResult hit = HitTest(pt);
        // Let MainWindow return HTMAXBUTTON for Win11 Snap Layouts!
        if (hit.zone == HitZone::None || hit.zone == HitZone::MaxButton) {
            return HTTRANSPARENT;
        }
        return HTCLIENT;
    }

    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(m_hwnd, &ps);
        Paint(hdc);
        EndPaint(m_hwnd, &ps);
        return 0;
    }

    case WM_MOUSEWHEEL: {
        if (m_hasOverflow && m_maxScrollOffsetPx > 0) {
            const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            const int step = MulDiv(-delta, Scale(60), WHEEL_DELTA);
            const int next = std::clamp(m_scrollOffsetPx + step, 0, m_maxScrollOffsetPx);
            if (next != m_scrollOffsetPx) {
                m_scrollOffsetPx = next;
                RecomputeLayouts();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            return 0;
        }
        break;
    }

    case WM_MOUSEMOVE: {
        if (!m_trackingMouse) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
            TrackMouseEvent(&tme);
            m_trackingMouse = true;
        }
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};

        if (m_mouseDownOnTab && (wParam & MK_LBUTTON)) {
            if (!m_draggingTab) {
                const int dragThresh = std::max(4, GetSystemMetrics(SM_CXDRAG));
                if (std::abs(pt.x - m_dragStartPt.x) >= dragThresh ||
                    std::abs(pt.y - m_dragStartPt.y) >= dragThresh) {
                    m_draggingTab = true;
                    SetCapture(m_hwnd);
                }
            }
            if (m_draggingTab && m_dragTabIndex < m_layouts.size()) {
                RECT stripRc{};
                GetClientRect(m_hwnd, &stripRc);
                if (pt.y >= -Scale(12) && pt.y <= stripRc.bottom + Scale(12)) {
                    for (size_t i = 0; i < m_layouts.size(); ++i) {
                        if (i == m_dragTabIndex) continue;
                        const RECT& r = m_layouts[i].tabRect;
                        const int dragW = m_layouts[m_dragTabIndex].tabRect.right - m_layouts[m_dragTabIndex].tabRect.left;
                        const int targetW = r.right - r.left;
                        const int halfMin = std::max(1, std::min(dragW, targetW) / 2);
                        const bool moveRight = (i > m_dragTabIndex && pt.x > r.right - halfMin);
                        const bool moveLeft = (i < m_dragTabIndex && pt.x < r.left + halfMin);
                        if ((moveRight || moveLeft) && m_items[i].pinned == m_items[m_dragTabIndex].pinned) {
                            const size_t from = m_dragTabIndex;
                            m_dragTabIndex = i;
                            if (m_callbacks.onReorderTab) {
                                m_callbacks.onReorderTab(from, i);
                            }
                            break;
                        }
                    }
                }
                if (m_callbacks.onTabDragMove) {
                    POINT screenPt = pt;
                    ClientToScreen(m_hwnd, &screenPt);
                    m_callbacks.onTabDragMove(m_dragTabIndex, screenPt);
                }
                return 0;
            }
        }

        HitResult hit = HitTest(pt);
        if (hit.zone != m_hover.zone || hit.index != m_hover.index) {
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
        UpdateTooltip(HitResult{});
        if (m_hover.zone != HitZone::None) {
            const RECT oldRc = RectForHit(m_hover);
            m_hover = {};
            if (!IsRectEmpty(&oldRc)) {
                InvalidateRect(m_hwnd, &oldRc, FALSE);
            }
        }
        return 0;

    case WM_LBUTTONDOWN: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        HitResult hit = HitTest(pt);
        if (hit.zone == HitZone::Tab) {
            m_pressedButton = {};
            m_mouseDownOnTab = true;
            m_draggingTab = false;
            m_dragTabIndex = hit.index;
            m_dragStartPt = pt;
            if (m_callbacks.onSelectTab) {
                m_callbacks.onSelectTab(hit.index);
            }
        } else if (hit.zone == HitZone::CloseButton ||
                   hit.zone == HitZone::NewTabButton ||
                   hit.zone == HitZone::TabListButton ||
                   hit.zone == HitZone::MinButton ||
                   hit.zone == HitZone::MaxButton ||
                   hit.zone == HitZone::CloseWinButton) {
            m_pressedButton = hit;
            SetCapture(m_hwnd);
        }
        return 0;
    }

    case WM_LBUTTONUP: {
        if (m_pressedButton.zone != HitZone::None) {
            const HitResult pressed = m_pressedButton;
            m_pressedButton = {};
            ReleaseCapture();
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            const HitResult hit = HitTest(pt);
            if (hit.zone == pressed.zone && hit.index == pressed.index) {
                if (pressed.zone == HitZone::CloseButton && m_callbacks.onCloseTab) {
                    m_callbacks.onCloseTab(pressed.index);
                } else if (pressed.zone == HitZone::NewTabButton && m_callbacks.onNewTab) {
                    m_callbacks.onNewTab();
                } else if (pressed.zone == HitZone::TabListButton && m_callbacks.onShowTabListMenu) {
                    POINT screenPt{m_tabListBtnRect.right, m_tabListBtnRect.bottom + 2};
                    ClientToScreen(m_hwnd, &screenPt);
                    m_callbacks.onShowTabListMenu(screenPt);
                } else if (pressed.zone == HitZone::MinButton && m_callbacks.onMinimize) {
                    m_callbacks.onMinimize();
                } else if (pressed.zone == HitZone::MaxButton && m_callbacks.onMaximizeRestore) {
                    m_callbacks.onMaximizeRestore();
                } else if (pressed.zone == HitZone::CloseWinButton && m_callbacks.onCloseWindow) {
                    m_callbacks.onCloseWindow();
                }
            }
            return 0;
        }
        const bool wasDragging = m_draggingTab;
        const size_t draggedIdx = m_dragTabIndex;
        m_mouseDownOnTab = false;
        m_draggingTab = false;
        if (wasDragging) {
            ReleaseCapture();
            if (m_callbacks.onTabDragEnd) {
                POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                ClientToScreen(m_hwnd, &pt);
                m_callbacks.onTabDragEnd(draggedIdx, pt);
            }
        }
        return 0;
    }

    case WM_CAPTURECHANGED:
        if (m_draggingTab && m_callbacks.onTabDragCancel) {
            m_callbacks.onTabDragCancel();
        }
        m_pressedButton = {};
        m_mouseDownOnTab = false;
        m_draggingTab = false;
        return 0;

    case WM_MBUTTONDOWN: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        HitResult hit = HitTest(pt);
        if ((hit.zone == HitZone::Tab || hit.zone == HitZone::CloseButton) && m_callbacks.onCloseTab) {
            m_callbacks.onCloseTab(hit.index);
        }
        return 0;
    }

    case WM_RBUTTONUP: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        HitResult hit = HitTest(pt);
        if ((hit.zone == HitZone::Tab || hit.zone == HitZone::CloseButton) && m_callbacks.onTabContextMenu) {
            POINT screenPt = pt;
            ClientToScreen(m_hwnd, &screenPt);
            m_callbacks.onTabContextMenu(hit.index, screenPt);
        }
        return 0;
    }

    case WM_LBUTTONDBLCLK: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        HitResult hit = HitTest(pt);
        if (hit.zone == HitZone::None && m_callbacks.onNewTab) {
            m_callbacks.onNewTab();
        }
        return 0;
    }

    default:
        break;
    }
    return DefWindowProcW(m_hwnd, msg, wParam, lParam);
}

}  // namespace etab
