#include "ipc/IpcServer.h"

#include <algorithm>

namespace etab {
namespace {

constexpr DWORD kMaxRequestBytes = 64 * 1024;

}  // namespace

IpcServer::~IpcServer() {
    Stop();
}

std::wstring IpcServer::BuildProcessPipeName(DWORD pid) {
    return L"\\\\.\\pipe\\Etab_IPC_" + std::to_wstring(pid);
}

std::wstring IpcServer::BuildSingleInstancePipeName() {
    DWORD sessionId = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &sessionId);
    return L"\\\\.\\pipe\\Etab_SingleInstance_" + std::to_wstring(sessionId);
}

std::wstring IpcServer::ProcessPipeName() const {
    return BuildProcessPipeName(GetCurrentProcessId());
}

bool IpcServer::Start(HWND dispatchHwnd,
                      UINT dispatchMsg,
                      bool enableSingleInstancePipe,
                      RequestHandler handler,
                      DWORD dispatchTimeoutMs) {
    Stop();

    if (!dispatchHwnd || !IsWindow(dispatchHwnd) || !handler) {
        return false;
    }

    m_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!m_stopEvent) {
        return false;
    }

    m_dispatchHwnd = dispatchHwnd;
    m_dispatchMsg = dispatchMsg;
    m_handler = std::move(handler);
    m_dispatchTimeoutMs = std::max<DWORD>(50, dispatchTimeoutMs);
    m_running.store(true, std::memory_order_release);

    const std::wstring pidPipe = BuildProcessPipeName(GetCurrentProcessId());
    m_pidPipeThread = std::thread([this, pidPipe]() { PipeListenerLoop(pidPipe); });

    if (enableSingleInstancePipe) {
        const std::wstring siPipe = BuildSingleInstancePipeName();
        m_singlePipeThread = std::thread([this, siPipe]() { PipeListenerLoop(siPipe); });
    }

    return true;
}

void IpcServer::Stop() {
    m_running.store(false, std::memory_order_release);
    if (m_stopEvent) {
        SetEvent(m_stopEvent);
    }

    {
        std::lock_guard<std::mutex> lock(m_queueMutex);
        while (!m_queue.empty()) {
            auto req = std::move(m_queue.front());
            m_queue.pop_front();
            if (req) {
                req->responseJson = R"({"ok":false,"error":"shutting_down"})";
                if (req->doneEvent.is_valid()) {
                    req->doneEvent.SetEvent();
                }
            }
        }
    }

    if (m_pidPipeThread.joinable()) {
        m_pidPipeThread.join();
    }
    if (m_singlePipeThread.joinable()) {
        m_singlePipeThread.join();
    }

    if (m_stopEvent) {
        CloseHandle(m_stopEvent);
        m_stopEvent = nullptr;
    }
    m_dispatchHwnd = nullptr;
    m_dispatchMsg = 0;
    m_handler = nullptr;
}

void IpcServer::ProcessPendingRequests() {
    for (;;) {
        std::shared_ptr<PendingRequest> req;
        {
            std::lock_guard<std::mutex> lock(m_queueMutex);
            if (m_queue.empty()) {
                break;
            }
            req = std::move(m_queue.front());
            m_queue.pop_front();
        }

        if (!req) {
            continue;
        }
        if (m_handler && m_running.load(std::memory_order_acquire)) {
            try {
                req->responseJson = m_handler(req->requestJson);
            } catch (...) {
                req->responseJson = R"({"ok":false,"error":"handler_exception"})";
            }
        } else {
            req->responseJson = R"({"ok":false,"error":"unavailable"})";
        }
        if (req->doneEvent.is_valid()) {
            req->doneEvent.SetEvent();
        }
    }
}

