#include "HookExport.h"
#include "../base/Environment.h"
#include "../base/Utils.h"
#include "InputHook.h"
#include <mutex>

using gosf::hook::InputHook;

namespace {

int g_ref_count = 0;
int g_input_ref_count = 0;
std::mutex g_lifecycleMutex;

void release_module_if_idle() {
    // The module may be owned by an in-process P/Invoke loader. Releasing hooks
    // does not own that loader reference (or the caller's thread). Keep the
    // already-loaded module available for subsequent bindings until process exit.
}

} // namespace

long __stdcall SetInputHook(HWND hwnd_, int) {
    std::unique_lock<std::mutex> guard(g_lifecycleMutex, std::try_to_lock);
    if (!guard.owns_lock()) return 0;
    int ret = 0;
    if (!InputHook::is_hooked) {
        ret = InputHook::setup(hwnd_);
        InputHook::is_hooked = ret == 1;
        if (InputHook::is_hooked) {
            g_ref_count++;
            g_input_ref_count = 1;
        }
    } else if (InputHook::boundTo(hwnd_)) {
        // 鼠标和键盘 dx 共用一个远端 Hook，等双方都释放后再卸载。
        g_input_ref_count++;
        ret = 1;
    }
    return ret;
}

long __stdcall SwitchInputHook(HWND from, HWND to) {
    std::unique_lock<std::mutex> guard(g_lifecycleMutex, std::try_to_lock);
    if (!guard.owns_lock() || !InputHook::is_hooked) return 0;
    if (from == to && InputHook::boundTo(from)) return 2;
    if (g_input_ref_count != 1) return 0;
    return InputHook::switchTarget(from, to);
}

long __stdcall ReleaseInputHook() {
    std::unique_lock<std::mutex> guard(g_lifecycleMutex, std::try_to_lock);
    if (!guard.owns_lock()) return 0;
    if (InputHook::is_hooked && g_input_ref_count > 0 && --g_input_ref_count == 0) {
        if (!InputHook::release()) { ++g_input_ref_count; return 0; }
        InputHook::is_hooked = false;
        if (g_ref_count > 0)
            g_ref_count--;
        release_module_if_idle();
    }
    return 1;
}

long __stdcall SetInputLock(int lock) {
    if (!InputHook::is_hooked)
        return lock == 0 ? 1 : 0;
    return InputHook::lockInput(lock);
}

unsigned long long __stdcall GetInputCursorShapeHash() {
    return InputHook::cursorShapeHash();
}

unsigned long long __stdcall GetInputCursorShapeMeta() {
    return InputHook::cursorShapeMeta();
}

unsigned long __stdcall GetInputCursorShapeHashLow() {
    return static_cast<unsigned long>(InputHook::cursorShapeHash() & 0xFFFFFFFFull);
}

unsigned long __stdcall GetInputCursorShapeHashHigh() {
    return static_cast<unsigned long>((InputHook::cursorShapeHash() >> 32) & 0xFFFFFFFFull);
}

unsigned long __stdcall GetInputCursorShapeMetaLow() {
    return static_cast<unsigned long>(InputHook::cursorShapeMeta() & 0xFFFFFFFFull);
}

unsigned long __stdcall GetInputCursorShapeMetaHigh() {
    return static_cast<unsigned long>((InputHook::cursorShapeMeta() >> 32) & 0xFFFFFFFFull);
}
