cmake_minimum_required(VERSION 3.24)
project(Etab VERSION 0.3.1 LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)

set(WIL_BUILD_PACKAGING OFF CACHE BOOL "" FORCE)
set(WIL_BUILD_TESTS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
  wil
  URL https://github.com/microsoft/wil/archive/refs/tags/v1.0.260126.7.tar.gz
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)

set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
  nlohmann_json
  URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)

FetchContent_MakeAvailable(wil nlohmann_json)

add_library(etab_core STATIC
  src/app/TextUtils.cpp
  src/app/AtomicFile.cpp
  src/app/AppConfig.cpp
  src/app/I18n.cpp
  src/app/SessionStore.cpp
  src/app/BookmarkModel.cpp
  src/app/SingleInstance.cpp
  src/shell/PidlUtils.cpp
  src/shell/IconCache.cpp
  src/shell/FileOps.cpp
  src/shell/ExplorerSite.cpp
  src/shell/TabSession.cpp
  src/search/PinyinIndex.cpp
  src/search/EverythingClient.cpp
  src/search/FolderSizeCalculator.cpp
  src/ui/Theme.cpp
  src/ui/TabStrip.cpp
  src/ui/AddressAutocomplete.cpp
  src/ui/NavBar.cpp
  src/ui/InputDialog.cpp
  src/ui/SettingsDialog.cpp
  src/ui/BookmarkPopupMenu.cpp
  src/ui/BookmarkBar.cpp
  src/ui/FolderSizePanel.cpp
  src/ui/QuickSearchOverlay.cpp
  src/ui/CommandPaletteOverlay.cpp
  src/ui/MainWindow.cpp
  src/input/AcceleratorRouter.cpp
  src/input/MouseHookManager.cpp
  src/ipc/IpcServer.cpp
  src/integration/ExplorerIntegration.cpp
  src/integration/TrayIconManager.cpp
  src/integration/WinEHook.cpp
)

target_include_directories(etab_core PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${CMAKE_CURRENT_SOURCE_DIR}/resources
)

target_compile_definitions(etab_core PUBLIC
  UNICODE
  _UNICODE
  WIN32_LEAN_AND_MEAN
  NOMINMAX
  _WIN32_WINNT=0x0A00
  NTDDI_VERSION=0x0A000007
  ETAB_VERSION_WSTR=L"${PROJECT_VERSION}"
)

if(MSVC)
  target_compile_options(etab_core PUBLIC
    /W4
    /permissive-
    /utf-8
    /EHsc
    /Zc:__cplusplus
  )
endif()

target_link_libraries(etab_core PUBLIC
  WIL::WIL
  nlohmann_json::nlohmann_json
  ole32
  oleaut32
  shell32
  shlwapi
  uuid
  comctl32
  uxtheme
  dwmapi
  propsys
  gdi32
  user32
  advapi32
  uiautomationcore
)

add_executable(Etab WIN32
  src/app/main.cpp
  resources/app.manifest
  resources/etab.rc
)
target_link_libraries(Etab PRIVATE etab_core)

add_executable(etab_m1_test
  tests/m1_smoke_test.cpp
  resources/app.manifest
)
target_link_libraries(etab_m1_test PRIVATE etab_core)

add_executable(etab_m2_test
  tests/m2_smoke_test.cpp
  resources/app.manifest
  resources/etab.rc
)
target_link_libraries(etab_m2_test PRIVATE etab_core)

add_executable(etab_m3_test
  tests/m3_ipc_test.cpp
  resources/app.manifest
)
target_link_libraries(etab_m3_test PRIVATE etab_core)

add_executable(etab_m4_test
  tests/m4_integration_test.cpp
  resources/app.manifest
)
target_link_libraries(etab_m4_test PRIVATE etab_core psapi)

add_executable(etab_m5_test
  tests/m5_features_test.cpp
  resources/app.manifest
  resources/etab.rc
)
target_link_libraries(etab_m5_test PRIVATE etab_core)

add_executable(etab_m6_test
  tests/m6_perf_polish_test.cpp
  resources/app.manifest
  resources/etab.rc
)
target_link_libraries(etab_m6_test PRIVATE etab_core psapi)