std::string IpcServer::DispatchToUiThread(const std::string& requestJson) {
    if (!m_running.load(std::memory_order_acquire) || !m_dispatchHwnd || !IsWindow(m_dispatchHwnd)) {
        return R"({"ok":false,"error":"window_unavailable"})";
    }

    auto req = std::make_shared<PendingRequest>();
    req->requestJson = requestJson;
    req->doneEvent.create(wil::EventOptions::ManualReset);

    {
        std::lock_guard<std::mutex> lock(m_queueMutex);
        if (!m_running.load(std::memory_order_acquire)) {
            return R"({"ok":false,"error":"shutting_down"})";
        }
        m_queue.push_back(req);
    }

    if (!PostMessageW(m_dispatchHwnd, m_dispatchMsg, 0, 0)) {
        std::lock_guard<std::mutex> lock(m_queueMutex);
        auto it = std::find(m_queue.begin(), m_queue.end(), req);
        if (it != m_queue.end()) {
            m_queue.erase(it);
        }
        return R"({"ok":false,"error":"post_failed"})";
    }

    HANDLE handles[2] = {req->doneEvent.get(), m_stopEvent};
    const DWORD waitRes = WaitForMultipleObjects(2, handles, FALSE, m_dispatchTimeoutMs);
    if (waitRes == WAIT_OBJECT_0) {
        return req->responseJson;
    }

    // Even if UI thread already popped `req`, shared_ptr keeps it alive safely until handler finishes.
    {
        std::lock_guard<std::mutex> lock(m_queueMutex);
        auto it = std::find(m_queue.begin(), m_queue.end(), req);
        if (it != m_queue.end()) {
            m_queue.erase(it);
        }
    }
    return R"({"ok":false,"error":"timeout_or_stopped"})";
}

void IpcServer::PipeListenerLoop(std::wstring pipeName) {
    wil::unique_event ioEvent;
    ioEvent.create(wil::EventOptions::ManualReset);

    wil::unique_hfile currentPipe(CreateNamedPipeW(
        pipeName.c_str(),
        PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
        PIPE_UNLIMITED_INSTANCES,
        kMaxRequestBytes,
        kMaxRequestBytes,
        0,
        nullptr));

    while (m_running.load(std::memory_order_acquire)) {
        if (!currentPipe.is_valid()) {
            currentPipe.reset(CreateNamedPipeW(
                pipeName.c_str(),
                PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
                PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
                PIPE_UNLIMITED_INSTANCES,
                kMaxRequestBytes,
                kMaxRequestBytes,
                0,
                nullptr));
            if (!currentPipe.is_valid()) {
                if (WaitForSingleObject(m_stopEvent, 50) == WAIT_OBJECT_0) {
                    break;
                }
                continue;
            }
        }

        HANDLE hPipe = currentPipe.get();
        ResetEvent(ioEvent.get());
        OVERLAPPED ov{};
        ov.hEvent = ioEvent.get();

        BOOL connected = ConnectNamedPipe(hPipe, &ov);
        if (!connected) {
            const DWORD err = GetLastError();
            if (err == ERROR_IO_PENDING) {
                HANDLE waitHandles[2] = {ioEvent.get(), m_stopEvent};
                const DWORD waitRes = WaitForMultipleObjects(2, waitHandles, FALSE, INFINITE);
                if (waitRes != WAIT_OBJECT_0) {
                    CancelIoEx(hPipe, &ov);
                    break;
                }
                DWORD dummy = 0;
                if (!GetOverlappedResult(hPipe, &ov, &dummy, FALSE)) {
                    currentPipe.reset();
                    continue;
                }
            } else if (err != ERROR_PIPE_CONNECTED) {
                currentPipe.reset();
                continue;
            }
        }

        if (!m_running.load(std::memory_order_acquire)) {
            break;
        }

        // Pre-create the next listening instance before handling/disconnecting the
        // current client so back-to-back callers never hit ERROR_FILE_NOT_FOUND.
        wil::unique_hfile nextPipe(CreateNamedPipeW(
            pipeName.c_str(),
            PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
            PIPE_UNLIMITED_INSTANCES,
            kMaxRequestBytes,
            kMaxRequestBytes,
            0,
            nullptr));

        // Read single UTF-8 JSON line from client.
        std::string reqLine;
        char buf[4096];
        while (reqLine.size() < kMaxRequestBytes) {
            ResetEvent(ioEvent.get());
            OVERLAPPED readOv{};
            readOv.hEvent = ioEvent.get();
            DWORD bytesRead = 0;
            BOOL ok = ReadFile(hPipe, buf, sizeof(buf), &bytesRead, &readOv);
            if (!ok) {
                const DWORD err = GetLastError();
                if (err == ERROR_IO_PENDING) {
                    HANDLE waitHandles[2] = {ioEvent.get(), m_stopEvent};
                    if (WaitForMultipleObjects(2, waitHandles, FALSE, 2000) != WAIT_OBJECT_0) {
                        CancelIoEx(hPipe, &readOv);
                        break;
                    }
                    if (!GetOverlappedResult(hPipe, &readOv, &bytesRead, FALSE)) {
                        break;
                    }
                } else {
                    break;
                }
            }
            if (bytesRead == 0) {
                break;
            }
            reqLine.append(buf, bytesRead);
            const size_t nl = reqLine.find('\n');
            if (nl != std::string::npos) {
                reqLine.resize(nl);
                break;
            }
        }

        if (!reqLine.empty() && reqLine.back() == '\r') {
            reqLine.pop_back();
        }

        if (!reqLine.empty()) {
            std::string resp = DispatchToUiThread(reqLine);
            resp.push_back('\n');

            ResetEvent(ioEvent.get());
            OVERLAPPED writeOv{};
            writeOv.hEvent = ioEvent.get();
            DWORD bytesWritten = 0;
            BOOL ok = WriteFile(
                hPipe,
                resp.data(),
                static_cast<DWORD>(resp.size()),
                &bytesWritten,
                &writeOv);
            if (!ok && GetLastError() == ERROR_IO_PENDING) {
                HANDLE waitHandles[2] = {ioEvent.get(), m_stopEvent};
                if (WaitForMultipleObjects(2, waitHandles, FALSE, 2000) == WAIT_OBJECT_0) {
                    GetOverlappedResult(hPipe, &writeOv, &bytesWritten, FALSE);
                } else {
                    CancelIoEx(hPipe, &writeOv);
                }
            }
            FlushFileBuffers(hPipe);
        }

        DisconnectNamedPipe(hPipe);
        currentPipe = std::move(nextPipe);
    }
}

