#include "app/AppConfig.h"
#include "app/BookmarkModel.h"
#include "app/I18n.h"
#include "app/SessionStore.h"
#include "app/TextUtils.h"
#include "input/AcceleratorRouter.h"
#include "input/MouseHookManager.h"
#include "shell/PidlUtils.h"
#include "ui/MainWindow.h"

#include <windows.h>
#include <commctrl.h>
#include <ole2.h>
#include <shlobj.h>

#include <chrono>
#include <cstdio>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

namespace {

struct OleScope {
    HRESULT hr = E_FAIL;
    OleScope() : hr(OleInitialize(nullptr)) {}
    ~OleScope() {
        if (SUCCEEDED(hr)) {
            OleUninitialize();
        }
    }
};

void PumpMessagesFor(DWORD ms) {
    const ULONGLONG start = GetTickCount64();
    MSG msg{};
    while (GetTickCount64() - start < ms) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                return;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 10, QS_ALLINPUT);
    }
}

bool PumpUntil(DWORD timeoutMs, const std::function<bool()>& pred) {
    const ULONGLONG start = GetTickCount64();
    MSG msg{};
    while (!pred()) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                return pred();
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (pred()) {
            return true;
        }
        if (GetTickCount64() - start >= timeoutMs) {
            return false;
        }
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 15, QS_ALLINPUT);
    }
    return true;
}

HWND FindDescendantByClass(HWND root, const wchar_t* targetClass) {
    struct Ctx {
        const wchar_t* cls;
        HWND found = nullptr;
    } ctx{targetClass, nullptr};

    EnumChildWindows(
        root,
        [](HWND hwnd, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<Ctx*>(lp);
            wchar_t buf[64]{};
            if (GetClassNameW(hwnd, buf, 64) > 0 && _wcsicmp(buf, c->cls) == 0 && IsWindowVisible(hwnd)) {
                c->found = hwnd;
                return FALSE;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));

    return ctx.found;
}

bool PathsEqualInsensitive(const std::wstring& a, const std::wstring& b) {
    auto norm = [](std::wstring s) {
        for (auto& ch : s) ch = static_cast<wchar_t>(std::towlower(ch));
        while (s.size() > 3 && s.back() == L'\\') s.pop_back();
        return s;
    };
    return norm(a) == norm(b);
}

}  // namespace

