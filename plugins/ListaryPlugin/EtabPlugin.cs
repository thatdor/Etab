using System;
using System.Diagnostics;
using System.IO;
using System.Threading.Tasks;

namespace Listary.FileAppPlugin.Etab
{
    public sealed class EtabPlugin : IFileAppPlugin, IOpenFolder, IOpenFolderAndSelectFile
    {
        private IFileAppPluginHost _host;

        public bool IsOpenedFolderProvider => true;
        public bool IsQuickSwitchTarget => false;
        public bool IsSharedAcrossApplications => false;
        public SearchBarType SearchBarType => SearchBarType.Floating;

        public Task<bool> Initialize(IFileAppPluginHost host)
        {
            _host = host;
            return Task.FromResult(true);
        }

        public IFileWindow BindFileWindow(IntPtr hWnd)
        {
            if (hWnd == IntPtr.Zero)
            {
                return null;
            }
            if (!string.Equals(
                    EtabIpcClient.GetWindowClassName(hWnd),
                    EtabIpcClient.MainWindowClassName,
                    StringComparison.Ordinal))
            {
                return null;
            }

            uint pid = EtabIpcClient.GetProcessId(hWnd);
            if (pid == 0)
            {
                return null;
            }
            return new EtabWindow(hWnd, pid);
        }

        public async Task<bool> OpenFolder(string path)
        {
            if (string.IsNullOrWhiteSpace(path))
            {
                return false;
            }

            IntPtr existing = EtabIpcClient.FindWindowW(EtabIpcClient.MainWindowClassName, null);
            if (existing != IntPtr.Zero)
            {
                uint pid = EtabIpcClient.GetProcessId(existing);
                var resp = await EtabIpcClient.SendAsync(pid, new IpcCommandRequest
                {
                    Cmd = "open_folder",
                    Path = path,
                    NewTab = true,
                    Activate = true
                }).ConfigureAwait(false);
                if (resp != null && resp.Ok)
                {
                    return true;
                }
            }

            return LaunchEtabProcess($"\"{path}\"");
        }

        public async Task<bool> OpenFolderAndSelectFile(string path)
        {
            if (string.IsNullOrWhiteSpace(path))
            {
                return false;
            }

            IntPtr existing = EtabIpcClient.FindWindowW(EtabIpcClient.MainWindowClassName, null);
            if (existing != IntPtr.Zero)
            {
                uint pid = EtabIpcClient.GetProcessId(existing);
                var resp = await EtabIpcClient.SendAsync(pid, new IpcCommandRequest
                {
                    Cmd = "open_and_select",
                    Path = path,
                    NewTab = true,
                    Activate = true
                }).ConfigureAwait(false);
                if (resp != null && resp.Ok)
                {
                    return true;
                }
            }

            return LaunchEtabProcess($"/select,\"{path}\"");
        }

        private static bool LaunchEtabProcess(string arguments)
        {
            string exePath = ResolveEtabExePath();
            if (string.IsNullOrEmpty(exePath) || !File.Exists(exePath))
            {
                return false;
            }

            try
            {
                Process.Start(new ProcessStartInfo
                {
                    FileName = exePath,
                    Arguments = arguments,
                    UseShellExecute = true
                });
                return true;
            }
            catch
            {
                return false;
            }
        }

        private static string ResolveEtabExePath()
        {
            string envPath = Environment.GetEnvironmentVariable("ETAB_EXE_PATH");
            if (!string.IsNullOrWhiteSpace(envPath) && File.Exists(envPath))
            {
                return envPath;
            }

            string pluginDir = Path.GetDirectoryName(typeof(EtabPlugin).Assembly.Location) ?? string.Empty;
            string sibling = Path.Combine(pluginDir, "Etab.exe");
            if (File.Exists(sibling))
            {
                return sibling;
            }

            string localApp = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
            string installed = Path.Combine(localApp, "Etab", "Etab.exe");
            if (File.Exists(installed))
            {
                return installed;
            }

            return null;
        }
    }
}