bool IpcServer::SendCommandToPipe(const std::wstring& pipeName,
                                  const std::string& jsonLine,
                                  std::string* outResponse,
                                  DWORD timeoutMs) {
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    wil::unique_hfile hPipe;

    for (;;) {
        hPipe.reset(CreateFileW(
            pipeName.c_str(),
            GENERIC_READ | GENERIC_WRITE,
            0,
            nullptr,
            OPEN_EXISTING,
            0,
            nullptr));
        if (hPipe.is_valid()) {
            break;
        }

        const DWORD err = GetLastError();
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) {
            return false;
        }
        const DWORD remaining = static_cast<DWORD>(deadline - now);

        if (err == ERROR_PIPE_BUSY) {
            if (!WaitNamedPipeW(pipeName.c_str(), std::min<DWORD>(remaining, 250))) {
                if (GetTickCount64() >= deadline) {
                    return false;
                }
            }
        } else if (err == ERROR_FILE_NOT_FOUND) {
            Sleep(10);
        } else {
            return false;
        }
    }

    std::string payload = jsonLine;
    if (payload.empty() || payload.back() != '\n') {
        payload.push_back('\n');
    }

    DWORD written = 0;
    if (!WriteFile(hPipe.get(), payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr) ||
        written != payload.size()) {
        return false;
    }

    std::string resp;
    char buf[4096];
    DWORD bytesRead = 0;
    while (ReadFile(hPipe.get(), buf, sizeof(buf), &bytesRead, nullptr) && bytesRead > 0) {
        resp.append(buf, bytesRead);
        const size_t nl = resp.find('\n');
        if (nl != std::string::npos) {
            resp.resize(nl);
            break;
        }
        if (resp.size() >= kMaxRequestBytes) {
            break;
        }
    }

    if (outResponse) {
        *outResponse = std::move(resp);
    }
    return true;
}

bool IpcServer::SendSingleInstanceCommand(const std::string& jsonLine,
                                          std::string* outResponse,
                                          DWORD timeoutMs) {
    return SendCommandToPipe(BuildSingleInstancePipeName(), jsonLine, outResponse, timeoutMs);
}

}  // namespace etab
