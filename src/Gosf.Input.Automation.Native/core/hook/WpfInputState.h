#pragma once
#include <Windows.h>

// Native input state for the bound WPF UI thread; no managed control access.
namespace gosf::hook::wpf_input {
using HookInstaller = bool (*)(void*, void*, void**);
bool IsWpfWindow(HWND hwnd);
bool InstallHooks(HookInstaller install);
void SetTarget(HWND hwnd);
bool HasTarget();
class DispatchScope {
public:
    DispatchScope();
    ~DispatchScope();
private:
    unsigned long long previousBinding;
};
bool RequestCleanup();
bool HandleCleanup(UINT message);
void TranslateKey(WPARAM key, LPARAM lparam);
bool ActiveThread();
bool Dispatching();
class OleDragScope {
public:
    explicit OleDragScope(bool& rejected);
    ~OleDragScope();
    OleDragScope(const OleDragScope&) = delete;
    OleDragScope& operator=(const OleDragScope&) = delete;
private:
    bool* previous;
};
void PrepareMessage(HWND hwnd, UINT message, LPARAM lparam, WNDPROC original);
bool SuppressMessage(UINT message);
}
