#include "ui/AddressAutocomplete.h"

#include "search/PinyinIndex.h"

#include <windowsx.h>

#include <algorithm>
#include <cwctype>
#include <unordered_set>

namespace etab {
namespace {

constexpr wchar_t kAddressAutocompleteClassName[] = L"EtabAddressAutocomplete";
constexpr int kMaxVisibleRows = 8;
constexpr int kMaxCachedDirEntries = 500;
constexpr size_t kMaxReturnedSuggestions = 50;
constexpr ULONGLONG kDirCacheTtlMs = 5000;
constexpr wchar_t kGlyphFolder[] = L"\uE8B7";
constexpr wchar_t kGlyphDrive[] = L"\uEDA2";

bool StartsWithInsensitive(std::wstring_view text, std::wstring_view prefix) noexcept {
    if (text.size() < prefix.size()) {
        return false;
    }
    for (size_t i = 0; i < prefix.size(); ++i) {
        if (std::towlower(text[i]) != std::towlower(prefix[i])) {
            return false;
        }
    }
    return true;
}

std::wstring ToLowerStr(std::wstring_view sv) {
    std::wstring out(sv);
    for (wchar_t& ch : out) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    return out;
}

std::wstring ExpandAndNormalizeParentDir(std::wstring_view typedPrefix) {
    if (typedPrefix.empty()) {
        return {};
    }
    std::wstring raw(typedPrefix);
    DWORD needed = ExpandEnvironmentStringsW(raw.c_str(), nullptr, 0);
    std::wstring expanded;
    if (needed > 0) {
        expanded.resize(needed);
        DWORD written = ExpandEnvironmentStringsW(raw.c_str(), expanded.data(), needed);
        if (written > 0 && written <= needed) {
            expanded.resize(written - 1);
        } else {
            expanded = std::move(raw);
        }
    } else {
        expanded = std::move(raw);
    }

    for (wchar_t& ch : expanded) {
        if (ch == L'/') {
            ch = L'\\';
        }
    }

    const bool isUnc = expanded.size() >= 2 && expanded[0] == L'\\' && expanded[1] == L'\\';
    std::wstring normalized;
    normalized.reserve(expanded.size() + 2);
    size_t i = 0;
    if (isUnc) {
        normalized.append(L"\\\\");
        i = 2;
        while (i < expanded.size() && expanded[i] == L'\\') {
            ++i;
        }
    }
    bool prevSlash = isUnc;
    for (; i < expanded.size(); ++i) {
        const wchar_t ch = expanded[i];
        if (ch == L'\\') {
            if (!prevSlash) {
                normalized.push_back(L'\\');
                prevSlash = true;
            }
        } else {
            normalized.push_back(ch);
            prevSlash = false;
        }
    }
    if (!normalized.empty() && normalized.back() != L'\\') {
        normalized.push_back(L'\\');
    }
    return normalized;
}

bool IsSafeDirectoryForEnum(const std::wstring& fsParent) noexcept {
    if (fsParent.empty()) {
        return false;
    }
    if (fsParent.size() >= 2 && fsParent[0] == L'\\' && fsParent[1] == L'\\') {
        const size_t s1 = fsParent.find(L'\\', 2);
        if (s1 == std::wstring::npos || s1 <= 2) {
            return false;
        }
        const size_t s2 = fsParent.find(L'\\', s1 + 1);
        if (s2 == std::wstring::npos || s2 <= s1 + 1) {
            return false;
        }
        return true;
    }
    return fsParent.size() >= 3 && std::iswalpha(fsParent[0]) && fsParent[1] == L':' && fsParent[2] == L'\\';
}

bool DriveExists(wchar_t driveLetter) noexcept {
    const wchar_t upper = static_cast<wchar_t>(std::towupper(driveLetter));
    if (upper < L'A' || upper > L'Z') {
        return false;
    }
    const DWORD mask = GetLogicalDrives();
    return (mask & (1u << static_cast<unsigned>(upper - L'A'))) != 0;
}

int MeasureTextWidth(HDC hdc, HFONT font, std::wstring_view text) noexcept {
    if (!hdc || text.empty()) {
        return 0;
    }
    HGDIOBJ oldFont = font ? SelectObject(hdc, font) : nullptr;
    RECT rc{};
    DrawTextW(hdc, text.data(), static_cast<int>(text.size()), &rc, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
    if (oldFont) {
        SelectObject(hdc, oldFont);
    }
    return rc.right - rc.left;
}

}  // namespace

AddressAutocompletePopup::~AddressAutocompletePopup() {
    m_backBuffer.Reset();
    if (m_hwnd && IsWindow(m_hwnd)) {
        DestroyWindow(m_hwnd);
    }
    m_hwnd = nullptr;
}

wchar_t AddressAutocompletePopup::PreferredSlashForText(std::wstring_view text) noexcept {
    const size_t pos = text.find_last_of(L"\\/");
    if (pos != std::wstring_view::npos && text[pos] == L'/') {
        return L'/';
    }
    return L'\\';
}

int AddressAutocompletePopup::Scale(int dip) const noexcept {
    return MulDiv(dip, static_cast<int>(m_dpi), 96);
}

void AddressAutocompletePopup::EnsureClassRegistered(HINSTANCE hInst) {
    static bool s_registered = false;
    if (s_registered) {
        return;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DROPSHADOW;
    wc.lpfnWndProc = &AddressAutocompletePopup::WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kAddressAutocompleteClassName;
    if (RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
        s_registered = true;
    }
}

LRESULT CALLBACK AddressAutocompletePopup::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        auto* self = static_cast<AddressAutocompletePopup*>(cs->lpCreateParams);
        self->m_hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }

