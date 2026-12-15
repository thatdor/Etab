#pragma once

#include <windows.h>

#include <string>

namespace etab {

struct LaunchArguments {
    bool newInstance = false;
    bool selectMode = false;
    std::wstring path;
};

LaunchArguments ParseLaunchArguments(PCWSTR cmdLine);

class SingleInstanceGuard {
public:
    SingleInstanceGuard() = default;
    ~SingleInstanceGuard();

    SingleInstanceGuard(const SingleInstanceGuard&) = delete;
    SingleInstanceGuard& operator=(const SingleInstanceGuard&) = delete;

    bool Acquire();
    void Release();
    bool IsPrimary() const noexcept { return m_isPrimary; }

private:
    HANDLE m_mutex = nullptr;
    bool m_isPrimary = false;
};

}  // namespace etab
