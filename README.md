# Etab

基于 **纯 Win32 C++20 + 微软原生 `IExplorerBrowser`** 构建的轻量级 Windows 10 多标签文件资源管理器。

---

## 核心特性

- **原生 Windows 10 文件视图内核**
  - 直接托管 `CLSID_ExplorerBrowser` / `SHELLDLL_DefView`，保留系统原生左侧导航树、右侧文件列表、缩略图、云盘同步角标、WSL（`\\wsl$`）/MTP/压缩包浏览以及完整右键扩展菜单（如 VS Code `Open with Code`、Git Bash、`Shift + 右键`）。
  - 通过 `IExplorerPaneVisibility` 裁剪多余原生工具栏与 Ribbon，避免双重菜单栏；关闭标签严格执行 `Unadvise` → `SetSite(nullptr)` → `Destroy()`，无目录句柄残留。
- **极低开销与单任务栏图标**
  - 顶部标签栏、导航栏、嵌套书签栏与右下角快速过滤浮窗均采用纯 Win32 GDI 双缓冲按需重绘，**静止状态 GPU 占用 0%**。
  - 单进程 + 单顶层 `HWND` + `PerMonitorV2` DPI 自适应，任务栏永远只保留 1 个图标；内置 LRU 后台标签休眠（`max_live_tabs`，可配置）与防抖原子会话持久化（`session.json`）。
- **Chrome / Clover 体验**
  - DWM 无边框融合标签栏（30 DIP 紧凑行高）：支持拖拽排序、左键切换、中键关闭、双击空白新建标签、右键菜单（锁定/解锁、复制路径、关闭其他、关闭右侧、重新打开已关闭标签 `Ctrl+Shift+T`）。
  - 支持直接将标签页拖放到书签栏创建快捷书签。
- **Explorer 面包屑导航栏**
  - 原生 `Segoe MDL2 Assets` 图标按钮：后退、前进、**最近访问位置下拉菜单**、上一级、刷新、**新建文件夹**（`Ctrl+Shift+N`，创建后自动进入重命名状态）、收藏星标、设置菜单。
  - 可点击任意中间层级的面包屑路径跳转；聚焦地址栏（点击或 `Ctrl+L` / `Alt+D`）自动全选并切换为纯文本编辑框，支持环境变量展开及输入 `cmd` / `powershell` 在当前目录直接唤起终端。
- **Chrome 式无限嵌套书签栏**
  - 支持多级文件夹嵌套、超出宽度自动折叠到右侧 `»` 溢出菜单、左键当前标签打开、中键后台新建标签打开。
  - 支持从文件列表拖入文件夹、书签栏横向拖拽排序、弹出菜单内纵向拖拽排序及跨文件夹拖拽移动。
  - 支持一键导入 **OneCommander** 收藏夹（自动去重）。
- **右下角“随打即找”即时搜索浮窗**
  - 在文件视图聚焦时直接打字（支持英文与中文输入法）或按 `Ctrl+F` 唤起右下角轻量过滤面板。
  - 支持空格分词多条件模糊匹配、**GB2312 汉字拼音首字母匹配**（如输入 `qdt` 匹配 `气动图.png`），并在文件列表中实时同步高亮选中项。
- **Clover 核心鼠标手感与单实例命令行路由**
  - 基于线程内 `WH_MOUSE` + UI Automation 的空白区域双击返回上一级（精确区分列表项与空白画布，兼容所有视图模式）。
  - 支持鼠标侧键（`XBUTTON1` / `XBUTTON2`）后退/前进，以及中键点击文件夹在后台新标签打开。
  - 单实例命名管道路由：外部传入目录或文件路径时，自动激活主窗口并在新标签页打开目录及定位高亮文件。
- **可选系统接管（默认关闭）**
  - 仅操作当前用户 `HKCU\Software\Classes\Folder\shell\open\command` 与 `Drive`，不修改 `HKLM`，可随时在设置中一键无痕还原。
  - 提供可选内置 `Win+E` 快捷键拦截开关，同时在 [`docs/win_e_hotkey.ahk`](docs/win_e_hotkey.ahk) 提供零钩子 AutoHotkey v2 映射脚本。

---

## 快捷键与鼠标操作

