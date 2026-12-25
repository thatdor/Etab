#pragma once

#include "app/I18n.h"

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace etab {

#ifndef ETAB_VERSION_WSTR
#define ETAB_VERSION_WSTR L"0.3.1"
#endif
inline constexpr const wchar_t* kAppVersion = ETAB_VERSION_WSTR;

enum class BookmarkClipMode {
    Left,
    Right,
};

enum class BookmarkFolderIconStyle {
    NativeOpenFolder = 0,     // 1B: SIID_FOLDEROPEN (default)
    NativeStuffedFolder = 1,  // 1A: SIID_STUFFEDFOLDER
    NativeLibraryFolder = 2,  // 1C: FOLDERID_Libraries (imageres.dll -1023)
    OutlineOpenFolder = 3,    // 2A: Segoe MDL2 \uE838
    OutlineFolder = 4,        // 2B: Segoe MDL2 \uE8B7
    OutlineLibrary = 5,       // 2C: Segoe MDL2 \uE8F1
    NativeWithBadge = 6,      // existing: native folder + accent corner badge
};

enum class CloseLastTabBehavior {
    Exit,
    OpenDefaultTab,
    MinimizeToTray,
};

struct AppConfig {
    std::wstring default_path;
    bool show_status_bar = true;
    int max_live_tabs = 10;
    int idle_tab_hibernate_seconds = 600;
    int tray_hibernate_delay_seconds = 30;
    int closed_tab_history_limit = 32;
    int window_width = 1200;
    int window_height = 800;

    // M2 extensions
    bool show_bookmark_bar = true;
    int bookmark_max_width_dip = 140;
    BookmarkClipMode bookmark_clip_mode = BookmarkClipMode::Left;
    BookmarkFolderIconStyle bookmark_folder_icon_style = BookmarkFolderIconStyle::NativeOpenFolder;
    bool double_click_blank_go_up = true;
    bool double_click_tabbar_new_tab = true;
    bool restore_last_session = true;
    bool close_menu_on_middle_click = false;

    // M4 optional integration (default OFF)
    bool intercept_win_e = false;

    // M5 extensions
    AppLanguage language = AppLanguage::Auto;
    bool show_nav_pane = true;
    bool show_preview_pane = false;
    bool show_details_pane = false;
    bool close_to_tray = false;
    CloseLastTabBehavior close_last_tab_behavior = CloseLastTabBehavior::Exit;
    bool start_with_windows = false;
    bool activate_existing_tab_on_open = false;
    bool auto_sync_active_workspace = false;
    bool show_tab_icons = true;
    std::vector<std::pair<std::wstring, std::wstring>> address_aliases;
};

AppConfig LoadAppConfig(const std::filesystem::path& path);
bool SaveAppConfigAtomic(const std::filesystem::path& path, const AppConfig& cfg);

}  // namespace etab
