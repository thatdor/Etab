# Listary.FileAppPlugin.Etab

Listary v7 integration plugin for **Etab** (`EtabMainWindow`), communicating over the per-process Named Pipe `\\.\pipe\Etab_IPC_<PID>`.

## Build

Requires either `.NET SDK` (`dotnet build`) or Visual Studio's bundled Roslyn `csc.exe` (via `build_plugin.ps1`):

```powershell
pwsh -NoProfile -ExecutionPolicy Bypass -File plugins\ListaryPlugin\build_plugin.ps1 -Config Release
```

## Install into Listary v6 (FileAppPlugin DLL)

1. Copy `Listary.FileAppPlugin.Etab.dll` (and `Listary.FileAppPlugin.dll` from `bin\Release\net48\`) into `<ListaryInstallDir>\FileAppPlugins\Listary.FileAppPlugin.Etab\` (or `%APPDATA%\Listary\Plugins\Listary.FileAppPlugin.Etab\`).
2. Optionally set `ETAB_EXE_PATH` (or place `Etab.exe` at `%LOCALAPPDATA%\Etab\Etab.exe`) if launching Etab when no window is open.
3. Restart Listary to load the plugin.

## Register in Listary v7.1+ (Custom File Manager Integration)

Listary v7.1+ (Rust rewrite) removed external `.NET` `FileAppPlugin` DLL loading and dispatches folder/file launches via `Settings["OpenFolder.Path"]` and `Settings["OpenFolder.Param"]` inside `%APPDATA%\Listary\UserProfile\Settings\Preferences.json`:

1. Close `Listary.exe` before editing `Preferences.json` (so Listary does not overwrite it on exit).
2. In `Preferences.json` under `"Settings"`, set:
   - `"OpenFolder.Path": "D:\\mycode\\Etab\\build\\release\\Etab.exe"`
   - `"OpenFolder.Param": "\"%1\""`
   *(Note: `Etab.exe` automatically detects when `"%1"` points to a file vs. a directory and opens/selects the item in its parent folder tab in the running single instance.)*
3. Restart `Listary.exe`.