| 快捷键 / 鼠标动作 | 功能 |
| --- | --- |
| `Ctrl+T` / 双击标签栏空白处 | 新建标签页 |
| `Ctrl+W` / `Ctrl+F4` / 中键点击标签 | 关闭当前（或指定）标签页 |
| `Ctrl+Shift+T` | 恢复最近关闭的标签页 |
| `Ctrl+Tab` / `Ctrl+Shift+Tab` | 向后 / 向前切换标签页 |
| `Ctrl+1` ~ `Ctrl+8` / `Ctrl+9` | 切换到第 1~8 个 / 最后一个标签页 |
| `Ctrl+L` / `Alt+D` | 聚焦并全选地址栏 |
| `Alt+←` / `Alt+→` / `Alt+↑` | 后退 / 前进 / 返回上一级 |
| 鼠标侧键 1 / 2 | 后退 / 前进 |
| 文件区空白处双击 | 返回上一级目录 |
| 中键点击文件夹 / 书签 | 在后台新建标签页打开 |
| `F5` / `Ctrl+R` | 刷新当前目录视图 |
| `Ctrl+Shift+N` | 在当前目录新建文件夹并进入重命名 |
| `Ctrl+Shift+C` | 复制选中文件/文件夹路径（未选中则复制当前目录路径） |
| `Ctrl+Shift+B` | 显示 / 隐藏书签栏 |
| 直接键入字符 / `Ctrl+F` | 唤起右下角随打即找面板（`Enter` 打开、`Ctrl+Enter` 仅定位、`Ctrl+Shift+C` 复制路径、`Esc` 关闭） |

---

## 下载与便携使用

1. 从 [GitHub Releases](https://github.com/thatdor/Etab/releases) 下载 `Etab-0.1.0-win64.zip` 并解压到任意目录。
2. 直接运行 `Etab.exe`（配置文件 `config.json`、书签 `bookmarks.json` 与会话 `session.json` 会自动保存在可执行文件同级目录，纯便携模式）。

### 运行环境要求
- Windows 10 1903 及以上（x64）
- 如系统未安装 Visual C++ 运行库，请安装最新的 Microsoft Visual C++ Redistributable (x64)

### 命令行参数

```text
Etab.exe                          激活已有实例或恢复上次会话
Etab.exe "D:\Workspace"           在新标签页打开指定目录
Etab.exe "D:\Workspace\a.txt"     在新标签页打开父目录并自动选中目标文件
Etab.exe /select,"D:\a.txt"       同上，显式定位选中文件
Etab.exe --new-instance           强制启动独立新窗口实例
```

---

## 从源码构建

### 构建环境
- Windows 10 / 11 SDK（`10.0.22621+` 或 `10.0.26100+`）
- Visual Studio 2022 / 2026（MSVC x64 C++20 工具链、CMake 3.24+、Ninja）
- 构建脚本会在首次 configure 时通过 CMake `FetchContent` 自动拉取 `microsoft/wil` 与 `nlohmann/json`

### 编译与测试

```powershell
# 编译 Release 版本（输出位于 build\release\Etab.exe）
.\build.ps1 -Config Release

# 编译 Debug 版本（输出位于 build\debug\Etab.exe）
.\build.ps1 -Config Debug

# 运行集成测试套件
.\build\release\etab_m1_test.exe
.\build\release\etab_m2_test.exe
.\build\release\etab_m3_test.exe
.\build\release\etab_m4_test.exe
```

---

## 目录结构

| 路径 | 说明 |
| --- | --- |
| `src/app/` | 程序入口、单实例与命令行解析、配置/会话/书签持久化 |
| `src/shell/` | `TabSession`、`IExplorerBrowser` 宿主站点、PIDL 工具与异步图标缓存 |
| `src/ui/` | 主窗口（DWM/DPI）、标签栏、面包屑导航栏、嵌套书签栏、随打即找浮窗、设置页 |
| `src/input/` | 快捷键路由仲裁与线程级空白双击/侧键鼠标钩子 |
| `src/ipc/` | Named Pipe 单实例与外部定位指令服务 |
| `src/integration/` | 可选 `HKCU` 默认文件夹接管与 `Win+E` 钩子封装 |
| `plugins/ListaryPlugin/` | 面向 Listary v6 的 C# 插件桥接源码（`Listary.FileAppPlugin`） |
| `resources/` | 应用图标（`etab.ico`）、Win32 资源脚本与 `PerMonitorV2` 清单 |
| `tests/` | M1–M4 自动化冒烟、IPC、UI 与 50 标签压测套件 |
| `docs/` | 辅助脚本（如 `win_e_hotkey.ahk`） |