    auto* self = reinterpret_cast<AddressAutocompletePopup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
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

void AddressAutocompletePopup::RebuildFonts() {
    LOGFONTW lf{};
    lf.lfHeight = -MulDiv(9, static_cast<int>(m_dpi), 72);
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(lf.lfFaceName, L"Segoe UI");
    m_font.reset(CreateFontIndirectW(&lf));

    lf.lfWeight = FW_SEMIBOLD;
    m_boldFont.reset(CreateFontIndirectW(&lf));

    LOGFONTW iconLf{};
    iconLf.lfHeight = -MulDiv(10, static_cast<int>(m_dpi), 72);
    iconLf.lfWeight = FW_NORMAL;
    iconLf.lfCharSet = DEFAULT_CHARSET;
    iconLf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(iconLf.lfFaceName, L"Segoe MDL2 Assets");
    m_iconFont.reset(CreateFontIndirectW(&iconLf));
}

const std::vector<AddressAutocompletePopup::CachedDirEntry>&
AddressAutocompletePopup::GetDirectoryEntries(const std::wstring& fsParent) {
    const std::wstring dirKey = ToLowerStr(fsParent);
    const ULONGLONG now = GetTickCount64();
    if (dirKey == m_cachedDirKey && (now - m_cachedDirTick) <= kDirCacheTtlMs) {
        return m_cachedEntries;
    }

    m_cachedDirKey = dirKey;
    m_cachedDirTick = now;
    m_cachedDirTruncated = false;
    m_cachedEntries.clear();

    const std::wstring pattern = fsParent + L"*";
    WIN32_FIND_DATAW ffd{};
    HANDLE hFind = FindFirstFileExW(
        pattern.c_str(),
        FindExInfoBasic,
        &ffd,
        FindExSearchLimitToDirectories,
        nullptr,
        FIND_FIRST_EX_LARGE_FETCH);
    if (hFind == INVALID_HANDLE_VALUE) {
        return m_cachedEntries;
    }

    do {
        if ((ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            continue;
        }
        if (wcscmp(ffd.cFileName, L".") == 0 || wcscmp(ffd.cFileName, L"..") == 0) {
            continue;
        }
        if (static_cast<int>(m_cachedEntries.size()) >= kMaxCachedDirEntries) {
            m_cachedDirTruncated = true;
            break;
        }
        CachedDirEntry entry;
        entry.name = ffd.cFileName;
        entry.nameLower = ToLowerStr(entry.name);
        bool hasNonAscii = false;
        for (wchar_t ch : entry.name) {
            if (ch >= 0x80) {
                hasNonAscii = true;
                break;
            }
        }
        if (hasNonAscii) {
            entry.namePinyinInitials = BuildPinyinInitials(entry.name);
        }
        entry.hidden = (ffd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) != 0;
        m_cachedEntries.push_back(std::move(entry));
    } while (FindNextFileW(hFind, &ffd));

    FindClose(hFind);
    return m_cachedEntries;
}

std::vector<AddressSuggestion> AddressAutocompletePopup::QuerySuggestions(std::wstring_view input) {
    std::vector<AddressSuggestion> out;
    if (input.empty()) {
        return out;
    }

    if (input.rfind(L"::", 0) == 0 ||
        StartsWithInsensitive(input, L"shell:") ||
        input.find(L"://") != std::wstring_view::npos) {
        return out;
    }

    // Single ASCII drive letter -> suggest "D:\" in dropdown without inline auto-append
    // so command aliases like "cmd" or "wt" keep typing naturally.
    if (input.size() == 1 && ((input[0] >= L'a' && input[0] <= L'z') || (input[0] >= L'A' && input[0] <= L'Z'))) {
        if (DriveExists(input[0])) {
            const wchar_t upper = static_cast<wchar_t>(std::towupper(input[0]));
            std::wstring root;
            root.push_back(upper);
            root.append(L":\\");
            out.push_back(AddressSuggestion{
                .displayText = root,
                .navigatePath = root,
                .parentPrefixLen = 0,
                .matchOffset = 0,
                .matchLength = 1,
                .isPrefixMatch = false,
                .isDrive = true,
            });
        }
        return out;
    }

    // 2-char drive colon (e.g. "D:" or "d:") -> suggest root with inline preview.
    if (input.size() == 2 &&
        ((input[0] >= L'a' && input[0] <= L'z') || (input[0] >= L'A' && input[0] <= L'Z')) &&
        input[1] == L':') {
        if (DriveExists(input[0])) {
            const wchar_t upper = static_cast<wchar_t>(std::towupper(input[0]));
            std::wstring display(input);
            display.push_back(L'\\');
            std::wstring nav;
            nav.push_back(upper);
            nav.append(L":\\");
            out.push_back(AddressSuggestion{
                .displayText = std::move(display),
                .navigatePath = std::move(nav),
                .parentPrefixLen = 0,
                .matchOffset = 0,
                .matchLength = 2,
                .isPrefixMatch = true,
                .isDrive = true,
            });
        }
        return out;
    }

    const size_t lastSlash = input.find_last_of(L"\\/");
    if (lastSlash == std::wstring_view::npos) {
        return out;
    }

    const std::wstring_view typedPrefix = input.substr(0, lastSlash + 1);
    const std::wstring_view queryLeaf = input.substr(lastSlash + 1);
    const std::wstring fsParent = ExpandAndNormalizeParentDir(typedPrefix);
    if (!IsSafeDirectoryForEnum(fsParent)) {
        return out;
    }

    const auto& entries = GetDirectoryEntries(fsParent);
    if (entries.empty()) {
        return out;
    }

    struct RankedMatch {
        std::wstring name;
        bool hidden = false;
        int matchTier = 0;  // 0 = direct prefix, 1 = direct substring, 2 = Pinyin initials
        size_t matchOffset = 0;
    };

    std::vector<RankedMatch> matches;
    matches.reserve(std::min<size_t>(entries.size(), kMaxReturnedSuggestions));
    std::unordered_set<std::wstring> seenLower;

    const std::wstring leafLower = ToLowerStr(queryLeaf);
    for (const auto& entry : entries) {
        if (leafLower.empty()) {
            matches.push_back(RankedMatch{entry.name, entry.hidden, 0, 0});
            seenLower.insert(entry.nameLower);
        } else if (entry.nameLower.rfind(leafLower, 0) == 0) {
            matches.push_back(RankedMatch{entry.name, entry.hidden, 0, 0});
            seenLower.insert(entry.nameLower);
        } else if (const size_t pos = entry.nameLower.find(leafLower); pos != std::wstring::npos) {
            matches.push_back(RankedMatch{entry.name, entry.hidden, 1, pos});
            seenLower.insert(entry.nameLower);
        } else if (!entry.namePinyinInitials.empty()) {
            if (entry.namePinyinInitials.rfind(leafLower, 0) == 0) {
                matches.push_back(RankedMatch{entry.name, entry.hidden, 2, 0});
                seenLower.insert(entry.nameLower);
            } else if (const size_t pyPos = entry.namePinyinInitials.find(leafLower); pyPos != std::wstring::npos) {
                matches.push_back(RankedMatch{entry.name, entry.hidden, 2, pyPos});
                seenLower.insert(entry.nameLower);
            }
        }
    }

    // If the directory cache hit its entry cap, run a targeted prefix scan so
    // folders past index kMaxCachedDirEntries (e.g. node_modules\zod) are found.
    if (m_cachedDirTruncated && !leafLower.empty()) {
        const std::wstring prefixPattern = fsParent + std::wstring(queryLeaf) + L"*";
        WIN32_FIND_DATAW ffd{};
        HANDLE hFind = FindFirstFileExW(
            prefixPattern.c_str(),
            FindExInfoBasic,
            &ffd,
            FindExSearchLimitToDirectories,
            nullptr,
            FIND_FIRST_EX_LARGE_FETCH);
        if (hFind != INVALID_HANDLE_VALUE) {
            size_t added = 0;
            do {
                if ((ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
                    continue;
                }
                if (wcscmp(ffd.cFileName, L".") == 0 || wcscmp(ffd.cFileName, L"..") == 0) {
                    continue;
                }
                std::wstring extraName(ffd.cFileName);
                std::wstring extraLower = ToLowerStr(extraName);
                if (extraLower.rfind(leafLower, 0) != 0) {
                    continue;
                }
                if (!seenLower.insert(std::move(extraLower)).second) {
                    continue;
                }
                const bool extraHidden = (ffd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) != 0;
                matches.push_back(RankedMatch{std::move(extraName), extraHidden, 0, 0});
                ++added;
                if (added >= kMaxReturnedSuggestions) {
                    break;
                }
            } while (FindNextFileW(hFind, &ffd));
            FindClose(hFind);
        }
    }

    std::sort(matches.begin(), matches.end(), [](const RankedMatch& a, const RankedMatch& b) {
        if (a.matchTier != b.matchTier) {
            return a.matchTier < b.matchTier;
        }
        if (a.hidden != b.hidden) {
            return !a.hidden && b.hidden;
        }
        return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0;
    });

    const size_t count = std::min(matches.size(), kMaxReturnedSuggestions);
    out.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        const RankedMatch& m = matches[i];
        std::wstring display;
        display.reserve(typedPrefix.size() + m.name.size());
        display.append(typedPrefix);
        display.append(m.name);

        std::wstring nav = fsParent + m.name;
        const bool isDirectPrefix = !leafLower.empty() && (m.matchTier == 0);
        out.push_back(AddressSuggestion{
            .displayText = std::move(display),
            .navigatePath = std::move(nav),
            .parentPrefixLen = typedPrefix.size(),
            .matchOffset = m.matchOffset,
            .matchLength = queryLeaf.size(),
            .isPrefixMatch = isDirectPrefix,
            .isDrive = false,
        });
    }
    return out;
}

void AddressAutocompletePopup::UpdateGeometry() {
    m_rowHeight = Scale(26);
    const int padY = Scale(4);
    const int anchorW = static_cast<int>(m_anchorScreenRect.right - m_anchorScreenRect.left);
    m_width = std::max(Scale(220), anchorW);
    const int visibleRows = std::clamp(static_cast<int>(m_items.size()), 1, kMaxVisibleRows);
    m_height = padY * 2 + visibleRows * m_rowHeight;

    const int maxScroll = std::max(0, static_cast<int>(m_items.size()) - kMaxVisibleRows);
    m_scrollOffset = std::clamp(m_scrollOffset, 0, maxScroll);

    HMONITOR mon = MonitorFromRect(&m_anchorScreenRect, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    RECT work{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    if (GetMonitorInfoW(mon, &mi)) {
        work = mi.rcWork;
    }

    int x = m_anchorScreenRect.left;
    if (x + m_width > work.right) {
        x = work.right - m_width;
    }
    if (x < work.left) {
        x = work.left;
    }

    int y = m_anchorScreenRect.bottom + 1;
    if (y + m_height > work.bottom) {
        const int aboveY = m_anchorScreenRect.top - m_height - 1;
        if (aboveY >= work.top) {
            y = aboveY;
        } else {
            y = std::max<int>(work.top, work.bottom - m_height);
        }
    }

    if (m_hwnd && IsWindow(m_hwnd)) {
        SetWindowPos(
            m_hwnd,
            HWND_TOPMOST,
            x,
            y,
            m_width,
            m_height,
            SWP_NOACTIVATE);
    }
}

void AddressAutocompletePopup::Show(HWND ownerHwnd,
                                    const RECT& anchorScreenRect,
                                    UINT dpi,
                                    std::vector<AddressSuggestion> items,
                                    int selectedIndex,
                                    std::function<void(const AddressSuggestion&)> onCommit) {
    if (items.empty()) {
        Hide();
        return;
    }

    m_ownerHwnd = ownerHwnd;
    m_anchorScreenRect = anchorScreenRect;
    m_onCommit = std::move(onCommit);
    m_items = std::move(items);
    m_hoverIndex = -1;
    m_scrollOffset = 0;

    if (selectedIndex >= 0 && selectedIndex < static_cast<int>(m_items.size())) {
        m_selectedIndex = selectedIndex;
    } else {
        m_selectedIndex = -1;
    }

    const UINT effectiveDpi = dpi ? dpi : 96;
    if (m_dpi != effectiveDpi || !m_font) {
        m_dpi = effectiveDpi;
        RebuildFonts();
    }

    const HINSTANCE hInst = GetModuleHandleW(nullptr);
    EnsureClassRegistered(hInst);

    HWND rootOwner = ownerHwnd ? GetAncestor(ownerHwnd, GA_ROOT) : nullptr;
    if (!rootOwner) {
        rootOwner = ownerHwnd;
    }

    if (!m_hwnd || !IsWindow(m_hwnd)) {
        m_hwnd = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
            kAddressAutocompleteClassName,
            L"",
            WS_POPUP | WS_CLIPSIBLINGS,
            0,
            0,
            240,
            40,
            rootOwner,
            nullptr,
            hInst,
            this);
        if (!m_hwnd) {
            return;
        }
    }

    EnsureVisible(m_selectedIndex);
    UpdateGeometry();
    ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void AddressAutocompletePopup::Reposition(const RECT& anchorScreenRect, UINT dpi) {
    m_anchorScreenRect = anchorScreenRect;
    const UINT effectiveDpi = dpi ? dpi : 96;
    if (m_dpi != effectiveDpi) {
        m_dpi = effectiveDpi;
        RebuildFonts();
        m_backBuffer.Reset();
    }
    if (IsOpen()) {
        UpdateGeometry();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void AddressAutocompletePopup::Hide() {
    m_trackingMouse = false;
    m_hoverIndex = -1;
    m_selectedIndex = -1;
    m_scrollOffset = 0;
    m_wheelRemainder = 0;
    if (m_hwnd && IsWindow(m_hwnd) && IsWindowVisible(m_hwnd)) {
        ShowWindow(m_hwnd, SW_HIDE);
    }
    m_backBuffer.Reset();
    std::vector<AddressSuggestion>{}.swap(m_items);
}

void AddressAutocompletePopup::ClearCache() {
    m_cachedDirKey.clear();
    std::wstring{}.swap(m_cachedDirKey);
    m_cachedDirTick = 0;
    m_cachedDirTruncated = false;
    std::vector<CachedDirEntry>{}.swap(m_cachedEntries);
}

void AddressAutocompletePopup::ReleaseMemory() {
    Hide();
    ClearCache();
}

void AddressAutocompletePopup::EnsureVisible(int idx) {
    if (idx < 0 || idx >= static_cast<int>(m_items.size())) {
        return;
    }
    if (idx < m_scrollOffset) {
        m_scrollOffset = idx;
    } else if (idx >= m_scrollOffset + kMaxVisibleRows) {
        m_scrollOffset = idx - kMaxVisibleRows + 1;
    }
    const int maxScroll = std::max(0, static_cast<int>(m_items.size()) - kMaxVisibleRows);
    m_scrollOffset = std::clamp(m_scrollOffset, 0, maxScroll);
}

void AddressAutocompletePopup::SetSelectedIndex(int idx) {
    const int prevIdx = m_selectedIndex;
    const int prevScroll = m_scrollOffset;
    if (idx < 0 || idx >= static_cast<int>(m_items.size())) {
        m_selectedIndex = -1;
    } else {
        m_selectedIndex = idx;
        EnsureVisible(m_selectedIndex);
    }
    if (prevIdx != m_selectedIndex && m_hwnd && IsWindow(m_hwnd) && IsWindowVisible(m_hwnd)) {
        if (m_scrollOffset != prevScroll) {
            InvalidateRect(m_hwnd, nullptr, FALSE);
        } else {
            auto invRow = [this](int itemIdx) {
                const int vis = itemIdx - m_scrollOffset;
                if (vis >= 0 && vis < kMaxVisibleRows) {
                    const RECT r = RowRect(vis);
                    InvalidateRect(m_hwnd, &r, FALSE);
                }
            };
            invRow(prevIdx);
            invRow(m_selectedIndex);
        }
    }
}

bool AddressAutocompletePopup::IsOpen() const noexcept {
    return m_hwnd && IsWindow(m_hwnd) && IsWindowVisible(m_hwnd);
}

RECT AddressAutocompletePopup::RowRect(int visibleRow) const noexcept {
    const int padX = Scale(4);
    const int padY = Scale(4);
    const int top = padY + visibleRow * m_rowHeight;
    return RECT{padX, top, std::max<int>(padX, m_width - padX), top + m_rowHeight};
}

int AddressAutocompletePopup::HitTestRow(POINT clientPt) const noexcept {
    const int padY = Scale(4);
    if (clientPt.x < 0 || clientPt.x >= m_width || clientPt.y < padY || clientPt.y >= m_height - padY) {
        return -1;
    }
    const int visRow = (clientPt.y - padY) / std::max(1, m_rowHeight);
    const int idx = m_scrollOffset + visRow;
    if (idx < 0 || idx >= static_cast<int>(m_items.size())) {
        return -1;
    }
    return idx;
}

void AddressAutocompletePopup::Paint(HDC hdc) {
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
    SetBkMode(memDc, TRANSPARENT);

    FillSolidRect(memDc, rc, pal.popupBg);
    FrameSolidRect(memDc, rc, pal.popupBorder);

    const int visibleCount = std::min<int>(kMaxVisibleRows, std::max<int>(0, static_cast<int>(m_items.size()) - m_scrollOffset));
    const bool hasScroll = static_cast<int>(m_items.size()) > kMaxVisibleRows;
    const int scrollReserve = hasScroll ? Scale(6) : 0;

    for (int r = 0; r < visibleCount; ++r) {
        const int idx = m_scrollOffset + r;
        const AddressSuggestion& item = m_items[static_cast<size_t>(idx)];
        RECT rowRc = RowRect(r);
        rowRc.right = std::max<int>(rowRc.left, rowRc.right - scrollReserve);

        if (idx == m_selectedIndex) {
            FillSolidRect(memDc, rowRc, pal.rowSelectBg);
        } else if (idx == m_hoverIndex) {
            FillSolidRect(memDc, rowRc, pal.rowHoverBg);
        }

        // Folder / Drive icon
        RECT iconRc{rowRc.left + Scale(6), rowRc.top, rowRc.left + Scale(24), rowRc.bottom};
        if (m_iconFont) {
            SelectObject(memDc, m_iconFont.get());
        }
        SetTextColor(memDc, item.isDrive ? pal.textSecondary : pal.accent);
        DrawTextW(memDc, item.isDrive ? kGlyphDrive : kGlyphFolder, 1, &iconRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

        RECT textRc{rowRc.left + Scale(28), rowRc.top, rowRc.right - Scale(8), rowRc.bottom};
        if (textRc.right <= textRc.left || item.displayText.empty()) {
            continue;
        }

        const size_t prefixLen = std::min(item.parentPrefixLen, item.displayText.size());
        const std::wstring_view prefixView(item.displayText.data(), prefixLen);
        const std::wstring_view leafView(item.displayText.data() + prefixLen, item.displayText.size() - prefixLen);

        const int prefixW = MeasureTextWidth(memDc, m_font.get(), prefixView);
        const int leafW = MeasureTextWidth(memDc, m_font.get(), leafView);
        const int availW = textRc.right - textRc.left;

        if (prefixW + leafW <= availW) {
            const int savedDc = SaveDC(memDc);
            IntersectClipRect(memDc, textRc.left, textRc.top, textRc.right, textRc.bottom);

            int curX = textRc.left;
            if (!prefixView.empty()) {
                if (m_font) SelectObject(memDc, m_font.get());
                SetTextColor(memDc, pal.textSecondary);
                RECT pr{curX, textRc.top, curX + prefixW, textRc.bottom};
                DrawTextW(memDc, prefixView.data(), static_cast<int>(prefixView.size()), &pr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                curX += prefixW;
            }

            if (!leafView.empty()) {
                const size_t mStart = std::min(item.matchOffset, leafView.size());
                const size_t mEnd = std::min(mStart + item.matchLength, leafView.size());

                auto drawLeafSeg = [&](size_t s, size_t e, bool highlighted) {
                    if (s >= e || curX >= textRc.right) return;
                    const std::wstring_view seg = leafView.substr(s, e - s);
                    HFONT useFont = (highlighted && m_boldFont) ? m_boldFont.get() : m_font.get();
                    if (useFont) SelectObject(memDc, useFont);
                    const int segW = MeasureTextWidth(memDc, useFont, seg);
                    RECT segRc{curX, textRc.top, curX + segW, textRc.bottom};
                    if (highlighted) {
                        RECT pillRc{curX, textRc.top + Scale(3), std::min<int>(textRc.right, curX + segW), textRc.bottom - Scale(3)};
                        FillSolidRect(memDc, pillRc, pal.matchHighlightBg);
                        SetTextColor(memDc, pal.matchHighlightText);
                    } else {
                        SetTextColor(memDc, pal.textPrimary);
                    }
                    DrawTextW(memDc, seg.data(), static_cast<int>(seg.size()), &segRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                    curX += segW;
                };

                if (mEnd > mStart) {
                    drawLeafSeg(0, mStart, false);
                    drawLeafSeg(mStart, mEnd, true);
                    drawLeafSeg(mEnd, leafView.size(), false);
                } else {
                    drawLeafSeg(0, leafView.size(), false);
                }
            }

            RestoreDC(memDc, savedDc);
        } else {
            if (m_font) SelectObject(memDc, m_font.get());
            SetTextColor(memDc, pal.textPrimary);
            DrawTextW(
                memDc,
                item.displayText.c_str(),
                static_cast<int>(item.displayText.size()),
                &textRc,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_PATH_ELLIPSIS | DT_NOPREFIX);
        }
    }

    if (hasScroll) {
        const int padY = Scale(4);
        const int trackH = std::max(1, h - padY * 2);
        const int total = static_cast<int>(m_items.size());
        const int thumbH = std::max(Scale(16), (trackH * kMaxVisibleRows) / total);
        const int maxScroll = std::max(1, total - kMaxVisibleRows);
        const int thumbY = padY + ((trackH - thumbH) * m_scrollOffset) / maxScroll;
        const RECT thumbRc{w - Scale(5), thumbY, w - Scale(2), thumbY + thumbH};
        FillSolidRect(memDc, thumbRc, pal.popupBorder);
    }

    m_backBuffer.End(hdc, 0, 0, w, h);

    if (oldFont) {
        SelectObject(memDc, oldFont);
    }
}

LRESULT AddressAutocompletePopup::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;

    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;

    case WM_DESTROY:
        m_backBuffer.Reset();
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
        const int hit = HitTestRow(pt);
        if (hit != m_hoverIndex) {
            const int prevHover = m_hoverIndex;
            m_hoverIndex = hit;
            auto invRow = [this](int itemIdx) {
                const int vis = itemIdx - m_scrollOffset;
                if (vis >= 0 && vis < kMaxVisibleRows) {
                    const RECT r = RowRect(vis);
                    InvalidateRect(m_hwnd, &r, FALSE);
                }
            };
            invRow(prevHover);
            invRow(m_hoverIndex);
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        m_trackingMouse = false;
        if (m_hoverIndex != -1) {
            const int prevHover = m_hoverIndex;
            m_hoverIndex = -1;
            const int vis = prevHover - m_scrollOffset;
            if (vis >= 0 && vis < kMaxVisibleRows) {
                const RECT r = RowRect(vis);
                InvalidateRect(m_hwnd, &r, FALSE);
            }
        }
        return 0;

    case WM_MOUSEWHEEL: {
        m_wheelRemainder += GET_WHEEL_DELTA_WPARAM(wParam);
        const int steps = -m_wheelRemainder / WHEEL_DELTA;
        if (steps != 0) {
            m_wheelRemainder %= WHEEL_DELTA;
            const int maxScroll = std::max(0, static_cast<int>(m_items.size()) - kMaxVisibleRows);
            const int nextScroll = std::clamp(m_scrollOffset + steps, 0, maxScroll);
            if (nextScroll != m_scrollOffset) {
                m_scrollOffset = nextScroll;
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
        }
        return 0;
    }

    case WM_LBUTTONDOWN: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const int hit = HitTestRow(pt);
        if (hit >= 0 && hit < static_cast<int>(m_items.size())) {
            const AddressSuggestion chosen = m_items[static_cast<size_t>(hit)];
            auto cb = m_onCommit;
            Hide();
            ClearCache();
            if (cb) {
                cb(chosen);
            }
        }
        return 0;
    }

    default:
        return DefWindowProcW(m_hwnd, msg, wParam, lParam);
    }
}

}  // namespace etab
