# Listary.FileAppPlugin.Etab

Listary v7 integration plugin for **Etab** (`EtabMainWindow`), communicating over the per-process Named Pipe `\\.\pipe\Etab_IPC_<PID>`.

## Build

Requires either `.NET SDK` (`dotnet build`) or Visual Studio's bundled Roslyn `csc.exe` (via `build_plugin.ps1`):

```powershell
pwsh -NoProfile -ExecutionPolicy Bypass -File plugins\ListaryPlugin\build_plugin.ps1 -Config Release
```

## Install into Listary v7

1. Copy `Listary.FileAppPlugin.Etab.dll` (from `bin\Release\net48\`) into a subfolder under Listary's plugin folder (e.g., `%APPDATA%\Listary\Plugins\Listary.FileAppPlugin.Etab\` or `<ListaryInstallDir>\Plugins\Listary.FileAppPlugin.Etab\`).
2. Optionally set `ETAB_EXE_PATH` (or place `Etab.exe` at `%LOCALAPPDATA%\Etab\Etab.exe`) if launching Etab when no window is open.
3. Restart Listary to load the plugin.
