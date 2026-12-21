# Etab

基于 **纯 Win32 C++20 + 微软原生 `IExplorerBrowser`** 构建的轻量级 Windows 10/11 多标签文件资源管理器。

---

## 核心特性

- **原生 Windows 文件视图内核**
  - 直接托管 `CLSID_ExplorerBrowser` / `SHELLDLL_DefView`，保留系统原生左侧导航树、右侧文件列表、缩略图、云盘同步角标、WSL（`\\wsl$`）/MTP/压缩包浏览以及完整右键扩展菜单（如 VS Code `Open with Code`、Git Bash、`Shift + 右键`）。
  - 通过 `IExplorerPaneVisibility` 裁剪多余工具栏与 Ribbon，支持**按需即时切换**左侧导航窗格（`Ctrl+Shift+E`）、预览窗格（`Alt+P`）、详细信息窗格（`Alt+Shift+P`）与底部状态栏；关闭标签严格执行 `Unadvise` → `SetSite(nullptr)` → `Destroy()`，无目录句柄残留。
- **极低开销与单任务栏图标**
  - 顶部标签栏、导航栏、嵌套书签栏、命令面板与右下角快速过滤浮窗均采用纯 Win32 GDI 双缓冲按需重绘，**静止状态 GPU 占用 0%**。
  - 单进程 + 单顶层 `HWND` + `PerMonitorV2` DPI 自适应，支持 Windows 11 贴靠布局（Snap Layouts）；内置 LRU 后台标签休眠（`max_live_tabs`，可配置）、`IconCache` LRU 图标缓存与常驻后台防抖原子会话持久化（`session.json`）。
- **原生浅色界面与中英双语（i18n）**
  - 统一原生浅色 `ThemePalette` 视觉风格，与系统 `IExplorerBrowser` 视图浑然一体。
  - 支持自动跟随系统 / 简体中文 / English 界面切换。
- **Chrome / Clover 体验与双栏分屏**
  - DWM 无边框融合标签栏（30 DIP 紧凑行高）：**按标题动态调整宽度**（最小仅需容纳标签名），可在设置中开关**标签页标题图标**；支持拖拽排序、溢出滚轮滑动与 `v` 标签下拉菜单、完整路径 Tooltip、左键切换、中键关闭、双击空白新建标签、标签复制（`Ctrl+Shift+K`）、自定义别名与标签色条、拖拽分离为独立窗口或合并到其他 Etab 窗口。
  - **双栏分屏视图（`F3` / `F6`）**：单窗口内左右并排浏览两个独立标签组，左右共用最左侧导航侧边栏，支持拖拽分隔条调节比例及点击任意一侧立即激活。
  - **跨标签与书签文件拖拽**：拖动文件悬停标签页 450ms 自动切换标签，直接松手拖入标签或书签目录执行原生 `IFileOperation` 移动/复制（同卷默认移动、跨卷默认复制，支持 `Ctrl`/`Shift` 修饰）。
  - **工作区（Workspaces）**：一键保存与切换多组标签页与分屏会话配置（`workspaces.json`）。
