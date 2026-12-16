#include "WpfInputState.h"
#include "ApiResolver.h"
#include <cwchar>
#include <atomic>
#include <Ole2.h>

namespace gosf::hook::wpf_input {
namespace {
std::atomic<HWND> target{nullptr};
std::atomic<DWORD> targetThread{0};
std::atomic<bool> active{false};
// A submitted double-click can open a modal loop and outlive its binding.
std::atomic<unsigned long long> binding{1};
thread_local unsigned long long dispatchBinding = 0;
UINT cleanupMessage = 0;
POINT cursor = {};
HWND focus = nullptr;
HWND capture = nullptr;
WNDPROC windowProcedure = nullptr;
thread_local bool* unsupportedOleDrag = nullptr;
decltype(&DoDragDrop) originalDoDragDrop = nullptr;
decltype(&GetCursorPos) originalGetCursorPos = nullptr;
decltype(&GetMessagePos) originalGetMessagePos = nullptr;
decltype(&WindowFromPoint) originalWindowFromPoint = nullptr;
decltype(&GetFocus) originalGetFocus = nullptr;
decltype(&SetFocus) originalSetFocus = nullptr;
decltype(&GetActiveWindow) originalGetActiveWindow = nullptr;
decltype(&SetActiveWindow) originalSetActiveWindow = nullptr;
decltype(&SetForegroundWindow) originalSetForegroundWindow = nullptr;
decltype(&GetCapture) originalGetCapture = nullptr;
decltype(&SetCapture) originalSetCapture = nullptr;
decltype(&ReleaseCapture) originalReleaseCapture = nullptr;

bool TargetThread() {
    return GetCurrentThreadId() == targetThread;
}

bool OwnWindow(HWND hwnd) {
    return hwnd == target || (hwnd && IsChild(target, hwnd));
}

BOOL WINAPI VirtualGetCursorPos(LPPOINT point) {
    if (!ActiveThread() || !point) return originalGetCursorPos(point);
    *point = cursor;
    return TRUE;
}

DWORD WINAPI VirtualGetMessagePos() {
    return ActiveThread() ? MAKELONG(cursor.x, cursor.y) : originalGetMessagePos();
}

HWND WINAPI VirtualWindowFromPoint(POINT point) {
    if (ActiveThread() && point.x == cursor.x && point.y == cursor.y) return target;
    return originalWindowFromPoint(point);
}

HWND WINAPI VirtualGetFocus() {
    return ActiveThread() ? focus : originalGetFocus();
}

HWND WINAPI VirtualSetFocus(HWND hwnd) {
    if (!TargetThread() || (hwnd ? !OwnWindow(hwnd) : !ActiveThread())) return originalSetFocus(hwnd);
    // Guard activation from the moment hooks are installed, including rebind before first input.
    const auto previous = focus;
    focus = hwnd;
    return previous;
}

HWND WINAPI VirtualGetActiveWindow() {
    return Dispatching() ? target.load() : originalGetActiveWindow();
}

HWND WINAPI VirtualSetActiveWindow(HWND hwnd) {
    if (TargetThread() && OwnWindow(hwnd)) return target;
    return originalSetActiveWindow(hwnd);
}

BOOL WINAPI VirtualSetForegroundWindow(HWND hwnd) {
    if (TargetThread() && OwnWindow(hwnd)) return TRUE;
    return originalSetForegroundWindow(hwnd);
}

HWND WINAPI VirtualGetCapture() {
    // WPF can finish a drag in a dispatcher callback after the synthetic message returns.
    if (TargetThread() && capture) return capture;
    return Dispatching() ? nullptr : originalGetCapture();
}

HWND WINAPI VirtualSetCapture(HWND hwnd) {
    if (!Dispatching() || !OwnWindow(hwnd)) return originalSetCapture(hwnd);
    const auto previous = capture;
    capture = hwnd;
    return previous;
}

BOOL WINAPI VirtualReleaseCapture() {
    if (!Dispatching() && !(TargetThread() && capture)) return originalReleaseCapture();
    const auto previous = capture;
    capture = nullptr;
    if (previous && windowProcedure) CallWindowProc(windowProcedure, previous, WM_CAPTURECHANGED, 0, 0);
    return TRUE;
}

HRESULT WINAPI VirtualDoDragDrop(IDataObject* data, IDropSource* source, DWORD allowed, DWORD* effect) {
    // A WPF callback can resume after SwitchWindow has invalidated its dispatch binding.
    if (unsupportedOleDrag) *unsupportedOleDrag = true;
    else if (!Dispatching()) return originalDoDragDrop(data, source, allowed, effect);
    if (effect) *effect = DROPEFFECT_NONE;
    return DRAGDROP_S_CANCEL;
}

bool InstallOleGuard(HookInstaller install) {
    if (!GetModuleHandleW(L"ole32.dll") && !LoadLibraryW(L"ole32.dll")) return false;
    return install(ResolveApi("ole32.dll", "DoDragDrop"), reinterpret_cast<void*>(VirtualDoDragDrop),
        reinterpret_cast<void**>(&originalDoDragDrop));
}

template<typename T>
bool Add(HookInstaller install, const char* name, T detour, T& original) {
    return install(ResolveApi("user32.dll", name), reinterpret_cast<void*>(detour),
        reinterpret_cast<void**>(&original));
}

bool InstallCursorHooks(HookInstaller install) {
    return Add(install, "GetCursorPos", VirtualGetCursorPos, originalGetCursorPos)
        && Add(install, "GetMessagePos", VirtualGetMessagePos, originalGetMessagePos)
        && Add(install, "WindowFromPoint", VirtualWindowFromPoint, originalWindowFromPoint);
}

bool InstallFocusHooks(HookInstaller install) {
    return Add(install, "GetFocus", VirtualGetFocus, originalGetFocus)
        && Add(install, "SetFocus", VirtualSetFocus, originalSetFocus)
        && Add(install, "GetActiveWindow", VirtualGetActiveWindow, originalGetActiveWindow)
        && Add(install, "SetActiveWindow", VirtualSetActiveWindow, originalSetActiveWindow)
        && Add(install, "SetForegroundWindow", VirtualSetForegroundWindow, originalSetForegroundWindow);
}

bool InstallCaptureHooks(HookInstaller install) {
    return Add(install, "GetCapture", VirtualGetCapture, originalGetCapture)
        && Add(install, "SetCapture", VirtualSetCapture, originalSetCapture)
        && Add(install, "ReleaseCapture", VirtualReleaseCapture, originalReleaseCapture);
}
}

bool ActiveThread() {
    // WPF queries input state from dispatcher callbacks between synthetic messages.
    return active && TargetThread();
}

bool Dispatching() {
    return dispatchBinding == binding && ActiveThread();
}

DispatchScope::DispatchScope() : previousBinding(dispatchBinding) { dispatchBinding = binding.load(); }
DispatchScope::~DispatchScope() { dispatchBinding = previousBinding; }

bool HasTarget() { return target.load() != nullptr; }

bool IsWpfWindow(HWND hwnd) {
    wchar_t className[256] = {};
    return GetClassNameW(hwnd, className, 256) && wcsncmp(className, L"HwndWrapper[", 12) == 0;
}

bool InstallHooks(HookInstaller install) {
    if (!cleanupMessage) cleanupMessage = RegisterWindowMessageW(L"Gosf.Input.Automation.WpfCleanup.v1");
    if (!cleanupMessage) return false;
    return InstallCursorHooks(install) && InstallFocusHooks(install) && InstallCaptureHooks(install)
        && InstallOleGuard(install);
}

OleDragScope::OleDragScope(bool& rejected) : previous(unsupportedOleDrag) {
    unsupportedOleDrag = TargetThread() ? &rejected : nullptr;
}
OleDragScope::~OleDragScope() { unsupportedOleDrag = previous; }

void PrepareMessage(HWND hwnd, UINT message, LPARAM lparam, WNDPROC original) {
    if (hwnd != target) return;
    windowProcedure = original;
    if (message >= WM_MOUSEFIRST && message <= WM_MOUSELAST) {
        cursor = POINT{static_cast<SHORT>(LOWORD(lparam)), static_cast<SHORT>(HIWORD(lparam))};
        if (message != WM_MOUSEWHEEL && message != WM_MOUSEHWHEEL) ClientToScreen(hwnd, &cursor);
    }
    if (active) return;
    active = true;
    focus = target;
    CallWindowProc(original, hwnd, WM_SETFOCUS, 0, 0);
}

// Synthetic messages call the original WndProc directly; only external messages reach here.
bool SuppressMessage(UINT message) {
    if (!ActiveThread()) return false;
    return (message >= WM_MOUSEFIRST && message <= WM_MOUSELAST)
        || message == WM_MOUSELEAVE || message == WM_CAPTURECHANGED || message == WM_KILLFOCUS;
}

void TranslateKey(WPARAM key, LPARAM lparam) {
    if (!Dispatching()) return;
    BYTE state[256] = {};
    GetKeyboardState(state);
    if ((state[VK_CONTROL] | state[VK_MENU]) & 0x80) return;
    wchar_t text[16] = {};
    // Avoid modifying the user's kernel dead-key buffer while translating virtual keys.
    const int count = ToUnicodeEx(static_cast<UINT>(key), (lparam >> 16) & 0xFF,
        state, text, 16, 4, GetKeyboardLayout(targetThread));
    for (int i = 0; i < count && i < 16; ++i)
        CallWindowProc(windowProcedure, target, WM_CHAR, text[i], lparam);
}

bool HandleCleanup(UINT message) {
    if (!cleanupMessage || message != cleanupMessage) return false;
    DispatchScope scope;
    if (!ActiveThread()) return true;
    VirtualReleaseCapture();
    focus = nullptr;
    CallWindowProc(windowProcedure, target, WM_KILLFOCUS, 0, 0);
    active = false;
    CallWindowProc(windowProcedure, target, WM_MOUSELEAVE, 0, 0);
    return true;
}

bool RequestCleanup() {
    if (!target || !active || !IsWindow(target)) return true;
    DWORD_PTR result = 0;
    return SendMessageTimeoutW(target, cleanupMessage, 0, 0,
        SMTO_ABORTIFHUNG | SMTO_BLOCK, 2000, &result) != 0;
}

void SetTarget(HWND hwnd) {
    ++binding;
    active = false;
    targetThread = 0;
    target = hwnd;
    focus = capture = nullptr;
    cursor = {};
    windowProcedure = nullptr;
    if (hwnd) targetThread = GetWindowThreadProcessId(hwnd, nullptr);
}
}

