#pragma once

#include <windows.h>
#include <wil/resource.h>

#include <atomic>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace etab {

class IpcServer {
public:
    using RequestHandler = std::function<std::string(const std::string& requestJson)>;

    IpcServer() = default;
    ~IpcServer();

    IpcServer(const IpcServer&) = delete;
    IpcServer& operator=(const IpcServer&) = delete;

    bool Start(HWND dispatchHwnd,
               UINT dispatchMsg,
               bool enableSingleInstancePipe,
               RequestHandler handler,
               DWORD dispatchTimeoutMs = 5000);
    void Stop();

    // Called from UI thread when dispatchMsg arrives.
    void ProcessPendingRequests();

    std::wstring ProcessPipeName() const;
    static std::wstring BuildProcessPipeName(DWORD pid);
    static std::wstring BuildSingleInstancePipeName();

    static bool SendCommandToPipe(const std::wstring& pipeName,
                                  const std::string& jsonLine,
                                  std::string* outResponse = nullptr,
                                  DWORD timeoutMs = 2000);
    static bool SendSingleInstanceCommand(const std::string& jsonLine,
                                          std::string* outResponse = nullptr,
                                          DWORD timeoutMs = 2000);

private:
    struct PendingRequest {
        std::string requestJson;
        std::string responseJson;
        wil::unique_event doneEvent;
    };

    void PipeListenerLoop(std::wstring pipeName);
    std::string DispatchToUiThread(const std::string& requestJson);

    HWND m_dispatchHwnd = nullptr;
    UINT m_dispatchMsg = 0;
    RequestHandler m_handler;
    DWORD m_dispatchTimeoutMs = 5000;

    HANDLE m_stopEvent = nullptr;
    std::atomic<bool> m_running{false};
    std::thread m_pidPipeThread;
    std::thread m_singlePipeThread;

    std::mutex m_queueMutex;
    std::deque<std::shared_ptr<PendingRequest>> m_queue;
};

}  // namespace etab
