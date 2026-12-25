#include "app/AppConfig.h"

#include "app/AtomicFile.h"
#include "app/TextUtils.h"

#include <windows.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <string>

namespace etab {
namespace {

const char* LanguageToStr(AppLanguage lang) noexcept {
    switch (lang) {
    case AppLanguage::ZhCn:
        return "zh-cn";
    case AppLanguage::EnUs:
        return "en-us";
    case AppLanguage::Auto:
    default:
        return "auto";
    }
}

AppLanguage StrToLanguage(const std::string& s) noexcept {
    if (s == "zh-cn") return AppLanguage::ZhCn;
    if (s == "en-us") return AppLanguage::EnUs;
    return AppLanguage::Auto;
}

const char* CloseLastTabToStr(CloseLastTabBehavior b) noexcept {
    switch (b) {
    case CloseLastTabBehavior::OpenDefaultTab:
        return "default_tab";
    case CloseLastTabBehavior::MinimizeToTray:
        return "tray";
    case CloseLastTabBehavior::Exit:
    default:
        return "exit";
    }
}

CloseLastTabBehavior StrToCloseLastTab(const std::string& s) noexcept {
    if (s == "default_tab") return CloseLastTabBehavior::OpenDefaultTab;
    if (s == "tray") return CloseLastTabBehavior::MinimizeToTray;
    return CloseLastTabBehavior::Exit;
}

const char* BookmarkFolderIconStyleToStr(BookmarkFolderIconStyle style) noexcept {
    switch (style) {
    case BookmarkFolderIconStyle::NativeStuffedFolder:
        return "native_stuffed";
    case BookmarkFolderIconStyle::NativeLibraryFolder:
        return "native_library";
    case BookmarkFolderIconStyle::OutlineOpenFolder:
        return "outline_open";
    case BookmarkFolderIconStyle::OutlineFolder:
        return "outline_folder";
    case BookmarkFolderIconStyle::OutlineLibrary:
        return "outline_library";
    case BookmarkFolderIconStyle::NativeWithBadge:
        return "badge";
    case BookmarkFolderIconStyle::NativeOpenFolder:
    default:
        return "native_open";
    }
}

BookmarkFolderIconStyle StrToBookmarkFolderIconStyle(const std::string& s) noexcept {
    if (s == "native_stuffed") return BookmarkFolderIconStyle::NativeStuffedFolder;
    if (s == "native_library") return BookmarkFolderIconStyle::NativeLibraryFolder;
    if (s == "outline_open" || s == "outline") return BookmarkFolderIconStyle::OutlineOpenFolder;
    if (s == "outline_folder") return BookmarkFolderIconStyle::OutlineFolder;
    if (s == "outline_library") return BookmarkFolderIconStyle::OutlineLibrary;
    if (s == "badge") return BookmarkFolderIconStyle::NativeWithBadge;
    return BookmarkFolderIconStyle::NativeOpenFolder;
}

}  // namespace

AppConfig LoadAppConfig(const std::filesystem::path& path) {
    AppConfig cfg;
    std::string content;
    if (!ReadFileToString(path, &content) || content.empty()) {
        return cfg;
    }

    try {
        const auto j = nlohmann::json::parse(content);
        if (!j.is_object()) {
            return cfg;
        }
        if (auto it = j.find("default_path"); it != j.end() && it->is_string()) {
            cfg.default_path = Utf8ToWide(it->get<std::string>());
        }
        if (auto it = j.find("show_status_bar"); it != j.end() && it->is_boolean()) {
            cfg.show_status_bar = it->get<bool>();
        }
        if (auto it = j.find("max_live_tabs"); it != j.end() && it->is_number_integer()) {
            cfg.max_live_tabs = std::max(0, it->get<int>());
        }
        if (auto it = j.find("idle_tab_hibernate_seconds"); it != j.end() && it->is_number_integer()) {
            cfg.idle_tab_hibernate_seconds = std::clamp(it->get<int>(), 0, 86400);
        }
        if (auto it = j.find("tray_hibernate_delay_seconds"); it != j.end() && it->is_number_integer()) {
            cfg.tray_hibernate_delay_seconds = std::clamp(it->get<int>(), -1, 3600);
        }
        if (auto it = j.find("closed_tab_history_limit");
            it != j.end() && it->is_number_integer()) {
            cfg.closed_tab_history_limit = std::clamp(it->get<int>(), 0, 256);
        }
        if (auto it = j.find("window_width"); it != j.end() && it->is_number_integer()) {
            cfg.window_width = std::clamp(it->get<int>(), 480, 7680);
        }
        if (auto it = j.find("window_height"); it != j.end() && it->is_number_integer()) {
            cfg.window_height = std::clamp(it->get<int>(), 360, 4320);
        }
        if (auto it = j.find("show_bookmark_bar"); it != j.end() && it->is_boolean()) {
            cfg.show_bookmark_bar = it->get<bool>();
        }
        if (auto it = j.find("bookmark_max_width_dip"); it != j.end() && it->is_number_integer()) {
            cfg.bookmark_max_width_dip = std::clamp(it->get<int>(), 40, 400);
        }
        if (auto it = j.find("bookmark_clip_mode"); it != j.end() && it->is_string()) {
            const std::string mode = it->get<std::string>();
            cfg.bookmark_clip_mode = (mode == "right") ? BookmarkClipMode::Right : BookmarkClipMode::Left;
        }
        if (auto it = j.find("bookmark_folder_icon_style"); it != j.end() && it->is_string()) {
            cfg.bookmark_folder_icon_style = StrToBookmarkFolderIconStyle(it->get<std::string>());
        }
        if (auto it = j.find("double_click_blank_go_up"); it != j.end() && it->is_boolean()) {
            cfg.double_click_blank_go_up = it->get<bool>();
        }
        if (auto it = j.find("double_click_tabbar_new_tab"); it != j.end() && it->is_boolean()) {
            cfg.double_click_tabbar_new_tab = it->get<bool>();
        }
        if (auto it = j.find("restore_last_session"); it != j.end() && it->is_boolean()) {
            cfg.restore_last_session = it->get<bool>();
        }
        if (auto it = j.find("close_menu_on_middle_click"); it != j.end() && it->is_boolean()) {
            cfg.close_menu_on_middle_click = it->get<bool>();
        }
        if (auto it = j.find("intercept_win_e"); it != j.end() && it->is_boolean()) {
            cfg.intercept_win_e = it->get<bool>();
        }
        if (auto it = j.find("language"); it != j.end() && it->is_string()) {
            cfg.language = StrToLanguage(it->get<std::string>());
        }
        if (auto it = j.find("show_nav_pane"); it != j.end() && it->is_boolean()) {
            cfg.show_nav_pane = it->get<bool>();
        }
        if (auto it = j.find("show_preview_pane"); it != j.end() && it->is_boolean()) {
            cfg.show_preview_pane = it->get<bool>();
        }
        if (auto it = j.find("show_details_pane"); it != j.end() && it->is_boolean()) {
            cfg.show_details_pane = it->get<bool>();
        }
        if (auto it = j.find("close_to_tray"); it != j.end() && it->is_boolean()) {
            cfg.close_to_tray = it->get<bool>();
        }
        if (auto it = j.find("close_last_tab_behavior"); it != j.end() && it->is_string()) {
            cfg.close_last_tab_behavior = StrToCloseLastTab(it->get<std::string>());
        }
        if (auto it = j.find("start_with_windows"); it != j.end() && it->is_boolean()) {
            cfg.start_with_windows = it->get<bool>();
        }
        if (auto it = j.find("activate_existing_tab_on_open"); it != j.end() && it->is_boolean()) {
            cfg.activate_existing_tab_on_open = it->get<bool>();
        }
        if (auto it = j.find("auto_sync_active_workspace"); it != j.end() && it->is_boolean()) {
            cfg.auto_sync_active_workspace = it->get<bool>();
        }
        if (auto it = j.find("show_tab_icons"); it != j.end() && it->is_boolean()) {
            cfg.show_tab_icons = it->get<bool>();
        }
        if (auto it = j.find("address_aliases"); it != j.end() && it->is_object()) {
            for (const auto& [k, v] : it->items()) {
                if (!k.empty() && v.is_string()) {
                    cfg.address_aliases.emplace_back(Utf8ToWide(k), Utf8ToWide(v.get<std::string>()));
                }
            }
        }
    } catch (...) {
        BackupCorruptFile(path);
        return AppConfig{};
    }

    return cfg;
}

bool SaveAppConfigAtomic(const std::filesystem::path& path, const AppConfig& cfg) {
    nlohmann::json aliasesJson = nlohmann::json::object();
    for (const auto& [k, v] : cfg.address_aliases) {
        if (!k.empty() && !v.empty()) {
            aliasesJson[WideToUtf8(k)] = WideToUtf8(v);
        }
    }

    nlohmann::json j = {
        {"default_path", WideToUtf8(cfg.default_path)},
        {"show_status_bar", cfg.show_status_bar},
        {"max_live_tabs", cfg.max_live_tabs},
        {"idle_tab_hibernate_seconds", cfg.idle_tab_hibernate_seconds},
        {"tray_hibernate_delay_seconds", cfg.tray_hibernate_delay_seconds},
        {"closed_tab_history_limit", cfg.closed_tab_history_limit},
        {"window_width", cfg.window_width},
        {"window_height", cfg.window_height},
        {"show_bookmark_bar", cfg.show_bookmark_bar},
        {"bookmark_max_width_dip", cfg.bookmark_max_width_dip},
        {"bookmark_clip_mode", cfg.bookmark_clip_mode == BookmarkClipMode::Right ? "right" : "left"},
        {"bookmark_folder_icon_style", BookmarkFolderIconStyleToStr(cfg.bookmark_folder_icon_style)},
        {"double_click_blank_go_up", cfg.double_click_blank_go_up},
        {"double_click_tabbar_new_tab", cfg.double_click_tabbar_new_tab},
        {"restore_last_session", cfg.restore_last_session},
        {"close_menu_on_middle_click", cfg.close_menu_on_middle_click},
        {"intercept_win_e", cfg.intercept_win_e},
        {"language", LanguageToStr(cfg.language)},
        {"show_nav_pane", cfg.show_nav_pane},
        {"show_preview_pane", cfg.show_preview_pane},
        {"show_details_pane", cfg.show_details_pane},
        {"close_to_tray", cfg.close_to_tray},
        {"close_last_tab_behavior", CloseLastTabToStr(cfg.close_last_tab_behavior)},
        {"start_with_windows", cfg.start_with_windows},
        {"activate_existing_tab_on_open", cfg.activate_existing_tab_on_open},
        {"auto_sync_active_workspace", cfg.auto_sync_active_workspace},
        {"show_tab_icons", cfg.show_tab_icons},
        {"address_aliases", std::move(aliasesJson)},
    };
    const std::string data = j.dump(2) + "\n";
    return WriteStringAtomic(path, data);
}

}  // namespace etab
