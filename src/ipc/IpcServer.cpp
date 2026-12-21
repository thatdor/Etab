#include "ipc/IpcServer.h"

#include <sddl.h>

#include <algorithm>
#include <vector>

namespace etab {
namespace {

constexpr DWORD kMaxRequestBytes = 64 * 1024;

struct PipeSecurity {
    SECURITY_ATTRIBUTES sa{};
    PSECURITY_DESCRIPTOR sd = nullptr;

    PipeSecurity() {
        HANDLE token = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
            return;
        }
        DWORD needed = 0;
        GetTokenInformation(token, TokenUser, nullptr, 0, &needed);
        if (needed == 0) {
            CloseHandle(token);
            return;
        }
        std::vector<BYTE> buf(needed);
        if (!GetTokenInformation(token, TokenUser, buf.data(), needed, &needed)) {
            CloseHandle(token);
            return;
        }
        CloseHandle(token);
        const auto* user = reinterpret_cast<const TOKEN_USER*>(buf.data());
        LPWSTR sidStr = nullptr;
        if (!ConvertSidToStringSidW(user->User.Sid, &sidStr) || !sidStr) {
            return;
        }
        const std::wstring sddl = std::wstring(L"D:(A;;GA;;;") + sidStr + L")";
        LocalFree(sidStr);
        if (ConvertStringSecurityDescriptorToSecurityDescriptorW(
                sddl.c_str(), SDDL_REVISION_1, &sd, nullptr)) {
            sa.nLength = sizeof(sa);
            sa.lpSecurityDescriptor = sd;
            sa.bInheritHandle = FALSE;
        } else {
            sd = nullptr;
        }
    }

    ~PipeSecurity() {
        if (sd) {
            LocalFree(sd);
        }
    }

    SECURITY_ATTRIBUTES* Ptr() noexcept { return sd ? &sa : nullptr; }
};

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

    PipeSecurity pipeSec;

    wil::unique_hfile currentPipe(CreateNamedPipeW(
        pipeName.c_str(),
        PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
        PIPE_UNLIMITED_INSTANCES,
        kMaxRequestBytes,
        kMaxRequestBytes,
        0,
        pipeSec.Ptr()));

    while (m_running.load(std::memory_order_acquire)) {
        if (!currentPipe.is_valid()) {
            currentPipe.reset(CreateNamedPipeW(
                pipeName.c_str(),
                PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
                PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                PIPE_UNLIMITED_INSTANCES,
                kMaxRequestBytes,
                kMaxRequestBytes,
                0,
                pipeSec.Ptr()));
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
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
            PIPE_UNLIMITED_INSTANCES,
            kMaxRequestBytes,
            kMaxRequestBytes,
            0,
            pipeSec.Ptr()));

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
            FILE_FLAG_OVERLAPPED,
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

    wil::unique_event ioEvent;
    ioEvent.create(wil::EventOptions::ManualReset);

    std::string payload = jsonLine;
    if (payload.empty() || payload.back() != '\n') {
        payload.push_back('\n');
    }

    size_t writeOffset = 0;
    while (writeOffset < payload.size()) {
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) {
            return false;
        }
        const DWORD remaining = static_cast<DWORD>(deadline - now);
        ResetEvent(ioEvent.get());
        OVERLAPPED writeOv{};
        writeOv.hEvent = ioEvent.get();
        DWORD written = 0;
        const DWORD toWrite = static_cast<DWORD>(payload.size() - writeOffset);
        BOOL ok = WriteFile(hPipe.get(), payload.data() + writeOffset, toWrite, &written, &writeOv);
        if (!ok) {
            if (GetLastError() != ERROR_IO_PENDING) {
                return false;
            }
            if (WaitForSingleObject(ioEvent.get(), remaining) != WAIT_OBJECT_0) {
                CancelIoEx(hPipe.get(), &writeOv);
                DWORD dummy = 0;
                GetOverlappedResult(hPipe.get(), &writeOv, &dummy, TRUE);
                return false;
            }
            if (!GetOverlappedResult(hPipe.get(), &writeOv, &written, FALSE)) {
                return false;
            }
        }
        if (written == 0) {
            return false;
        }
        writeOffset += written;
    }

    std::string resp;
    char buf[4096];
    for (;;) {
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) {
            return false;
        }
        const DWORD remaining = static_cast<DWORD>(deadline - now);
        ResetEvent(ioEvent.get());
        OVERLAPPED readOv{};
        readOv.hEvent = ioEvent.get();
        DWORD bytesRead = 0;
        BOOL ok = ReadFile(hPipe.get(), buf, sizeof(buf), &bytesRead, &readOv);
        if (!ok) {
            const DWORD err = GetLastError();
            if (err == ERROR_IO_PENDING) {
                if (WaitForSingleObject(ioEvent.get(), remaining) != WAIT_OBJECT_0) {
                    CancelIoEx(hPipe.get(), &readOv);
                    DWORD dummy = 0;
                    GetOverlappedResult(hPipe.get(), &readOv, &dummy, TRUE);
                    return false;
                }
                if (!GetOverlappedResult(hPipe.get(), &readOv, &bytesRead, FALSE)) {
                    const DWORD rerr = GetLastError();
                    if (rerr == ERROR_BROKEN_PIPE || rerr == ERROR_PIPE_NOT_CONNECTED) {
                        break;
                    }
                    return false;
                }
            } else if (err == ERROR_BROKEN_PIPE || err == ERROR_PIPE_NOT_CONNECTED) {
                break;
            } else {
                return false;
            }
        }
        if (bytesRead == 0) {
            break;
        }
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
