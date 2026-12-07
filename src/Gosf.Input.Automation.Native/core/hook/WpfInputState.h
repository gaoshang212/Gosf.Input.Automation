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
};
bool RequestCleanup();
bool HandleCleanup(UINT message);
void TranslateKey(WPARAM key, LPARAM lparam);
bool ActiveThread();
bool HasVirtualCapture();
bool TakeUnsupportedOleDrag();
void PrepareMessage(HWND hwnd, UINT message, LPARAM lparam, WNDPROC original);
bool SuppressMessage(UINT message);
}