int main() {
    OleScope ole;
    if (FAILED(ole.hr)) {
        std::printf("[FAIL] OleInitialize failed\n");
        return 1;
    }

    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES | ICC_BAR_CLASSES};
    InitCommonControlsEx(&icc);

    const DWORD pid = GetCurrentProcessId();
    std::error_code ec;
    const std::filesystem::path tempRoot(etab::ResolveLongPath(std::filesystem::temp_directory_path(ec).wstring()));
    const std::filesystem::path dataDir = tempRoot / (L"etab_m2_data_" + std::to_wstring(pid));
    const std::filesystem::path parentDir = tempRoot / (L"etab_m2_parent_" + std::to_wstring(pid));
    const std::filesystem::path childDir = parentDir / L"child_dir";
    const std::filesystem::path nestedTargetDir = parentDir / L"nested_target";

    std::filesystem::remove_all(dataDir, ec);
    std::filesystem::remove_all(parentDir, ec);
    if (!std::filesystem::create_directories(dataDir, ec) ||
        !std::filesystem::create_directories(childDir, ec) ||
        !std::filesystem::create_directories(nestedTargetDir, ec)) {
        std::printf("[FAIL] Failed to prepare temp directories\n");
        return 1;
    }

    // 1. DWM Frameless + WM_NCHITTEST + DPI Switching (100% -> 150% -> 100%)
    {
        etab::AppConfig cfg;
        etab::MainWindow win(cfg, dataDir);
        if (!win.Create(SW_SHOWNA)) {
            std::printf("[FAIL] MainWindow::Create failed\n");
            return 1;
        }
        win.OpenNewTabPath(L"C:\\", true);
        PumpMessagesFor(150);

        RECT winRc{};
        GetWindowRect(win.Hwnd(), &winRc);
        POINT clientOrigin{0, 0};
        ClientToScreen(win.Hwnd(), &clientOrigin);
        std::printf("[INFO] WindowTop=%ld, ClientOriginY=%ld\n", winRc.top, clientOrigin.y);
        if (clientOrigin.y != winRc.top) {
            std::printf("[FAIL] Frameless WM_NCCALCSIZE did not align client top with window top\n");
            return 1;
        }

        // Probe empty caption drag area in TabStrip (near x = 65% of width, vertical center).
        RECT stripRc{};
        GetWindowRect(win.GetTabStrip().Hwnd(), &stripRc);
        const int probeX = stripRc.left + (stripRc.right - stripRc.left) * 65 / 100;
        const int probeY = stripRc.top + (stripRc.bottom - stripRc.top) / 2;
        const LRESULT hit = SendMessageW(win.Hwnd(), WM_NCHITTEST, 0, MAKELPARAM(probeX, probeY));
        std::printf("[INFO] WM_NCHITTEST in empty TabStrip returned %Id (HTCAPTION=%d)\n", hit, HTCAPTION);
        if (hit != HTCAPTION) {
            std::printf("[FAIL] Expected HTCAPTION in empty TabStrip drag area\n");
            return 1;
        }

        // Verify embedded app icon is applied for both ICON_BIG and ICON_SMALL.
        const LRESULT bigIcon = SendMessageW(win.Hwnd(), WM_GETICON, ICON_BIG, 0);
        const LRESULT smallIcon = SendMessageW(win.Hwnd(), WM_GETICON, ICON_SMALL, 0);
        if (bigIcon == 0 || smallIcon == 0) {
            std::printf("[FAIL] Expected non-null window icons (ICON_BIG=%Id, ICON_SMALL=%Id)\n", bigIcon, smallIcon);
            return 1;
        }

        // Simulate DPI change (initDpi -> initDpi + 48 -> initDpi).
        const UINT initDpi = GetDpiForWindow(win.Hwnd());
        const UINT higherDpi = initDpi + 48;
        const int hInitTab = win.GetTabStrip().PreferredHeight();
        const int hInitNav = win.GetNavBar().PreferredHeight();
        const int hInitBm = win.GetBookmarkBar().PreferredHeight();
        const int expectedTabH = MulDiv(30, static_cast<int>(initDpi), 96);
        if (hInitTab != expectedTabH) {
            std::printf("[FAIL] Expected compact TabStrip height %d at DPI %u, got %d\n", expectedTabH, initDpi, hInitTab);
            return 1;
        }
        std::printf("[PASS] App icons (ICON_BIG/ICON_SMALL) and compact TabStrip height (%dpx @ %u DPI) verified\n",
                    hInitTab, initDpi);

        RECT higherRc{winRc.left, winRc.top, winRc.left + 1400, winRc.top + 900};
        SendMessageW(win.Hwnd(), WM_DPICHANGED, MAKEWPARAM(higherDpi, higherDpi), reinterpret_cast<LPARAM>(&higherRc));
        PumpMessagesFor(50);

        const int hHigherTab = win.GetTabStrip().PreferredHeight();
        const int hHigherNav = win.GetNavBar().PreferredHeight();
        const int hHigherBm = win.GetBookmarkBar().PreferredHeight();
        std::printf("[INFO] DPI %u->%u heights: Tab %d->%d, Nav %d->%d, Bm %d->%d\n",
                    initDpi, higherDpi, hInitTab, hHigherTab, hInitNav, hHigherNav, hInitBm, hHigherBm);
        if (hHigherTab <= hInitTab || hHigherNav <= hInitNav || hHigherBm <= hInitBm) {
            std::printf("[FAIL] Chrome heights did not scale up on WM_DPICHANGED(%u)\n", higherDpi);
            return 1;
        }

        SendMessageW(win.Hwnd(), WM_DPICHANGED, MAKEWPARAM(initDpi, initDpi), reinterpret_cast<LPARAM>(&winRc));
        PumpMessagesFor(50);
        if (win.GetTabStrip().PreferredHeight() != hInitTab) {
            std::printf("[FAIL] Chrome height did not restore on WM_DPICHANGED(%u)\n", initDpi);
            return 1;
        }
        std::printf("[PASS] DWM frameless + WM_NCHITTEST + DPI scaling verified\n");

        // 2. Nested Bookmark Model + Infinite-Nesting Popup + Middle-Click Background Tab
        etab::BookmarkModel& bm = win.Bookmarks();
        bm.MutableRoots().clear();
        const std::string f1 = bm.AddFolder("", -1, L"工程");
        const std::string f2 = bm.AddFolder(f1, -1, L"子目录L1");
        const std::string f3 = bm.AddFolder(f2, -1, L"子目录L2");
        bm.AddBookmark(f3, -1, L"深层目标", nestedTargetDir.wstring());
        if (!win.SaveBookmarksNow()) {
            std::printf("[FAIL] SaveBookmarksNow failed\n");
            return 1;
        }

        etab::BookmarkModel reloadedBm;
        if (!reloadedBm.Load(dataDir / L"bookmarks.json") || reloadedBm.Roots().size() != 1) {
            std::printf("[FAIL] Reloaded BookmarkModel mismatch\n");
            return 1;
        }
        const auto& l3Children = reloadedBm.Roots()[0].children[0].children[0].children;
        if (l3Children.size() != 1 || !PathsEqualInsensitive(l3Children[0].path, nestedTargetDir.wstring())) {
            std::printf("[FAIL] 3-level nested bookmark JSON roundtrip mismatch\n");
            return 1;
        }

        // Open nested popup chain (depth 1 -> depth 2 -> depth 3) and middle-click deep bookmark.
        std::vector<const etab::BookmarkNode*> rootItems;
        for (const auto& c : bm.Roots()[0].children) {
            rootItems.push_back(&c);
        }
        win.BookmarkMenu().Show(
            win.Hwnd(),
            POINT{winRc.left + 80, winRc.top + 120},
            nullptr,
            96,
            rootItems,
            &win.Icons(),
            false,
            etab::BookmarkPopupCallbacks{
                .onOpenCurrentTab = [&](const std::wstring& p) {
                    if (auto* t = win.ActiveTab()) t->NavigateToPath(p);
                },
                .onOpenNewTabBackground = [&](const std::wstring& p) {
                    win.OpenNewTabPath(p, false);
                },
                .onContextMenu = nullptr,
            });
        if (!win.BookmarkMenu().SimulateHoverOpenSubmenu(0, 0) ||
            !win.BookmarkMenu().SimulateHoverOpenSubmenu(1, 0)) {
            std::printf("[FAIL] Failed to expand nested bookmark submenus\n");
            return 1;
        }
        const size_t tabsBeforeMid = win.TabCount();
        const auto activeBeforeMid = win.ActiveTabIndex();
        if (!win.BookmarkMenu().SimulateMiddleClickItem(2, 0)) {
            std::printf("[FAIL] SimulateMiddleClickItem failed\n");
            return 1;
        }
        PumpMessagesFor(100);
        if (win.TabCount() != tabsBeforeMid + 1 || win.ActiveTabIndex() != activeBeforeMid) {
            std::printf("[FAIL] Middle-click in nested bookmark menu did not open background tab\n");
            return 1;
        }
        if (!PathsEqualInsensitive(win.TabAt(win.TabCount() - 1)->AddressPath(), nestedTargetDir.wstring())) {
            std::printf("[FAIL] Background tab opened wrong path\n");
            return 1;
        }
        win.BookmarkMenu().DismissAll();
        std::printf("[PASS] 3-level nested bookmark persistence & middle-click background tab verified\n");

        // 3. Blank Double-Click Go-Up (UIA + Hook pipeline)
        const size_t goUpTabIdx = win.OpenNewTabPath(childDir.wstring(), true);
        bool childReady = PumpUntil(10000, [&]() {
            auto* t = win.TabAt(goUpTabIdx);
            return t && t->HasCompletedNavigation() &&
                   PathsEqualInsensitive(t->CurrentFileSystemPath(), childDir.wstring());
        });
        if (!childReady) {
            std::printf("[FAIL] Timed out navigating to childDir\n");
            return 1;
        }
        PumpMessagesFor(150);

        // Verify Explorer-style breadcrumb segments for childDir
        const auto& segs = win.GetNavBar().Segments();
        if (segs.size() < 3 ||
            segs.back().label != L"child_dir" ||
            !PathsEqualInsensitive(segs[segs.size() - 2].targetPath, parentDir.wstring())) {
            std::printf("[FAIL] NavBar breadcrumb segments mismatch for childDir (count=%zu)\n", segs.size());
            return 1;
        }
        std::printf("[PASS] NavBar Explorer breadcrumbs verified (%zu segments)\n", segs.size());

        // Verify dragging a tab onto BookmarkBar adds a bookmark
        win.MutableBookmarkBar().Refresh();
        RECT bmBarRc{};
        GetWindowRect(win.GetBookmarkBar().Hwnd(), &bmBarRc);
        const size_t bmRootsBefore = win.Bookmarks().Roots().size();
        const POINT dropPt{bmBarRc.right - 24, (bmBarRc.top + bmBarRc.bottom) / 2};
        if (!win.MutableBookmarkBar().CommitExternalBookmarkDrop(L"DraggedChild", childDir.wstring(), dropPt) ||
            win.Bookmarks().Roots().size() != bmRootsBefore + 1) {
            std::printf("[FAIL] CommitExternalBookmarkDrop failed (rootsBefore=%zu, rootsAfter=%zu)\n",
                        bmRootsBefore, win.Bookmarks().Roots().size());
            return 1;
        }
        std::printf("[PASS] Tab drag-to-BookmarkBar verified\n");

        SetWindowPos(win.Hwnd(), HWND_TOPMOST, 80, 60, 1000, 680, SWP_NOACTIVATE);
        PumpMessagesFor(100);
        HWND defView = FindDescendantByClass(win.TabAt(goUpTabIdx)->ContainerHwnd(), L"SHELLDLL_DefView");
        HWND directUi = defView ? FindDescendantByClass(defView, L"DirectUIHWND") : nullptr;
        if (!directUi) {
            std::printf("[FAIL] Could not find DirectUIHWND inside active TabSession\n");
            return 1;
        }
        RECT duiRc{};
        GetWindowRect(directUi, &duiRc);
        POINT blankPt{duiRc.left + (duiRc.right - duiRc.left) / 2, duiRc.bottom - 30};
        const bool isBlank = win.MouseHook().IsPointOnBlankFileView(blankPt);
        std::printf("[INFO] DirectUIHWND blank point (%ld,%ld) UIA isBlank=%d\n",
                    blankPt.x, blankPt.y, isBlank ? 1 : 0);
        if (!isBlank) {
            std::printf("[FAIL] UIA did not recognize blank area of empty DirectUIHWND\n");
            return 1;
        }

        const uint32_t prevNavCount = win.TabAt(goUpTabIdx)->NavigationCompleteCount();
        win.RequestGoUpFromHook();
        bool wentUp = PumpUntil(10000, [&]() {
            auto* t = win.TabAt(goUpTabIdx);
            return t && t->NavigationCompleteCount() > prevNavCount &&
                   PathsEqualInsensitive(t->CurrentFileSystemPath(), parentDir.wstring());
        });
        if (!wentUp) {
            std::printf("[FAIL] RequestGoUpFromHook did not navigate to parentDir\n");
            return 1;
        }
        std::printf("[PASS] UIA blank-hit detection + Go-Up verified\n");

        // 4. Pinning, Reordering, CloseOtherTabs
        win.TogglePinTab(goUpTabIdx);
        if (!win.TabAt(0)->IsPinned()) {
            std::printf("[FAIL] TogglePinTab did not pin and move tab to index 0\n");
            return 1;
        }
        win.OpenNewTabPath(L"C:\\Windows", true);
        win.OpenNewTabPath(L"C:\\", true);
        if (win.TabCount() < 4) {
            std::printf("[FAIL] Expected >= 4 tabs before CloseOtherTabs\n");
            return 1;
        }
        const size_t keepIdx = win.TabCount() - 1;
        win.CloseOtherTabs(keepIdx);
        // Should keep pinned tab(0) + keepIdx tab => 2 tabs total
        if (win.TabCount() != 2 || !win.TabAt(0)->IsPinned()) {
            std::printf("[FAIL] CloseOtherTabs did not preserve pinned tab (count=%zu)\n", win.TabCount());
            return 1;
        }
        std::printf("[PASS] Tab pinning and CloseOtherTabs verified\n");

        // Verify OneCommander Favorites.json import & deduplication
        {
            const std::filesystem::path ocPath = dataDir / L"oc_favorites.json";
            {
                std::ofstream ofs(ocPath, std::ios::binary);
                ofs << R"([
  {"FullPath":"D:\\code","Project":"favor","Alias":"","IsFolder":true},
  {"FullPath":"\\\\192.168.20.11\\build_output","Project":"favor","Alias":"","IsFolder":true},
  {"FullPath":"\\","Project":"sys","Alias":"此计算机","IsFolder":true},
  {"FullPath":"%RecycleBin%","Project":"sys","Alias":"回收站","IsFolder":true}
])";
            }
            etab::BookmarkModel ocModel;
            const size_t firstCount = ocModel.ImportFromOneCommander(ocPath, false);
            const size_t secondCount = ocModel.ImportFromOneCommander(ocPath, false);
            if (firstCount != 4 || secondCount != 0 || ocModel.Roots().size() != 2 ||
                ocModel.Roots()[0].children.size() != 2 ||
                ocModel.Roots()[0].children[0].title != L"code" ||
                ocModel.Roots()[1].children[0].path != L"shell:MyComputerFolder" ||
                ocModel.Roots()[1].children[1].path != L"shell:RecycleBinFolder") {
                std::printf("[FAIL] OneCommander importer unit check failed (first=%zu, second=%zu)\n",
                            firstCount, secondCount);
                return 1;
            }
            std::printf("[PASS] OneCommander Favorites.json import & deduplication verified\n");
        }

        // Verify BookmarkModel::MoveNode (bar reorder, folder vertical reorder, cross-folder move, cycle guard)
        {
            etab::BookmarkModel mv;
            const std::string fa = mv.AddFolder("", -1, L"FolderA");
            const std::string fb = mv.AddFolder("", -1, L"FolderB");
            const std::string r1 = mv.AddBookmark("", -1, L"Root1", L"C:\\");
            const std::string a1 = mv.AddBookmark(fa, -1, L"A1", L"C:\\Windows");
            const std::string a2 = mv.AddBookmark(fa, -1, L"A2", L"C:\\Users");
            const std::string faSub = mv.AddFolder(fa, -1, L"SubInA");

            // 1. Reorder roots: move Root1 to index 0
            if (!mv.MoveNode(r1, "", 0) || mv.Roots()[0].id != r1 || mv.Roots()[1].id != fa) {
                std::printf("[FAIL] MoveNode root left reorder failed\n");
                return 1;
            }
            // Move Root1 back to end (index 3)
            if (!mv.MoveNode(r1, "", 3) || mv.Roots()[2].id != r1) {
                std::printf("[FAIL] MoveNode root right reorder failed\n");
                return 1;
            }

            // 2. Vertical reorder inside FolderA: move A2 above A1 (index 0)
            const auto* pFa = mv.FindNode(fa);
            if (!mv.MoveNode(a2, fa, 0) || !pFa || pFa->children[0].id != a2 || pFa->children[1].id != a1) {
                std::printf("[FAIL] MoveNode vertical reorder inside folder failed\n");
                return 1;
            }

            // 3. Cross-folder move: move A2 from FolderA into FolderB, then back to root
            if (!mv.MoveNode(a2, fb, -1) || mv.FindNode(fb)->children.size() != 1 ||
                mv.FindNode(fb)->children[0].id != a2 || mv.FindNode(fa)->children.size() != 2) {
                std::printf("[FAIL] MoveNode cross-folder move failed\n");
                return 1;
            }
            if (!mv.MoveNode(a2, "", 1) || mv.Roots()[1].id != a2 || !mv.FindNode(fb)->children.empty()) {
                std::printf("[FAIL] MoveNode folder-to-root move failed\n");
                return 1;
            }

            // 4. Cycle guard: FolderA cannot move into itself or its child SubInA
            if (mv.MoveNode(fa, fa, 0) || mv.MoveNode(fa, faSub, 0)) {
                std::printf("[FAIL] MoveNode cycle guard failed\n");
                return 1;
            }

            // 5. Verify BookmarkMenuController::RefreshFromModel keeps open menu in sync
            std::vector<const etab::BookmarkNode*> faItems;
            for (const auto& c : mv.FindNode(fa)->children) faItems.push_back(&c);
            etab::BookmarkMenuController mc;
            mc.Show(
                win.Hwnd(),
                POINT{100, 120},
                nullptr,
                96,
                std::move(faItems),
                &win.Icons(),
                false,
                etab::BookmarkPopupCallbacks{},
                fa,
                0);
            mv.MoveNode(faSub, fa, 0);
            mc.RefreshFromModel(&mv);
            if (!mc.IsOpen() || mc.OpenDepth() != 1) {
                std::printf("[FAIL] BookmarkMenuController::RefreshFromModel failed\n");
                return 1;
            }
            mc.DismissAll();
            std::printf("[PASS] BookmarkModel::MoveNode (bar, vertical, cross-folder, cycle guard) verified\n");
        }

        // Verify real Win32 message-level BookmarkBar horizontal drag reorder & drop-into-folder
        {
            win.Bookmarks().MutableRoots().clear();
            const std::string fId = win.Bookmarks().AddFolder("", -1, L"TargetFolder");
            const std::string b1Id = win.Bookmarks().AddBookmark("", -1, L"ItemOne", L"C:\\");
            const std::string b2Id = win.Bookmarks().AddBookmark("", -1, L"ItemTwo", L"C:\\Windows");
            win.MutableBookmarkBar().Refresh();
            PumpMessagesFor(50);

            auto rFolder = win.GetBookmarkBar().ItemRectForRootIndex(0);
            auto rItem1 = win.GetBookmarkBar().ItemRectForRootIndex(1);
            auto rItem2 = win.GetBookmarkBar().ItemRectForRootIndex(2);
            if (!rFolder || !rItem1 || !rItem2) {
                std::printf("[FAIL] Missing BookmarkBar item layouts for drag test\n");
                return 1;
            }

            HWND barHwnd = win.GetBookmarkBar().Hwnd();
            const int midY = (rItem1->top + rItem1->bottom) / 2;

            // 1) Drag ItemTwo left before ItemOne (horizontal reorder on BookmarkBar)
            const int startX2 = (rItem2->left + rItem2->right) / 2;
            const int targetXBefore1 = rItem1->left + 4;
            SendMessageW(barHwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(startX2, midY));
            SendMessageW(barHwnd, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(startX2 - 12, midY));
            SendMessageW(barHwnd, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(targetXBefore1, midY));
            SendMessageW(barHwnd, WM_LBUTTONUP, 0, MAKELPARAM(targetXBefore1, midY));
            PumpMessagesFor(50);

            if (win.Bookmarks().Roots().size() != 3 ||
                win.Bookmarks().Roots()[1].id != b2Id ||
                win.Bookmarks().Roots()[2].id != b1Id) {
                std::printf("[FAIL] BookmarkBar horizontal drag reorder failed (roots[1]=%s, roots[2]=%s)\n",
                            win.Bookmarks().Roots()[1].id.c_str(),
                            win.Bookmarks().Roots()[2].id.c_str());
                return 1;
            }

            // 2) Drag ItemTwo into center of TargetFolder on BookmarkBar
            auto rFolderAfter = win.GetBookmarkBar().ItemRectForRootIndex(0);
            auto rItem2After = win.GetBookmarkBar().ItemRectForRootIndex(1);
            if (!rFolderAfter || !rItem2After) {
                std::printf("[FAIL] Missing BookmarkBar layouts after reorder\n");
                return 1;
            }
            const int startX2New = (rItem2After->left + rItem2After->right) / 2;
            const int folderCenterX = (rFolderAfter->left + rFolderAfter->right) / 2;
            SendMessageW(barHwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(startX2New, midY));
            SendMessageW(barHwnd, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(startX2New - 12, midY));
            SendMessageW(barHwnd, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(folderCenterX, midY));
            SendMessageW(barHwnd, WM_LBUTTONUP, 0, MAKELPARAM(folderCenterX, midY));
            PumpMessagesFor(50);

            const auto* fNode = win.Bookmarks().FindNode(fId);
            if (!fNode || fNode->children.size() != 1 || fNode->children[0].id != b2Id ||
                win.Bookmarks().Roots().size() != 2) {
                std::printf("[FAIL] BookmarkBar drag into folder failed\n");
                return 1;
            }
            std::printf("[PASS] BookmarkBar message-level horizontal reorder & drop-into-folder verified\n");

            // 3) Verify BookmarkBar folder & bookmark share compact layout (no dropdown triangle)
            win.Bookmarks().MutableRoots().clear();
            win.Bookmarks().AddFolder("", -1, L"favor");
            win.Bookmarks().AddBookmark("", -1, L"favor", L"C:\\");
            win.MutableBookmarkBar().Refresh();
            PumpMessagesFor(30);
            auto rFavorFolder = win.GetBookmarkBar().ItemRectForRootIndex(0);
            auto rFavorBm = win.GetBookmarkBar().ItemRectForRootIndex(1);
            if (!rFavorFolder || !rFavorBm) {
                std::printf("[FAIL] Missing favor folder/bookmark layout rects\n");
                return 1;
            }
            const UINT barDpi = GetDpiForWindow(win.Hwnd());
            LOGFONTW lf{};
            lf.lfHeight = -MulDiv(9, static_cast<int>(barDpi ? barDpi : 96), 72);
            lf.lfWeight = FW_NORMAL;
            lf.lfCharSet = DEFAULT_CHARSET;
            lf.lfQuality = CLEARTYPE_QUALITY;
            wcscpy_s(lf.lfFaceName, L"Segoe UI");
            HFONT measureFont = CreateFontIndirectW(&lf);
            HDC barDc = GetDC(barHwnd);
            HGDIOBJ prevMeasureFont = (barDc && measureFont) ? SelectObject(barDc, measureFont) : nullptr;
            RECT favorTextRc{};
            DrawTextW(barDc, L"favor", 5, &favorTextRc, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
            if (barDc && prevMeasureFont) SelectObject(barDc, prevMeasureFont);
            if (barDc) ReleaseDC(barHwnd, barDc);
            if (measureFont) DeleteObject(measureFont);
            const int favorTextW = favorTextRc.right - favorTextRc.left;
            const int favorBtnW = rFavorFolder->right - rFavorFolder->left;
            const int favorBmW = rFavorBm->right - rFavorBm->left;
            const int minReserve = MulDiv(34, static_cast<int>(barDpi ? barDpi : 96), 96);
            if (favorBtnW < favorTextW + minReserve || favorBtnW != favorBmW) {
                std::printf("[FAIL] BookmarkBar icon-only folder layout mismatch: folderW=%d, bmW=%d, textW=%d, minReserve=%d\n",
                            favorBtnW, favorBmW, favorTextW, minReserve);
                return 1;
            }
            std::printf("[PASS] BookmarkBar icon-only folder/bookmark layout verified (btnW=%d, textW=%d)\n",
                        favorBtnW, favorTextW);
        }

        // Verify TabSession navigation history & CreateNewFolderInActiveTab
        std::wstring createdFolder1;
        std::wstring createdFolder2;
        {
            const size_t histTabIdx = win.OpenNewTabPath(parentDir.wstring(), true);
            if (!PumpUntil(10000, [&]() {
                    auto* t = win.TabAt(histTabIdx);
                    return t && t->HasCompletedNavigation() &&
                           PathsEqualInsensitive(t->CurrentFileSystemPath(), parentDir.wstring());
                })) {
                std::printf("[FAIL] History test initial navigation timed out\n");
                return 1;
            }

            auto* histTab = win.TabAt(histTabIdx);
            const uint32_t c1 = histTab->NavigationCompleteCount();
            histTab->NavigateToPath(childDir.wstring());
            if (!PumpUntil(10000, [&]() {
                    return histTab->NavigationCompleteCount() > c1 &&
                           PathsEqualInsensitive(histTab->CurrentFileSystemPath(), childDir.wstring());
                })) {
                std::printf("[FAIL] History test step 2 (childDir) timed out\n");
                return 1;
            }

            const uint32_t c2 = histTab->NavigationCompleteCount();
            histTab->NavigateToPath(nestedTargetDir.wstring());
            if (!PumpUntil(10000, [&]() {
                    return histTab->NavigationCompleteCount() > c2 &&
                           PathsEqualInsensitive(histTab->CurrentFileSystemPath(), nestedTargetDir.wstring());
                })) {
                std::printf("[FAIL] History test step 3 (nestedTargetDir) timed out\n");
                return 1;
            }

            if (histTab->History().size() < 3 || !histTab->CanGoBack() || histTab->CanGoForward()) {
                std::printf("[FAIL] History state unexpected (size=%zu, back=%d, fwd=%d)\n",
                            histTab->History().size(),
                            histTab->CanGoBack() ? 1 : 0,
                            histTab->CanGoForward() ? 1 : 0);
                return 1;
            }

            const uint32_t c3 = histTab->NavigationCompleteCount();
            if (!histTab->NavigateToHistoryIndex(0) ||
                !PumpUntil(10000, [&]() {
                    return histTab->NavigationCompleteCount() > c3 &&
                           PathsEqualInsensitive(histTab->CurrentFileSystemPath(), parentDir.wstring());
                })) {
                std::printf("[FAIL] NavigateToHistoryIndex(0) failed\n");
                return 1;
            }
            if (!histTab->CanGoForward() || histTab->HistoryIndex() != 0) {
                std::printf("[FAIL] History index/CanGoForward mismatch after jumping to 0\n");
                return 1;
            }

            const uint32_t c4 = histTab->NavigationCompleteCount();
            if (!histTab->GoForward() ||
                !PumpUntil(10000, [&]() {
                    return histTab->NavigationCompleteCount() > c4 &&
                           PathsEqualInsensitive(histTab->CurrentFileSystemPath(), childDir.wstring());
                })) {
                std::printf("[FAIL] GoForward() from history index 0 failed\n");
                return 1;
            }

            // Return to parentDir and test CreateNewFolderInActiveTab twice
            const uint32_t c5 = histTab->NavigationCompleteCount();
            histTab->NavigateToPath(parentDir.wstring());
            if (!PumpUntil(10000, [&]() {
                    return histTab->NavigationCompleteCount() > c5 &&
                           PathsEqualInsensitive(histTab->CurrentFileSystemPath(), parentDir.wstring());
                })) {
                std::printf("[FAIL] Returning to parentDir for New Folder test timed out\n");
                return 1;
            }
            PumpMessagesFor(150);

            if (!win.CreateNewFolderInActiveTab(&createdFolder1) ||
                !win.CreateNewFolderInActiveTab(&createdFolder2)) {
                std::printf("[FAIL] CreateNewFolderInActiveTab failed\n");
                return 1;
            }
            const std::wstring expectedBase = etab::Tr(L"新建文件夹", L"New folder");
            const std::wstring expectedSecond = expectedBase + L" (2)";
            if (!std::filesystem::exists(parentDir / expectedBase, ec) ||
                !std::filesystem::exists(parentDir / expectedSecond, ec)) {
                std::printf("[FAIL] Created folders missing on disk\n");
                return 1;
            }
            const bool selectedNew2 = PumpUntil(5000, [&]() {
                return _wcsicmp(histTab->SelectedItemName().c_str(), expectedSecond.c_str()) == 0;
            });
            if (!selectedNew2) {
                std::printf("[FAIL] Newly created folder was not selected in view (selected='%ls')\n",
                            histTab->SelectedItemName().c_str());
                return 1;
            }
            std::printf("[PASS] Per-tab navigation history & CreateNewFolderInActiveTab verified\n");

            // 4b. QuickSearchOverlay (Pinyin initials, multi-token fuzzy, live DefView selection, bottom-right anchor)
            if (etab::QuickSearchOverlay::BuildPinyinInitials(L"气动图.png") != L"qdt.png") {
                std::printf("[FAIL] BuildPinyinInitials(气动图.png) returned '%ls'\n",
                            etab::QuickSearchOverlay::BuildPinyinInitials(L"气动图.png").c_str());
                return 1;
            }

            const std::filesystem::path qsChineseFile = parentDir / L"气动图.png";
            const std::filesystem::path qsAsciiFile = parentDir / L"air-flow-press.png";
            const std::filesystem::path qsOtherFile = parentDir / L"readme.txt";
            {
                std::ofstream(qsChineseFile) << "png\n";
                std::ofstream(qsAsciiFile) << "png\n";
                std::ofstream(qsOtherFile) << "txt\n";
            }
            SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW | SHCNF_FLUSH, qsChineseFile.c_str(), nullptr);
            SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW | SHCNF_FLUSH, qsAsciiFile.c_str(), nullptr);
            SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW | SHCNF_FLUSH, qsOtherFile.c_str(), nullptr);
            histTab->Refresh();
            const bool viewPopulated = PumpUntil(6000, [&]() {
                auto items = histTab->EnumerateCurrentViewItems();
                bool hasChinese = false;
                bool hasAscii = false;
                for (const auto& it : items) {
                    if (_wcsicmp(it.parsingName.c_str(), L"气动图.png") == 0) hasChinese = true;
                    if (_wcsicmp(it.parsingName.c_str(), L"air-flow-press.png") == 0) hasAscii = true;
                }
                return hasChinese && hasAscii;
            });
            if (!viewPopulated) {
                std::printf("[FAIL] View did not enumerate newly created QuickSearch test files\n");
                return 1;
            }

            if (!win.OpenQuickSearch(L"qdt", false)) {
                std::printf("[FAIL] OpenQuickSearch(qdt) returned false\n");
                return 1;
            }
            if (!win.MutableQuickSearch().IsOpen() ||
                win.MutableQuickSearch().MatchCount() < 1 ||
                win.MutableQuickSearch().SelectedMatchName() != L"气动图.png") {
                std::printf("[FAIL] QuickSearch Pinyin match failed (open=%d, count=%zu, sel='%ls')\n",
                            win.MutableQuickSearch().IsOpen() ? 1 : 0,
                            win.MutableQuickSearch().MatchCount(),
                            win.MutableQuickSearch().SelectedMatchName().c_str());
                return 1;
            }
            if (!PumpUntil(3000, [&]() { return histTab->SelectedItemName() == L"气动图.png"; })) {
                std::printf("[FAIL] Live DefView highlight did not select 气动图.png (got '%ls')\n",
                            histTab->SelectedItemName().c_str());
                return 1;
            }

            win.MutableQuickSearch().SetQueryForTest(L"air png");
            if (win.MutableQuickSearch().SelectedMatchName() != L"air-flow-press.png") {
                std::printf("[FAIL] QuickSearch multi-token match failed (got '%ls')\n",
                            win.MutableQuickSearch().SelectedMatchName().c_str());
                return 1;
            }
            if (!PumpUntil(3000, [&]() { return histTab->SelectedItemName() == L"air-flow-press.png"; })) {
                std::printf("[FAIL] Live DefView highlight did not select air-flow-press.png (got '%ls')\n",
                            histTab->SelectedItemName().c_str());
                return 1;
            }

            RECT mainWinRc{}, qsWinRc{};
            GetWindowRect(win.Hwnd(), &mainWinRc);
            GetWindowRect(win.MutableQuickSearch().Hwnd(), &qsWinRc);
            if (qsWinRc.right > mainWinRc.right ||
                qsWinRc.left < (mainWinRc.left + mainWinRc.right) / 2 ||
                qsWinRc.bottom > mainWinRc.bottom ||
                qsWinRc.top < (mainWinRc.top + mainWinRc.bottom) / 2) {
                std::printf("[FAIL] QuickSearchOverlay not anchored in bottom-right quadrant: main=(%ld,%ld,%ld,%ld) qs=(%ld,%ld,%ld,%ld)\n",
                            mainWinRc.left, mainWinRc.top, mainWinRc.right, mainWinRc.bottom,
                            qsWinRc.left, qsWinRc.top, qsWinRc.right, qsWinRc.bottom);
                return 1;
            }

            win.MutableQuickSearch().Hide(true);
            if (win.MutableQuickSearch().IsOpen()) {
                std::printf("[FAIL] QuickSearchOverlay did not close on Hide(true)\n");
                return 1;
            }
            std::printf("[PASS] QuickSearchOverlay (Pinyin, multi-token, live sync, bottom-right) verified\n");

            DeleteFileW(qsChineseFile.c_str());
            DeleteFileW(qsAsciiFile.c_str());
            DeleteFileW(qsOtherFile.c_str());
        }

        win.Destroy();
        PumpMessagesFor(100);
        if (!createdFolder1.empty()) RemoveDirectoryW(createdFolder1.c_str());
        if (!createdFolder2.empty()) RemoveDirectoryW(createdFolder2.c_str());
    }

    // 5. Hibernation (max_live_tabs=3) + Session Persistence & Lazy Restore
    {
        etab::AppConfig cfg;
        cfg.max_live_tabs = 3;
        etab::MainWindow win(cfg, dataDir);
        if (!win.Create(SW_SHOWNA)) {
            std::printf("[FAIL] MainWindow::Create (hibernation test) failed\n");
            return 1;
        }

        win.OpenNewTabPath(L"C:\\", true, true);  // pinned tab 0
        win.OpenNewTabPath(L"C:\\Windows", true, false);
        win.OpenNewTabPath(tempRoot.wstring(), true, false);
        win.OpenNewTabPath(L"C:\\Users", true, false);
        win.OpenNewTabPath(L"C:\\Program Files", true, false);

        PumpMessagesFor(200);

        size_t liveCount = 0;
        for (size_t i = 0; i < win.TabCount(); ++i) {
            if (win.TabAt(i)->IsInitialized()) {
                ++liveCount;
            }
        }
        std::printf("[INFO] Live tabs with max_live_tabs=3 across 5 tabs: %zu\n", liveCount);
        if (liveCount > 3) {
            std::printf("[FAIL] Hibernation did not cap live tabs to 3\n");
            return 1;
        }
        if (!win.TabAt(0)->IsInitialized()) {
            std::printf("[FAIL] Pinned tab 0 should never be hibernated\n");
            return 1;
        }

        // Switch back to hibernated tab 1 and verify lazy re-hydration works.
        win.SwitchToTab(1);
        bool rehydrated = PumpUntil(10000, [&]() {
            return win.TabAt(1)->IsInitialized() && win.TabAt(1)->HasCompletedNavigation();
        });
        if (!rehydrated) {
            std::printf("[FAIL] Hibernated tab failed to re-initialize on switch\n");
            return 1;
        }

        win.SaveSessionNow();
        win.Destroy();
        PumpMessagesFor(100);
    }

    {
        etab::AppConfig cfg;
        cfg.max_live_tabs = 16;
        etab::MainWindow restoredWin(cfg, dataDir);
        if (!restoredWin.Create(SW_SHOWNA)) {
            std::printf("[FAIL] MainWindow::Create (restore test) failed\n");
            return 1;
        }
        if (!restoredWin.RestoreSession()) {
            std::printf("[FAIL] RestoreSession returned false\n");
            return 1;
        }
        if (restoredWin.TabCount() != 5 || restoredWin.ActiveTabIndex() != 1 || !restoredWin.TabAt(0)->IsPinned()) {
            std::printf("[FAIL] Restored session mismatch (count=%zu)\n", restoredWin.TabCount());
            return 1;
        }
        size_t initOnRestore = 0;
        for (size_t i = 0; i < restoredWin.TabCount(); ++i) {
            if (restoredWin.TabAt(i)->IsInitialized()) ++initOnRestore;
        }
        std::printf("[INFO] Initialized tabs immediately after RestoreSession: %zu/5\n", initOnRestore);
        if (initOnRestore != 1) {
            std::printf("[FAIL] Lazy session restore should initialize only the active tab\n");
            return 1;
        }
        std::printf("[PASS] LRU hibernation & lazy session restore verified\n");

        restoredWin.Destroy();
        PumpMessagesFor(150);
    }

    // 6. Verify temp directories can all be deleted (zero handle leaks).
    std::filesystem::remove_all(dataDir, ec);
    if (!RemoveDirectoryW(childDir.c_str()) ||
        !RemoveDirectoryW(nestedTargetDir.c_str()) ||
        !RemoveDirectoryW(parentDir.c_str())) {
        std::printf("[FAIL] Failed to delete test directories cleanly (err=%lu)\n", GetLastError());
        return 1;
    }

    std::printf("[PASS] All M2 smoke checks passed.\n");
    return 0;
}
