using System;
using System.Collections.Generic;
using System.Threading.Tasks;

namespace Listary.FileAppPlugin.Etab
{
    internal sealed class EtabWindow : IFileWindow, IGetFileTabs, IOpenFolder, IOpenFolderAndSelectFile
    {
        private readonly uint _pid;

        public EtabWindow(IntPtr handle, uint pid)
        {
            Handle = handle;
            _pid = pid;
        }

        public IntPtr Handle { get; }

        public async Task<IFileTab> GetCurrentTab()
        {
            var resp = await EtabIpcClient.SendAsync(_pid, new IpcCommandRequest
            {
                Cmd = "get_active_tab"
            }).ConfigureAwait(false);

            if (resp == null || !resp.Ok || resp.Id == 0)
            {
                return null;
            }
            return new EtabTab(_pid, resp.Id, resp.Path);
        }

        public async Task<IEnumerable<IFileTab>> GetTabs()
        {
            var resp = await EtabIpcClient.SendAsync(_pid, new IpcCommandRequest
            {
                Cmd = "get_all_tabs"
            }).ConfigureAwait(false);

            if (resp == null || !resp.Ok || resp.Tabs == null)
            {
                return Array.Empty<IFileTab>();
            }

            var list = new List<IFileTab>(resp.Tabs.Count);
            foreach (var tab in resp.Tabs)
            {
                if (tab != null && tab.Id != 0)
                {
                    list.Add(new EtabTab(_pid, tab.Id, tab.Path));
                }
            }
            return list;
        }

        public async Task<bool> OpenFolder(string path)
        {
            if (string.IsNullOrWhiteSpace(path))
            {
                return false;
            }

            var resp = await EtabIpcClient.SendAsync(_pid, new IpcCommandRequest
            {
                Cmd = "open_folder",
                Path = path,
                NewTab = true,
                Activate = true
            }).ConfigureAwait(false);

            return resp != null && resp.Ok;
        }

        public async Task<bool> OpenFolderAndSelectFile(string path)
        {
            if (string.IsNullOrWhiteSpace(path))
            {
                return false;
            }

            var resp = await EtabIpcClient.SendAsync(_pid, new IpcCommandRequest
            {
                Cmd = "open_and_select",
                Path = path,
                NewTab = true,
                Activate = true
            }).ConfigureAwait(false);

            return resp != null && resp.Ok;
        }
    }
}