- **Explorer 面包屑导航栏与命令扩展**
  - 原生 `Segoe MDL2 Assets` 图标按钮：后退、前进、最近访问位置下拉菜单、上一级、刷新、新建文件夹（`Ctrl+Shift+N`）、**当前标签子目录大小统计（`Alt+Shift+Z`）**、双栏分屏、收藏星标、设置菜单。
  - **仅对当前标签生效的递归子目录大小面板**：多线程后台计算各子目录占用字节数与占比条，切走标签页或关闭开关即自动取消与隐藏。
  - 可点击面包屑路径跳转（支持中键点击面包屑 / 后退 / 前进 / 上一级在后台新标签打开）及 `>` 分隔符同级子目录菜单；编辑框支持内置 `/` 与 `\` 路径预览自动补全（含中文拼音首字母与超大目录前缀回退）、环境变量展开，以及输入 `cmd` / `powershell` / `pwsh` / `wt` / `code` / `wsl` / `bash`（含参数与 `config.json` 自定义 `address_aliases`）在当前目录唤起终端或编辑器。
- **Chrome 式无限嵌套书签栏**
  - 以**文件夹图标 vs 书签丝带图标**清晰区分目录与书签（不再显示多余的下拉倒三角）；支持多级文件夹嵌套、超出宽度自动折叠到右侧 `»` 溢出菜单、左键当前标签打开、中键后台新建标签打开。
  - 支持从文件列表拖入文件夹创建书签、拖拽文件到书签直接拷贝/移动、书签栏横向拖拽排序、弹出菜单内纵向拖拽排序及跨文件夹拖拽移动。
- **全局快速跳转 / 命令面板与“随打即找”深层搜索**
  - **`Ctrl+P` / `Ctrl+Shift+P` 全局命令面板**：极速检索所有打开的标签、书签、最近访问位置与工作区；输入 `>` 切换至命令模式执行各类操作。
  - **右下角“随打即找”浮窗**：文件视图聚焦直接打字或按 `Ctrl+F` 唤起，支持空格分词、**简繁中文拼音首字母与全拼匹配**、命中字符高亮以及超大目录分批加载。
  - **Everything / 子目录深层搜索**：按 `Ctrl+Shift+F` 或在搜索框输入 `/`（或 `ev:`）触发，本机运行 Everything 时优先通过 `WM_COPYDATA` IPC 毫秒级检索，未运行时自动回退为可取消的局部递归搜索。
- **Clover 鼠标手感、单实例路由与系统托盘常驻**
  - 线程内 `WH_MOUSE` + UI Automation：精确判定空白双击返回上一级、鼠标侧键（`XBUTTON1`/`XBUTTON2`）后退/前进、中键点击文件夹/盘符/本地化目录后台新标签打开。
  - 支持**关闭窗口最小化到系统托盘**、关闭最后一个标签行为配置（退出 / 打开默认页 / 最小化到托盘）及**开机自动启动（HKCU Run）**；搭配可选 `HKCU` 默认文件夹接管与 `Win+E` 拦截开关实现 0ms 秒开。

---

## 快捷键与鼠标操作

| 快捷键 / 鼠标动作 | 功能 |
| --- | --- |
| `Ctrl+T` / 双击标签栏空白处 | 新建标签页 |
| `Ctrl+Shift+K` | 复制当前标签页 |
| `Ctrl+W` / `Ctrl+F4` / 中键点击标签 | 关闭当前（或指定）标签页 |
| `Ctrl+Shift+T` | 恢复最近关闭的标签页 |
| `Ctrl+Tab` / `Ctrl+Shift+Tab` | 向后 / 向前切换标签页 |
| `Ctrl+1` ~ `Ctrl+8` / `Ctrl+9` | 切换到第 1~8 个 / 最后一个标签页 |
| `F3` / `F6` | 开启或关闭双栏分屏视图 / 切换左右活动分屏 |
| `Alt+Shift+Z` | 开关当前标签页子目录大小递归计算面板 |
| `Alt+Shift+C` / `M` / `S` / `X` / `O` | 双栏快捷操作：复制 / 移动选中项到对侧栏 / 同步目录 / 互换左右栏 / 在对侧栏打开 |
| `Ctrl+P` / `Ctrl+Shift+P` | 打开全局快速跳转 / 命令面板 |
| `Ctrl+Q` | 退出 Etab（即使开启关闭到托盘也会直接退出） |
| `Ctrl+L` / `Alt+D` | 聚焦并全选地址栏 |
| `Alt+←` / `Alt+→` / `Alt+↑` | 后退 / 前进 / 返回上一级 |
| `Alt+P` / `Alt+Shift+P` / `Ctrl+Shift+E` | 切换预览窗格 / 详细信息窗格 / 左侧导航窗格 |
| 鼠标侧键 1 / 2 | 后退 / 前进 |
| 文件区空白处双击 | 返回上一级目录 |
| 中键点击文件夹 / 盘符 / 书签 | 在后台新建标签页打开 |
| 拖拽文件到标签页或书签 | 悬停 450ms 自动切页 / 直接移动或复制文件 |
| `F5` / `Ctrl+R` | 刷新当前目录视图 |
| `Ctrl+Shift+N` | 在当前目录新建文件夹并进入重命名 |
| `Ctrl+Shift+C` | 复制选中文件/文件夹路径（未选中则复制当前目录路径） |
| `Ctrl+Shift+B` | 显示 / 隐藏书签栏 |
| 直接键入字符 / `Ctrl+F` | 唤起右下角随打即找面板（`Enter` 打开、`Ctrl+Enter` 仅定位、`Ctrl+Shift+C` 复制路径、`Esc` 关闭） |
| `Ctrl+Shift+F` 或搜索框输入 `/` | 切换至 Everything / 当前子树深层搜索 |

---

## 下载与便携使用

1. 从 [GitHub Releases](https://github.com/thatdor/Etab/releases) 下载发行压缩包并解压到任意目录。
2. 直接运行 `Etab.exe`（配置文件 `config.json`、书签 `bookmarks.json`、工作区 `workspaces.json` 与会话 `session.json` 会自动保存在可执行文件同级目录，纯便携模式）。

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
.\build\release\etab_m5_test.exe
.\build\release\etab_m6_test.exe
```

---

## 目录结构

| 路径 | 说明 |
| --- | --- |
| `src/app/` | 程序入口、单实例与命令行解析、i18n、配置/会话/工作区/书签持久化 |
| `src/shell/` | `TabSession`、`IExplorerBrowser` 宿主站点、`FileOps`、PIDL 工具与 LRU 异步图标缓存 |
| `src/search/` | 简繁全拼/首字母模糊匹配引擎（`PinyinIndex`）与 Everything IPC / 递归搜索 |
| `src/ui/` | 主窗口（DWM/DPI/双栏/Snap）、主题调色板、标签栏、面包屑导航栏、嵌套书签栏、随打即找浮窗、全局命令面板、设置页 |
| `src/input/` | 快捷键路由仲裁与线程级空白双击/侧键鼠标钩子 |
| `src/ipc/` | Named Pipe 单实例与外部定位指令服务 |
| `src/integration/` | 可选 `HKCU` 默认文件夹接管、开机自启、`Win+E` 钩子与系统托盘管理 |
| `plugins/ListaryPlugin/` | 面向 Listary v6 的 C# 插件桥接源码（`Listary.FileAppPlugin`） |
| `resources/` | 应用图标（`etab.ico`）、Win32 资源脚本与 `PerMonitorV2` 清单 |
| `tests/` | M1–M6 自动化冒烟、IPC、UI、新特性与 50 标签压测套件 |
| `docs/` | 辅助脚本（如 `win_e_hotkey.ahk`） |
| `.github/workflows/` | GitHub Actions 自动构建与测试 CI 配置 |
