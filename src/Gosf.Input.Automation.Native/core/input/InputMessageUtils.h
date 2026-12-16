#pragma once

#include "../base/Types.h"
#include "../hook/HookProtocol.h"

namespace gosf::input::message {

// Wait for an earlier submitted release without resending a command that was already accepted.
inline bool SendWithPendingRetry(HWND hwnd, UINT message, WPARAM wp, LPARAM lp, UINT flags, DWORD_PTR& reply) {
    const auto deadline = GetTickCount64() + 2000;
    for (;;) {
        const auto now = GetTickCount64();
        if (now >= deadline || !SendMessageTimeoutW(hwnd, message, wp, lp, flags,
                static_cast<UINT>(deadline - now), &reply)) return false;
        if (message < WM_USER || reply != GOSF_INPUT_PENDING) return true;
        if (GetWindowThreadProcessId(hwnd, nullptr) == GetCurrentThreadId()) return false;
        Sleep(5);
    }
}

inline long SendTimeout(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    DWORD_PTR result = 0;
    if (!SendWithPendingRetry(hwnd, message, wparam, lparam, SMTO_BLOCK, result)) return 0;
    return result == GOSF_UNSUPPORTED_OLE_DRAG ? 0L : 1L;
}

} // namespace gosf::input::message
