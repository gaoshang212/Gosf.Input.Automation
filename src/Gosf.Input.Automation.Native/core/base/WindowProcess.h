#pragma once

#include <Windows.h>
#include <memory>

namespace gosf {

class WindowProcess {
  public:
    explicit WindowProcess(HWND hwnd = nullptr) {
        if (hwnd && ::GetWindowThreadProcessId(hwnd, &_pid))
            _process.reset(::OpenProcess(SYNCHRONIZE, FALSE, _pid));
    }

    DWORD Id() const { return _pid; }
    bool HasExited() const {
        return _process && ::WaitForSingleObject(_process.get(), 0) == WAIT_OBJECT_0;
    }
    bool IsReachable(HWND previous) const {
        if (_process) return ::WaitForSingleObject(_process.get(), 0) == WAIT_TIMEOUT;
        // Message-only bindings may have window access without process access.
        DWORD pid = 0;
        return ::GetWindowThreadProcessId(previous, &pid) && pid == _pid;
    }

  private:
    DWORD _pid = 0;
    std::unique_ptr<void, decltype(&::CloseHandle)> _process{nullptr, &::CloseHandle};
};

} // namespace gosf
