using System;
using System.Collections.Generic;
using System.IO;
using System.IO.Pipes;
using System.Runtime.InteropServices;
using System.Runtime.Serialization;
using System.Runtime.Serialization.Json;
using System.Text;
using System.Threading.Tasks;

namespace Listary.FileAppPlugin.Etab
{
    [DataContract]
    internal sealed class IpcCommandRequest
    {
        [DataMember(Name = "cmd")]
        public string Cmd { get; set; }

        [DataMember(Name = "path", EmitDefaultValue = false)]
        public string Path { get; set; }

        [DataMember(Name = "new_tab", EmitDefaultValue = false)]
        public bool NewTab { get; set; }

        [DataMember(Name = "tab_id", EmitDefaultValue = false)]
        public ulong TabId { get; set; }

        [DataMember(Name = "activate", EmitDefaultValue = false)]
        public bool Activate { get; set; }
    }

    [DataContract]
    internal sealed class IpcTabInfo
    {
        [DataMember(Name = "id")]
        public ulong Id { get; set; }

        [DataMember(Name = "path")]
        public string Path { get; set; }

        [DataMember(Name = "title")]
        public string Title { get; set; }

        [DataMember(Name = "pinned")]
        public bool Pinned { get; set; }
    }

    [DataContract]
    internal sealed class IpcResponse
    {
        [DataMember(Name = "ok")]
        public bool Ok { get; set; }

        [DataMember(Name = "error")]
        public string Error { get; set; }

        [DataMember(Name = "id")]
        public ulong Id { get; set; }

        [DataMember(Name = "path")]
        public string Path { get; set; }

        [DataMember(Name = "title")]
        public string Title { get; set; }

        [DataMember(Name = "active_index")]
        public int ActiveIndex { get; set; }

        [DataMember(Name = "tabs")]
        public List<IpcTabInfo> Tabs { get; set; }
    }

    internal static class EtabIpcClient
    {
        public const string MainWindowClassName = "EtabMainWindow";
        private static readonly UTF8Encoding Utf8NoBom = new UTF8Encoding(false);

        [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern int GetClassNameW(IntPtr hWnd, StringBuilder lpClassName, int nMaxCount);

        [DllImport("user32.dll", SetLastError = true)]
        private static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint lpdwProcessId);

        [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        public static extern IntPtr FindWindowW(string lpClassName, string lpWindowName);

        public static string GetWindowClassName(IntPtr hWnd)
        {
            if (hWnd == IntPtr.Zero) return string.Empty;
            var sb = new StringBuilder(128);
            int len = GetClassNameW(hWnd, sb, sb.Capacity);
            return len > 0 ? sb.ToString(0, len) : string.Empty;
        }

        public static uint GetProcessId(IntPtr hWnd)
        {
            if (hWnd == IntPtr.Zero) return 0;
            GetWindowThreadProcessId(hWnd, out uint pid);
            return pid;
        }

        public static async Task<IpcResponse> SendAsync(uint pid, IpcCommandRequest request, int timeoutMs = 1500)
        {
            if (pid == 0 || request == null)
            {
                return null;
            }

            string pipeName = $"Etab_IPC_{pid}";
            string jsonReq = SerializeJson(request) + "\n";

            try
            {
                using var client = new NamedPipeClientStream(".", pipeName, PipeDirection.InOut, PipeOptions.Asynchronous);
                await client.ConnectAsync(timeoutMs).ConfigureAwait(false);

                byte[] reqBytes = Utf8NoBom.GetBytes(jsonReq);
                await client.WriteAsync(reqBytes, 0, reqBytes.Length).ConfigureAwait(false);
                await client.FlushAsync().ConfigureAwait(false);

                using var reader = new StreamReader(client, Utf8NoBom, false, 4096, true);
                string line = await reader.ReadLineAsync().ConfigureAwait(false);
                if (string.IsNullOrWhiteSpace(line))
                {
                    return null;
                }

                return DeserializeJson<IpcResponse>(line);
            }
            catch
            {
                return null;
            }
        }

        private static string SerializeJson<T>(T value)
        {
            var serializer = new DataContractJsonSerializer(typeof(T));
            using var ms = new MemoryStream();
            serializer.WriteObject(ms, value);
            return Utf8NoBom.GetString(ms.ToArray());
        }

        private static T DeserializeJson<T>(string json)
        {
            var serializer = new DataContractJsonSerializer(typeof(T));
            using var ms = new MemoryStream(Utf8NoBom.GetBytes(json));
            return (T)serializer.ReadObject(ms);
        }
    }
}
