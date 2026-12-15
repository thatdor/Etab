using System.Threading.Tasks;

namespace Listary.FileAppPlugin.Etab
{
    internal sealed class EtabTab : IFileTab, IGetFolder, IOpenFolder, IOpenFolderAndSelectFile
    {
        private readonly uint _pid;
        private readonly ulong _tabId;
        private string _cachedPath;

        public EtabTab(uint pid, ulong tabId, string cachedPath)
        {
            _pid = pid;
            _tabId = tabId;
            _cachedPath = cachedPath ?? string.Empty;
        }

        public Task<string> GetCurrentFolder()
        {
            return Task.FromResult(_cachedPath);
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
                TabId = _tabId,
                Activate = true
            }).ConfigureAwait(false);

            if (resp != null && resp.Ok)
            {
                _cachedPath = path;
                return true;
            }
            return false;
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
                TabId = _tabId,
                Activate = true
            }).ConfigureAwait(false);

            return resp != null && resp.Ok;
        }
    }
}
