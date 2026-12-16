#include "InputHook.h"
#include "WpfInputState.h"
#include "../base/Utils.h"
#include "../base/Environment.h"
#include "../input/keyboard/KeyMessageUtils.h"
#include "../input/InputMessageUtils.h"
#include "../input/mouse/CursorShape.h"
#include "../hook/ApiResolver.h"
#include "MinHookRuntime.h"
#include "MinHook.h"
#include "HookProtocol.h"

#ifndef DIRECTINPUT_VERSION
#define DIRECTINPUT_VERSION 0x0800
#endif
#include "dinput.h"
#include <algorithm>
#include <array>
#include <atlbase.h>
#include <cstring>
#include <deque>
#include <mutex>
#include <memory>
#include <unordered_map>
#include <vector>

namespace gosf::hook {

const GUID GOSF_IID_IDirectInput8W = {0xBF798031, 0x483A, 0x4DA2, 0xAA, 0x99, 0x5D, 0x64, 0xED, 0x36, 0x97, 0x00};
const GUID GOSF_GUID_SysMouse = {0x6F1D2B60, 0xD5A0, 0x11CF, 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00};
const GUID GOSF_GUID_SysKeyboard = {0x6F1D2B61, 0xD5A0, 0x11CF, 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00};

std::atomic<HWND> InputHook::input_hwnd{nullptr};
MouseState InputHook::m_mouseState = {};
BYTE InputHook::m_keyboardState[256] = {};
BYTE InputHook::m_vkState[256] = {};
LONG InputHook::m_lastMouseX = 0;
LONG InputHook::m_lastMouseY = 0;
LONG InputHook::m_wheelDelta = 0;
HCURSOR InputHook::m_cursor = nullptr;
bool InputHook::m_cursorVisible = false;
unsigned long long InputHook::m_cursorHash = 0;
unsigned long long InputHook::m_cursorMeta = 0;
LONG InputHook::m_inputLock = 0;
std::atomic<bool> InputHook::is_hooked{false};

namespace {

namespace key_message = gosf::input::key_message;

struct WindowProcedure {
    WNDPROC original = nullptr;
    bool installed = false;
};
bool g_wpfHooksEnabled = false;
UINT g_prepareSwitchMessage = 0;
thread_local unsigned int g_inputDispatchDepth = 0;
std::atomic<HWND> g_releaseOwner{nullptr};
thread_local UINT_PTR g_releaseTimer = 0;
thread_local LPARAM g_releasePoint = 0;
thread_local WPARAM g_releaseButtons = 0;
thread_local std::unique_ptr<void, decltype(&CloseHandle)> g_releaseEvent{nullptr, &CloseHandle};
thread_local std::shared_ptr<bool> g_releaseOleRejected;
thread_local ULONGLONG g_releaseDue = 0;
std::mutex g_windowMutex;
std::unordered_map<HWND, WindowProcedure> g_windowProcedures;
std::atomic<bool> g_inputWindowDestroyed{false};
void *g_mouseGetDeviceStateRaw = nullptr;
void *g_keyboardGetDeviceStateRaw = nullptr;
void *g_mouseGetDeviceDataRaw = nullptr;
void *g_keyboardGetDeviceDataRaw = nullptr;
void *g_getKeyStateRaw = nullptr;
void *g_getAsyncKeyStateRaw = nullptr;
void *g_getKeyboardStateRaw = nullptr;
void *g_getRawInputDataRaw = nullptr;
void *g_getRawInputBufferRaw = nullptr;
void *g_registerRawInputDevicesRaw = nullptr;
void *g_getRawInputDeviceInfoWRaw = nullptr;
void *g_getRawInputDeviceInfoARaw = nullptr;
void *g_getRawInputDeviceListRaw = nullptr;
void *g_getRegisteredRawInputDevicesRaw = nullptr;
void *g_setCursorRaw = nullptr;
std::array<void *, 32> g_mouseVtable{};
std::array<void *, 32> g_keyboardVtable{};
void **g_mouseVtablePtr = nullptr;
void **g_keyboardVtablePtr = nullptr;
std::vector<void *> g_hookTargets;
std::mutex g_eventMutex;
std::deque<DIDEVICEOBJECTDATA> g_mouseEvents;
std::deque<DIDEVICEOBJECTDATA> g_keyboardEvents;
std::deque<std::pair<HRAWINPUT, RAWINPUT>> g_rawEvents;
// The prefix belongs to previous windows. Their pending WM_INPUT handles remain readable.
size_t g_retiredRawCount = 0;
RAWINPUTDEVICE g_registeredMouse = {};
RAWINPUTDEVICE g_registeredKeyboard = {};
bool g_rawMouseRegistered = false;
bool g_rawKeyboardRegistered = false;
DWORD g_eventSequence = 0;
UINT_PTR g_rawSequence = 0;
constexpr int kAcquireIndex = 7;
constexpr int kGetDeviceStateIndex = 9;
constexpr int kGetDeviceDataIndex = 10;
constexpr int kPollIndex = 25;
constexpr size_t kDinputEventLimit = 128;
constexpr size_t kRawEventLimit = 128;
constexpr USHORT kHidUsagePageGeneric = 0x01;
constexpr USHORT kHidUsageMouse = 0x02;
constexpr USHORT kHidUsageKeyboard = 0x06;
#ifdef _WIN64
constexpr UINT_PTR kFakeRawBase = 0x4F50000000000000ull;
constexpr UINT_PTR kFakeRawMask = 0xFFFF000000000000ull;
constexpr UINT_PTR kFakeRawMouseDevice = 0x4F51000000000001ull;
constexpr UINT_PTR kFakeRawKeyboardDevice = 0x4F51000000000002ull;
#else
constexpr UINT_PTR kFakeRawBase = 0x4F500000u;
constexpr UINT_PTR kFakeRawMask = 0xFFFF0000u;
constexpr UINT_PTR kFakeRawMouseDevice = 0x4F510001u;
constexpr UINT_PTR kFakeRawKeyboardDevice = 0x4F510002u;
#endif
constexpr wchar_t kFakeMouseName[] =
    L"\\\\?\\HID#VID_4F50&PID_0001&MI_00#GOSF_RAW_MOUSE#{378de44c-56ef-11d1-bc8c-00a0c91405dd}";
constexpr wchar_t kFakeKeyboardName[] =
    L"\\\\?\\HID#VID_4F50&PID_0002&MI_00#GOSF_RAW_KEYBOARD#{884b96c3-56ef-11d1-bc8c-00a0c91405dd}";
constexpr char kFakeMouseNameA[] =
    "\\\\?\\HID#VID_4F50&PID_0001&MI_00#GOSF_RAW_MOUSE#{378de44c-56ef-11d1-bc8c-00a0c91405dd}";
constexpr char kFakeKeyboardNameA[] =
    "\\\\?\\HID#VID_4F50&PID_0002&MI_00#GOSF_RAW_KEYBOARD#{884b96c3-56ef-11d1-bc8c-00a0c91405dd}";

using ATL::CComPtr;

HRESULT __stdcall hkAcquire(IDirectInputDevice8W *device);
HRESULT __stdcall hkPoll(IDirectInputDevice8W *device);
HRESULT __stdcall hkGetDeviceState(IDirectInputDevice8W *device, DWORD size, LPVOID ptr);
HRESULT __stdcall hkGetDeviceData(IDirectInputDevice8W *device, DWORD object_size, LPDIDEVICEOBJECTDATA data,
                                  LPDWORD count, DWORD flags);
SHORT WINAPI hkGetKeyState(int vk);
SHORT WINAPI hkGetAsyncKeyState(int vk);
BOOL WINAPI hkGetKeyboardState(PBYTE key_state);
UINT WINAPI hkGetRawInputData(HRAWINPUT raw_input, UINT command, LPVOID data, PUINT size, UINT header_size);
UINT WINAPI hkGetRawInputBuffer(PRAWINPUT data, PUINT size, UINT header_size);
BOOL WINAPI hkRegisterRawInputDevices(PCRAWINPUTDEVICE devices, UINT count, UINT size);
UINT WINAPI hkGetRawInputDeviceInfoW(HANDLE device, UINT command, LPVOID data, PUINT size);
UINT WINAPI hkGetRawInputDeviceInfoA(HANDLE device, UINT command, LPVOID data, PUINT size);
UINT WINAPI hkGetRawInputDeviceList(PRAWINPUTDEVICELIST devices, PUINT count, UINT size);
UINT WINAPI hkGetRegisteredRawInputDevices(PRAWINPUTDEVICE devices, PUINT count, UINT size);
HCURSOR WINAPI hkSetCursor(HCURSOR cursor);
LRESULT CALLBACK gosfWndProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);

bool create_hook(void *target, void *detour, void **original = nullptr) {
    if (!target || !detour)
        return false;

    const MH_STATUS status = MH_CreateHook(target, detour, original);
    if (status != MH_OK && status != MH_ERROR_ALREADY_CREATED)
        return false;

    if (std::find(g_hookTargets.begin(), g_hookTargets.end(), target) == g_hookTargets.end())
        g_hookTargets.push_back(target);
    return true;
}

bool enable_input_hooks() {
    for (void *target : g_hookTargets) {
        const auto status = MH_EnableHook(target);
        if (status != MH_OK && status != MH_ERROR_ENABLED) return false;
    }
    return true;
}

void remove_input_hooks() {
    for (void *target : g_hookTargets) {
        MH_DisableHook(target);
        MH_RemoveHook(target);
    }
    g_hookTargets.clear();
}
template <typename Target, typename Value> void set_out(Target *target, Value value) {
    if (target)
        *target = static_cast<Target>(value);
}

using GetDeviceStateFn = HRESULT(__stdcall *)(IDirectInputDevice8W *, DWORD, LPVOID);
using GetDeviceDataFn = HRESULT(__stdcall *)(IDirectInputDevice8W *, DWORD, LPDIDEVICEOBJECTDATA, LPDWORD, DWORD);
using GetKeyStateFn = SHORT(WINAPI *)(int);
using GetKeyboardStateFn = BOOL(WINAPI *)(PBYTE);
using GetRawInputDataFn = UINT(WINAPI *)(HRAWINPUT, UINT, LPVOID, PUINT, UINT);
using GetRawInputBufferFn = UINT(WINAPI *)(PRAWINPUT, PUINT, UINT);
using RegisterRawInputDevicesFn = BOOL(WINAPI *)(PCRAWINPUTDEVICE, UINT, UINT);
using GetRawInputDeviceInfoWFn = UINT(WINAPI *)(HANDLE, UINT, LPVOID, PUINT);
using GetRawInputDeviceInfoAFn = UINT(WINAPI *)(HANDLE, UINT, LPVOID, PUINT);
using GetRawInputDeviceListFn = UINT(WINAPI *)(PRAWINPUTDEVICELIST, PUINT, UINT);
using GetRegisteredRawInputDevicesFn = UINT(WINAPI *)(PRAWINPUTDEVICE, PUINT, UINT);
using SetCursorFn = HCURSOR(WINAPI *)(HCURSOR);

bool same_vtable(IDirectInputDevice8W *device, void **vtable) {
    return device && vtable && *(void ***)device == vtable;
}

bool fake_raw_handle(HRAWINPUT handle) {
    const UINT_PTR value = reinterpret_cast<UINT_PTR>(handle);
    return (value & kFakeRawMask) == kFakeRawBase;
}

bool fake_mouse_device(HANDLE device) {
    return reinterpret_cast<UINT_PTR>(device) == kFakeRawMouseDevice;
}

bool fake_keyboard_device(HANDLE device) {
    return reinterpret_cast<UINT_PTR>(device) == kFakeRawKeyboardDevice;
}

bool fake_raw_device(HANDLE device) {
    return fake_mouse_device(device) || fake_keyboard_device(device);
}

bool raw_type_locked(DWORD type) {
    if (type == RIM_TYPEMOUSE)
        return InputHook::mouseLocked();
    if (type == RIM_TYPEKEYBOARD)
        return InputHook::keyboardLocked();
    return InputHook::mouseLocked() && InputHook::keyboardLocked();
}

bool has_input_lock() {
    return InputHook::mouseLocked() || InputHook::keyboardLocked();
}

bool mouse_window_message(UINT message) {
    switch (message) {
    case WM_MOUSEMOVE:
    case WM_NCMOUSEMOVE:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_LBUTTONDBLCLK:
    case WM_NCLBUTTONDOWN:
    case WM_NCLBUTTONUP:
    case WM_NCLBUTTONDBLCLK:
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP:
    case WM_MBUTTONDBLCLK:
    case WM_NCMBUTTONDOWN:
    case WM_NCMBUTTONUP:
    case WM_NCMBUTTONDBLCLK:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
    case WM_RBUTTONDBLCLK:
    case WM_NCRBUTTONDOWN:
    case WM_NCRBUTTONUP:
    case WM_NCRBUTTONDBLCLK:
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP:
    case WM_XBUTTONDBLCLK:
    case WM_NCXBUTTONDOWN:
    case WM_NCXBUTTONUP:
    case WM_NCXBUTTONDBLCLK:
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
        return true;
    default:
        return false;
    }
}

bool keyboard_window_message(UINT message) {
    switch (message) {
    case WM_KEYDOWN:
    case WM_KEYUP:
    case WM_SYSKEYDOWN:
    case WM_SYSKEYUP:
    case WM_CHAR:
    case WM_SYSCHAR:
    case WM_DEADCHAR:
    case WM_SYSDEADCHAR:
    case WM_UNICHAR:
    case WM_HOTKEY:
        return true;
    default:
        return false;
    }
}

bool mouse_button_vk(int vk) {
    return vk == VK_LBUTTON || vk == VK_RBUTTON || vk == VK_MBUTTON || vk == VK_XBUTTON1 || vk == VK_XBUTTON2;
}

bool virtual_key_locked(int vk) {
    return mouse_button_vk(vk) ? InputHook::mouseLocked() : InputHook::keyboardLocked();
}

UINT raw_input_aligned_size(UINT size) {
    const UINT_PTR align = sizeof(void *);
    return static_cast<UINT>((static_cast<UINT_PTR>(size) + align - 1) & ~(align - 1));
}

UINT empty_raw_input(PUINT size) {
    if (size)
        *size = 0;
    return 0;
}

UINT blocked_raw_input_data(LPVOID data, PUINT size) {
    if (size)
        *size = 0;
    if (!data)
        return 0;

    ::SetLastError(ERROR_INVALID_HANDLE);
    return static_cast<UINT>(-1);
}

void push_dinput_event(std::deque<DIDEVICEOBJECTDATA> &events, DWORD offset, DWORD data) {
    if (events.size() >= kDinputEventLimit)
        events.pop_front();

    DIDEVICEOBJECTDATA event = {};
    event.dwOfs = offset;
    event.dwData = data;
    event.dwTimeStamp = ::GetTickCount();
    event.dwSequence = ++g_eventSequence;
    events.push_back(event);
}

void push_raw_event(const RAWINPUT &raw) {
    if (g_rawEvents.size() >= kRawEventLimit) {
        g_rawEvents.pop_front();
        if (g_retiredRawCount) --g_retiredRawCount;
    }

    const HRAWINPUT handle = reinterpret_cast<HRAWINPUT>(kFakeRawBase | (++g_rawSequence & 0xFFFF));
    g_rawEvents.emplace_back(handle, raw);
    if (InputHook::input_hwnd)
        ::PostMessage(InputHook::input_hwnd, WM_INPUT, RIM_INPUT, reinterpret_cast<LPARAM>(handle));
}

auto find_raw_event(HRAWINPUT handle) {
    return std::find_if(g_rawEvents.begin(), g_rawEvents.end(), [&](const auto &event) {
        return event.first == handle;
    });
}

DWORD mouse_button_offset(int key) {
    return static_cast<DWORD>(FIELD_OFFSET(DIMOUSESTATE2, rgbButtons) + key);
}

DWORD key_data(bool down) {
    return down ? 0x80 : 0;
}

bool raw_usage_is_mouse(const RAWINPUTDEVICE &device) {
    return device.usUsagePage == kHidUsagePageGeneric && device.usUsage == kHidUsageMouse;
}

bool raw_usage_is_keyboard(const RAWINPUTDEVICE &device) {
    return device.usUsagePage == kHidUsagePageGeneric && device.usUsage == kHidUsageKeyboard;
}

RAWINPUTDEVICE make_registered_device(USHORT usage, HWND hwnd) {
    RAWINPUTDEVICE device = {};
    device.usUsagePage = kHidUsagePageGeneric;
    device.usUsage = usage;
    device.dwFlags = 0;
    device.hwndTarget = hwnd;
    return device;
}

bool same_guid(const GUID &lhs, const GUID &rhs) {
    return std::memcmp(&lhs, &rhs, sizeof(GUID)) == 0;
}

bool dinput_device_kind(IDirectInputDevice8W *device, bool &is_mouse, bool &is_keyboard) {
    is_mouse = false;
    is_keyboard = false;
    if (!device)
        return false;

    DIDEVICEINSTANCEW info = {};
    info.dwSize = sizeof(info);
    if (FAILED(device->GetDeviceInfo(&info)))
        return false;

    const DWORD type = GET_DIDEVICE_TYPE(info.dwDevType);
    is_mouse = type == DI8DEVTYPE_MOUSE || same_guid(info.guidInstance, GOSF_GUID_SysMouse);
    is_keyboard = type == DI8DEVTYPE_KEYBOARD || same_guid(info.guidInstance, GOSF_GUID_SysKeyboard);
    return is_mouse || is_keyboard;
}

bool load_dinput_vtables() {
    using DirectInput8CreateFn = decltype(DirectInput8Create);
    auto directInput8Create = reinterpret_cast<DirectInput8CreateFn *>(ResolveApi("dinput8.dll", "DirectInput8Create"));
    if (!directInput8Create) {
        setlog("dinput8 not found");
        return false;
    }

    CComPtr<IDirectInput8W> directInput;
    if (directInput8Create(::GetModuleHandle(NULL), DIRECTINPUT_VERSION, GOSF_IID_IDirectInput8W,
                           reinterpret_cast<void **>(&directInput), NULL) < 0) {
        setlog("DirectInput8Create failed");
        return false;
    }

    CComPtr<IDirectInputDevice8W> mouse;
    CComPtr<IDirectInputDevice8W> keyboard;
    const bool mouse_ok = directInput->CreateDevice(GOSF_GUID_SysMouse, &mouse, NULL) >= 0;
    const bool keyboard_ok = directInput->CreateDevice(GOSF_GUID_SysKeyboard, &keyboard, NULL) >= 0;

    if (mouse_ok) {
        g_mouseVtablePtr = *(void ***)mouse.p;
        std::copy_n(g_mouseVtablePtr, g_mouseVtable.size(), g_mouseVtable.begin());
    }
    if (keyboard_ok) {
        g_keyboardVtablePtr = *(void ***)keyboard.p;
        std::copy_n(g_keyboardVtablePtr, g_keyboardVtable.size(), g_keyboardVtable.begin());
    }

    if (!mouse_ok && !keyboard_ok) {
        setlog("DirectInput device creation failed");
        return false;
    }
    return true;
}

bool hook_dinput() {
    if (!load_dinput_vtables())
        return false;

    bool hooked = false;
    if (g_mouseVtable[kGetDeviceStateIndex]) {
        hooked |= create_hook(g_mouseVtable[kGetDeviceStateIndex], reinterpret_cast<void *>(hkGetDeviceState),
                              &g_mouseGetDeviceStateRaw);
        if (g_mouseVtable[kGetDeviceDataIndex])
            hooked |= create_hook(g_mouseVtable[kGetDeviceDataIndex], reinterpret_cast<void *>(hkGetDeviceData),
                                  &g_mouseGetDeviceDataRaw);
        if (g_mouseVtable[kPollIndex])
            create_hook(g_mouseVtable[kPollIndex], reinterpret_cast<void *>(hkPoll));
    }
    if (g_keyboardVtable[kGetDeviceStateIndex]) {
        if (g_keyboardVtable[kGetDeviceStateIndex] == g_mouseVtable[kGetDeviceStateIndex]) {
            g_keyboardGetDeviceStateRaw = g_mouseGetDeviceStateRaw;
            hooked = true;
        } else {
            hooked |= create_hook(g_keyboardVtable[kGetDeviceStateIndex], reinterpret_cast<void *>(hkGetDeviceState),
                                  &g_keyboardGetDeviceStateRaw);
        }
        if (g_keyboardVtable[kGetDeviceDataIndex]) {
            if (g_keyboardVtable[kGetDeviceDataIndex] == g_mouseVtable[kGetDeviceDataIndex]) {
                g_keyboardGetDeviceDataRaw = g_mouseGetDeviceDataRaw;
                hooked = true;
            } else {
                hooked |= create_hook(g_keyboardVtable[kGetDeviceDataIndex], reinterpret_cast<void *>(hkGetDeviceData),
                                      &g_keyboardGetDeviceDataRaw);
            }
        }
        if (g_keyboardVtable[kPollIndex] && g_keyboardVtable[kPollIndex] != g_mouseVtable[kPollIndex])
            create_hook(g_keyboardVtable[kPollIndex], reinterpret_cast<void *>(hkPoll));
    }
    if (g_mouseVtable[kAcquireIndex])
        create_hook(g_mouseVtable[kAcquireIndex], reinterpret_cast<void *>(hkAcquire));
    if (g_keyboardVtable[kAcquireIndex] && g_keyboardVtable[kAcquireIndex] != g_mouseVtable[kAcquireIndex])
        create_hook(g_keyboardVtable[kAcquireIndex], reinterpret_cast<void *>(hkAcquire));

    return hooked;
}

bool hook_win32_key_state() {
    return create_hook(ResolveApi("user32.dll", "GetKeyState"),
        reinterpret_cast<void*>(hkGetKeyState), &g_getKeyStateRaw)
        && create_hook(ResolveApi("user32.dll", "GetAsyncKeyState"),
            reinterpret_cast<void*>(hkGetAsyncKeyState), &g_getAsyncKeyStateRaw)
        && create_hook(ResolveApi("user32.dll", "GetKeyboardState"),
            reinterpret_cast<void*>(hkGetKeyboardState), &g_getKeyboardStateRaw);
}

bool hook_win32_cursor() {
    return create_hook(ResolveApi("user32.dll", "SetCursor"),
        reinterpret_cast<void*>(hkSetCursor), &g_setCursorRaw);
}

void hook_raw_input() {
    auto getRawInputData = reinterpret_cast<void *>(ResolveApi("user32.dll", "GetRawInputData"));
    auto getRawInputBuffer = reinterpret_cast<void *>(ResolveApi("user32.dll", "GetRawInputBuffer"));
    auto registerRawInputDevices = reinterpret_cast<void *>(ResolveApi("user32.dll", "RegisterRawInputDevices"));
    auto getRawInputDeviceInfoW = reinterpret_cast<void *>(ResolveApi("user32.dll", "GetRawInputDeviceInfoW"));
    auto getRawInputDeviceInfoA = reinterpret_cast<void *>(ResolveApi("user32.dll", "GetRawInputDeviceInfoA"));
    auto getRawInputDeviceList = reinterpret_cast<void *>(ResolveApi("user32.dll", "GetRawInputDeviceList"));
    auto getRegisteredRawInputDevices =
        reinterpret_cast<void *>(ResolveApi("user32.dll", "GetRegisteredRawInputDevices"));

    if (getRawInputData)
        create_hook(getRawInputData, reinterpret_cast<void *>(hkGetRawInputData), &g_getRawInputDataRaw);
    if (getRawInputBuffer)
        create_hook(getRawInputBuffer, reinterpret_cast<void *>(hkGetRawInputBuffer), &g_getRawInputBufferRaw);
    if (registerRawInputDevices)
        create_hook(registerRawInputDevices, reinterpret_cast<void *>(hkRegisterRawInputDevices),
                    &g_registerRawInputDevicesRaw);
    if (getRawInputDeviceInfoW)
        create_hook(getRawInputDeviceInfoW, reinterpret_cast<void *>(hkGetRawInputDeviceInfoW),
                    &g_getRawInputDeviceInfoWRaw);
    if (getRawInputDeviceInfoA)
        create_hook(getRawInputDeviceInfoA, reinterpret_cast<void *>(hkGetRawInputDeviceInfoA),
                    &g_getRawInputDeviceInfoARaw);
    if (getRawInputDeviceList)
        create_hook(getRawInputDeviceList, reinterpret_cast<void *>(hkGetRawInputDeviceList),
                    &g_getRawInputDeviceListRaw);
    if (getRegisteredRawInputDevices)
        create_hook(getRegisteredRawInputDevices, reinterpret_cast<void *>(hkGetRegisteredRawInputDevices),
                    &g_getRegisteredRawInputDevicesRaw);
}

void fill_mouse_state(DWORD size, LPVOID ptr) {
    // DirectInput 鼠标轴是相对移动量，读取后需要消费，避免同一次移动被重复返回。
    const LONG dx = InputHook::m_mouseState.lAxisX;
    const LONG dy = InputHook::m_mouseState.lAxisY;
    const LONG wheel = InputHook::consumeWheelDelta();
    InputHook::m_mouseState.lAxisX = 0;
    InputHook::m_mouseState.lAxisY = 0;

    if (size == sizeof(DIMOUSESTATE)) {
        DIMOUSESTATE state = {};
        state.lX = dx;
        state.lY = dy;
        state.lZ = wheel;
        state.rgbButtons[0] = InputHook::m_mouseState.abButtons[0];
        state.rgbButtons[1] = InputHook::m_mouseState.abButtons[1];
        state.rgbButtons[2] = InputHook::m_mouseState.abButtons[2];
        state.rgbButtons[3] = InputHook::m_mouseState.abButtons[3];
        memcpy(ptr, &state, sizeof(state));
    } else {
        DIMOUSESTATE2 state = {};
        state.lX = dx;
        state.lY = dy;
        state.lZ = wheel;
        state.rgbButtons[0] = InputHook::m_mouseState.abButtons[0];
        state.rgbButtons[1] = InputHook::m_mouseState.abButtons[1];
        state.rgbButtons[2] = InputHook::m_mouseState.abButtons[2];
        state.rgbButtons[3] = InputHook::m_mouseState.abButtons[3];
        state.rgbButtons[4] = InputHook::m_mouseState.abButtons[4];
        memcpy(ptr, &state, sizeof(state));
    }
}

void fill_keyboard_state(LPVOID ptr) {
    // DirectInput 键盘状态是 256 字节数组，最高位表示按下。
    memcpy(ptr, InputHook::m_keyboardState, 256);
}

HRESULT read_dinput_events(std::deque<DIDEVICEOBJECTDATA> &events, DWORD object_size, LPDIDEVICEOBJECTDATA data,
                           LPDWORD count, DWORD flags) {
    if (!count || object_size < sizeof(DIDEVICEOBJECTDATA))
        return DIERR_INVALIDPARAM;

    std::lock_guard<std::mutex> lock(g_eventMutex);
    const DWORD available = static_cast<DWORD>(events.size());
    const DWORD requested = *count;

    if (!data) {
        set_out(count, available);
        return DI_OK;
    }

    const DWORD copied = (std::min)(requested, available);
    for (DWORD i = 0; i < copied; ++i) {
        data[i] = events[i];
    }
    set_out(count, copied);

    // PEEK 只查看事件，不消费队列。
    if ((flags & DIGDD_PEEK) == 0) {
        for (DWORD i = 0; i < copied; ++i) {
            events.pop_front();
        }
    }
    return copied < available ? DI_BUFFEROVERFLOW : DI_OK;
}

RAWINPUT make_raw_mouse(LONG dx, LONG dy, USHORT button_flags, USHORT button_data) {
    RAWINPUT raw = {};
    raw.header.dwType = RIM_TYPEMOUSE;
    raw.header.dwSize = sizeof(RAWINPUT);
    raw.header.hDevice = reinterpret_cast<HANDLE>(kFakeRawMouseDevice);
    raw.header.wParam = RIM_INPUT;
    raw.data.mouse.usFlags = MOUSE_MOVE_RELATIVE;
    raw.data.mouse.usButtonFlags = button_flags;
    raw.data.mouse.usButtonData = button_data;
    raw.data.mouse.lLastX = dx;
    raw.data.mouse.lLastY = dy;
    return raw;
}

RAWINPUT make_raw_keyboard(WPARAM vk, bool down) {
    RAWINPUT raw = {};
    raw.header.dwType = RIM_TYPEKEYBOARD;
    raw.header.dwSize = sizeof(RAWINPUT);
    raw.header.hDevice = reinterpret_cast<HANDLE>(kFakeRawKeyboardDevice);
    raw.header.wParam = RIM_INPUT;
    raw.data.keyboard.MakeCode = key_message::ScanCode(static_cast<UINT>(vk));
    raw.data.keyboard.Flags = static_cast<USHORT>(
        (down ? RI_KEY_MAKE : RI_KEY_BREAK) |
        (key_message::IsExtendedVirtualKey(static_cast<UINT>(vk)) ? RI_KEY_E0 : 0));
    raw.data.keyboard.VKey = static_cast<USHORT>(vk);
    raw.data.keyboard.Message = down ? WM_KEYDOWN : WM_KEYUP;
    return raw;
}

UINT write_raw_input(const RAWINPUT &raw, UINT command, LPVOID data, PUINT size) {
    const UINT bytes = command == RID_HEADER ? sizeof(RAWINPUTHEADER) : sizeof(RAWINPUT);
    if (!size)
        return static_cast<UINT>(-1);
    if (!data) {
        set_out(size, bytes);
        return 0;
    }
    if (*size < bytes) {
        set_out(size, bytes);
        return static_cast<UINT>(-1);
    }

    if (command == RID_HEADER)
        memcpy(data, &raw.header, sizeof(RAWINPUTHEADER));
    else
        memcpy(data, &raw, sizeof(RAWINPUT));
    set_out(size, bytes);
    return bytes;
}

bool real_raw_input_locked(HRAWINPUT raw_input) {
    if (!has_input_lock())
        return false;
    if (!g_getRawInputDataRaw)
        return true;

    RAWINPUTHEADER header = {};
    UINT header_size = sizeof(header);
    const UINT ret = reinterpret_cast<GetRawInputDataFn>(g_getRawInputDataRaw)(
        raw_input, RID_HEADER, &header, &header_size, sizeof(RAWINPUTHEADER));
    if (ret == sizeof(RAWINPUTHEADER))
        return raw_type_locked(header.dwType);

    return InputHook::mouseLocked() && InputHook::keyboardLocked();
}

UINT read_filtered_raw_input_buffer(PRAWINPUT data, PUINT size, UINT header_size) {
    if (!g_getRawInputBufferRaw)
        return empty_raw_input(size);
    if (!data)
        return reinterpret_cast<GetRawInputBufferFn>(g_getRawInputBufferRaw)(data, size, header_size);

    const UINT capacity_bytes = *size;
    if (capacity_bytes == 0)
        return empty_raw_input(size);

    std::vector<BYTE> buffer(capacity_bytes);
    UINT read_bytes = capacity_bytes;
    const UINT count = reinterpret_cast<GetRawInputBufferFn>(g_getRawInputBufferRaw)(
        reinterpret_cast<PRAWINPUT>(buffer.data()), &read_bytes, header_size);
    if (count == static_cast<UINT>(-1))
        return count;

    BYTE *src = buffer.data();
    BYTE *end = buffer.data() + read_bytes;
    BYTE *dst = reinterpret_cast<BYTE *>(data);
    UINT written_count = 0;
    UINT written_bytes = 0;
    for (UINT i = 0; i < count && src + sizeof(RAWINPUTHEADER) <= end; ++i) {
        auto *raw = reinterpret_cast<PRAWINPUT>(src);
        const UINT raw_size = raw->header.dwSize;
        if (raw_size < sizeof(RAWINPUTHEADER) || src + raw_size > end)
            break;

        const UINT aligned_size = raw_input_aligned_size(raw_size);
        if (!raw_type_locked(raw->header.dwType) && written_bytes + aligned_size <= capacity_bytes) {
            std::memmove(dst + written_bytes, src, raw_size);
            if (aligned_size > raw_size)
                std::memset(dst + written_bytes + raw_size, 0, aligned_size - raw_size);
            written_bytes += aligned_size;
            ++written_count;
        }

        BYTE *next_src = src + aligned_size;
        if (next_src <= src || next_src > end)
            break;
        src = next_src;
    }

    set_out(size, written_bytes);
    return written_count;
}

RID_DEVICE_INFO make_raw_device_info(HANDLE device) {
    RID_DEVICE_INFO info = {};
    info.cbSize = sizeof(info);
    if (fake_mouse_device(device)) {
        info.dwType = RIM_TYPEMOUSE;
        info.mouse.dwId = 1;
        info.mouse.dwNumberOfButtons = 5;
        info.mouse.dwSampleRate = 125;
        info.mouse.fHasHorizontalWheel = FALSE;
    } else {
        info.dwType = RIM_TYPEKEYBOARD;
        info.keyboard.dwType = 4;
        info.keyboard.dwSubType = 0;
        info.keyboard.dwKeyboardMode = 1;
        info.keyboard.dwNumberOfFunctionKeys = 12;
        info.keyboard.dwNumberOfIndicators = 3;
        info.keyboard.dwNumberOfKeysTotal = 104;
    }
    return info;
}

template <class CharT>
UINT write_raw_device_name(const CharT *name, LPVOID data, PUINT size) {
    const UINT chars = static_cast<UINT>(std::char_traits<CharT>::length(name) + 1);
    if (!size)
        return static_cast<UINT>(-1);
    if (!data) {
        set_out(size, chars);
        return 0;
    }
    if (*size < chars) {
        set_out(size, chars);
        return static_cast<UINT>(-1);
    }
    memcpy(data, name, chars * sizeof(CharT));
    set_out(size, chars);
    return chars;
}

UINT write_raw_device_info(HANDLE device, LPVOID data, PUINT size) {
    if (!size)
        return static_cast<UINT>(-1);
    if (!data) {
        set_out(size, sizeof(RID_DEVICE_INFO));
        return 0;
    }
    if (*size < sizeof(RID_DEVICE_INFO)) {
        set_out(size, sizeof(RID_DEVICE_INFO));
        return static_cast<UINT>(-1);
    }

    auto *info = static_cast<RID_DEVICE_INFO *>(data);
    if (info->cbSize != sizeof(RID_DEVICE_INFO))
        info->cbSize = sizeof(RID_DEVICE_INFO);
    *info = make_raw_device_info(device);
    set_out(size, sizeof(RID_DEVICE_INFO));
    return sizeof(RID_DEVICE_INFO);
}

UINT write_fake_raw_device_info_w(HANDLE device, UINT command, LPVOID data, PUINT size) {
    if (command == RIDI_DEVICENAME)
        return write_raw_device_name(fake_mouse_device(device) ? kFakeMouseName : kFakeKeyboardName, data, size);
    if (command == RIDI_DEVICEINFO)
        return write_raw_device_info(device, data, size);
    return static_cast<UINT>(-1);
}

UINT write_fake_raw_device_info_a(HANDLE device, UINT command, LPVOID data, PUINT size) {
    if (command == RIDI_DEVICENAME)
        return write_raw_device_name(fake_mouse_device(device) ? kFakeMouseNameA : kFakeKeyboardNameA, data, size);
    if (command == RIDI_DEVICEINFO)
        return write_raw_device_info(device, data, size);
    return static_cast<UINT>(-1);
}

UINT write_registered_raw_devices(PRAWINPUTDEVICE devices, PUINT count, UINT size) {
    if (!count || size != sizeof(RAWINPUTDEVICE))
        return static_cast<UINT>(-1);

    RAWINPUTDEVICE registered[2] = {};
    UINT available = 0;
    if (g_rawMouseRegistered)
        registered[available++] = g_registeredMouse;
    if (g_rawKeyboardRegistered)
        registered[available++] = g_registeredKeyboard;

    if (!devices) {
        set_out(count, available);
        return 0;
    }
    if (*count < available) {
        set_out(count, available);
        return static_cast<UINT>(-1);
    }

    for (UINT i = 0; i < available; ++i)
        devices[i] = registered[i];
    set_out(count, available);
    return available;
}

UINT write_raw_device_list(PRAWINPUTDEVICELIST devices, PUINT count, UINT size) {
    if (!count || size != sizeof(RAWINPUTDEVICELIST))
        return static_cast<UINT>(-1);

    constexpr UINT available = 2;
    if (!devices) {
        set_out(count, available);
        return 0;
    }
    if (*count < available) {
        set_out(count, available);
        return static_cast<UINT>(-1);
    }

    devices[0].hDevice = reinterpret_cast<HANDLE>(kFakeRawMouseDevice);
    devices[0].dwType = RIM_TYPEMOUSE;
    devices[1].hDevice = reinterpret_cast<HANDLE>(kFakeRawKeyboardDevice);
    devices[1].dwType = RIM_TYPEKEYBOARD;
    set_out(count, available);
    return available;
}

UINT append_fake_raw_device_list(PRAWINPUTDEVICELIST devices, PUINT count, UINT size) {
    if (!count || size != sizeof(RAWINPUTDEVICELIST))
        return static_cast<UINT>(-1);

    if (!g_getRawInputDeviceListRaw)
        return write_raw_device_list(devices, count, size);

    UINT real_count = 0;
    const UINT query_ret =
        reinterpret_cast<GetRawInputDeviceListFn>(g_getRawInputDeviceListRaw)(nullptr, &real_count, size);
    if (query_ret == static_cast<UINT>(-1))
        return write_raw_device_list(devices, count, size);

    const UINT total = real_count + 2;
    if (!devices) {
        set_out(count, total);
        return 0;
    }
    if (*count < total) {
        set_out(count, total);
        return static_cast<UINT>(-1);
    }

    UINT written_real = real_count;
    if (real_count > 0) {
        const UINT real_ret =
            reinterpret_cast<GetRawInputDeviceListFn>(g_getRawInputDeviceListRaw)(devices, &written_real, size);
        if (real_ret == static_cast<UINT>(-1))
            written_real = 0;
    }

    devices[written_real].hDevice = reinterpret_cast<HANDLE>(kFakeRawMouseDevice);
    devices[written_real].dwType = RIM_TYPEMOUSE;
    devices[written_real + 1].hDevice = reinterpret_cast<HANDLE>(kFakeRawKeyboardDevice);
    devices[written_real + 1].dwType = RIM_TYPEKEYBOARD;
    const UINT written_total = written_real + 2;
    set_out(count, written_total);
    return written_total;
}

BYTE dik_code(WPARAM vk) {
    return key_message::DirectInputScanCode(static_cast<UINT>(vk));
}

LPARAM make_key_lparam(WPARAM vk, bool up) {
    return key_message::BuildKeyLParam(static_cast<UINT>(vk), up);
}

LPARAM client_to_screen_lparam(HWND hwnd, LPARAM lparam) {
    POINT pt{static_cast<SHORT>(LOWORD(lparam)), static_cast<SHORT>(HIWORD(lparam))};
    ::ClientToScreen(hwnd, &pt);
    return MAKELPARAM(pt.x, pt.y);
}

WNDPROC original_proc(HWND hwnd) {
    std::lock_guard<std::mutex> lock(g_windowMutex);
    const auto record = g_windowProcedures.find(hwnd);
    return record == g_windowProcedures.end() ? nullptr : record->second.original;
}

bool window_attached(HWND hwnd) {
    const auto record = g_windowProcedures.find(hwnd);
    return record != g_windowProcedures.end() && record->second.installed;
}

void dispatch_window_message(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    // 直接交给原窗口过程，避免异步队列里的真实鼠标消息覆盖脚本坐标。
    const auto original = original_proc(hwnd);
    if (!original) return;
    wpf_input::DispatchScope scope;
    wpf_input::PrepareMessage(hwnd, message, lparam, original);
    ::CallWindowProc(original, hwnd, message, wparam, lparam);
    if (message == WM_KEYDOWN) wpf_input::TranslateKey(wparam, lparam);
}

} // namespace

namespace {
void reset_device_hooks() {
    InputHook::input_hwnd = nullptr;
    g_mouseGetDeviceStateRaw = nullptr;
    g_keyboardGetDeviceStateRaw = nullptr;
    g_mouseGetDeviceDataRaw = nullptr;
    g_keyboardGetDeviceDataRaw = nullptr;
    g_getKeyStateRaw = nullptr;
    g_getAsyncKeyStateRaw = nullptr;
    g_getKeyboardStateRaw = nullptr;
    g_getRawInputDataRaw = nullptr;
}
void reset_raw_hooks() {
    g_getRawInputBufferRaw = nullptr;
    g_registerRawInputDevicesRaw = nullptr;
    g_getRawInputDeviceInfoWRaw = nullptr;
    g_getRawInputDeviceInfoARaw = nullptr;
    g_getRawInputDeviceListRaw = nullptr;
    g_getRegisteredRawInputDevicesRaw = nullptr;
    g_setCursorRaw = nullptr;
    g_mouseVtable = {};
    g_keyboardVtable = {};
    g_mouseVtablePtr = nullptr;
    g_keyboardVtablePtr = nullptr;
}
void reset_event_queues() {
    std::lock_guard<std::mutex> lock(g_eventMutex);
    g_mouseEvents.clear();
    g_keyboardEvents.clear();
    g_rawEvents.clear();
    g_retiredRawCount = 0;
    g_registeredMouse = {};
    g_registeredKeyboard = {};
    g_rawMouseRegistered = false;
    g_rawKeyboardRegistered = false;
}

void reset_input_state() {
    memset(&InputHook::m_mouseState, 0, sizeof(InputHook::m_mouseState));
    memset(InputHook::m_vkState, 0, sizeof(InputHook::m_vkState));
    memset(InputHook::m_keyboardState, 0, sizeof(InputHook::m_keyboardState));
    InputHook::m_lastMouseX = 0;
    InputHook::m_lastMouseY = 0;
    InputHook::m_wheelDelta = 0;
    InputHook::m_cursor = nullptr;
    InputHook::m_cursorVisible = false;
    InputHook::m_cursorHash = 0;
    InputHook::m_cursorMeta = 0;
}
bool install_input_hooks() {
    if (!hook_dinput()) setlog("input hook dinput setup failed");
    if (!hook_win32_key_state() || !hook_win32_cursor()) return false;
    hook_raw_input();
    return true;
}

bool ensure_wpf_hooks(bool isWpf) {
    if (!isWpf || g_wpfHooksEnabled) return true;
    g_wpfHooksEnabled = wpf_input::InstallHooks(create_hook) && enable_input_hooks();
    return g_wpfHooksEnabled;
}

bool attach_window(HWND hwnd) {
    std::lock_guard<std::mutex> lock(g_windowMutex);
    // Detached records allow an already-entered callback to finish forwarding. Once a
    // window has been destroyed its UI thread can have no such callback awaiting lookup.
    for (auto it = g_windowProcedures.begin(); it != g_windowProcedures.end();) {
        if (!it->second.installed && !IsWindow(it->first)) it = g_windowProcedures.erase(it);
        else ++it;
    }
    if (window_attached(hwnd)) return true;
    auto record = g_windowProcedures.end();
    try {
        record = g_windowProcedures.try_emplace(hwnd).first;
    } catch (const std::bad_alloc&) {
        return false;
    }
    const auto original = SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(gosfWndProc));
    if (!original) return false;
    record->second.original = reinterpret_cast<WNDPROC>(original);
    record->second.installed = true;
    return true;
}

bool detach_window(HWND hwnd) {
    const auto record = g_windowProcedures.find(hwnd);
    if (record == g_windowProcedures.end() || !record->second.installed) return true;
    // A newer subclass may have saved our procedure. Keep forwarding for its lifetime.
    if (GetWindowLongPtrW(hwnd, GWLP_WNDPROC) != reinterpret_cast<LONG_PTR>(gosfWndProc)) return true;
    if (!SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(record->second.original)))
        return !IsWindow(hwnd);
    record->second.installed = false;
    return true;
}

bool local_window(HWND hwnd) {
    DWORD pid = 0;
    return GetWindowThreadProcessId(hwnd, &pid) && pid == GetCurrentProcessId();
}

bool old_window_ready(HWND hwnd, bool unbinding = false) {
    if (g_inputWindowDestroyed) return true;
    DWORD_PTR ready = 0;
    const auto sent = input::message::SendWithPendingRetry(hwnd, g_prepareSwitchMessage, unbinding, 0,
        SMTO_BLOCK | SMTO_ABORTIFHUNG, ready);
    return (sent && ready == 1) || g_inputWindowDestroyed;
}
}

int InputHook::setup(HWND hwnd) {
    if (!local_window(hwnd)) return 0;
    RuntimeEnvironment::m_showErrorMsg = 0;
    if (!g_prepareSwitchMessage)
        g_prepareSwitchMessage = RegisterWindowMessageW(L"Gosf.Input.Automation.PrepareSwitch.v1");
    if (!g_prepareSwitchMessage || !AcquireMinHook()) return 0;
    reset_input_state();
    const bool isWpf = wpf_input::IsWpfWindow(hwnd);
    if (!install_input_hooks() || !enable_input_hooks() || !ensure_wpf_hooks(isWpf) || !attach_window(hwnd)) {
        release();
        return 0;
    }
    {
        std::lock_guard<std::mutex> lock(g_windowMutex);
        if (window_attached(hwnd)) {
            wpf_input::SetTarget(isWpf ? hwnd : nullptr);
            g_inputWindowDestroyed = false;
            input_hwnd = hwnd;
            return 1;
        }
    }
    release();
    return 0;
}

bool InputHook::boundTo(HWND hwnd) {
    std::lock_guard<std::mutex> lock(g_windowMutex);
    return input_hwnd == hwnd && !g_inputWindowDestroyed && window_attached(hwnd);
}

int InputHook::switchTarget(HWND from, HWND to) {
    if (input_hwnd != from || !local_window(to)) return 0;
    if (!g_inputWindowDestroyed) {
        if (!local_window(from)) return 0;
    }
    const bool isWpf = wpf_input::IsWpfWindow(to);
    if (!ensure_wpf_hooks(isWpf) || !attach_window(to)) return 0;

    // Only the old UI thread can confirm that a synthetic callback/gesture has finished.
    if (!old_window_ready(from)) {
        std::lock_guard<std::mutex> lock(g_windowMutex);
        detach_window(to);
        return 0;
    }
    std::lock_guard<std::mutex> windowLock(g_windowMutex);
    if (g_releaseOwner || !window_attached(to) || !local_window(to) || (!g_inputWindowDestroyed && !detach_window(from))) {
        detach_window(to);
        return 0;
    }
    {
        std::lock_guard<std::mutex> lock(g_eventMutex);
        g_keyboardEvents.clear();
        g_mouseEvents.clear();
        g_retiredRawCount = g_rawEvents.size();
    }
    reset_input_state();
    wpf_input::SetTarget(isWpf ? to : nullptr);
    g_inputWindowDestroyed = false;
    input_hwnd = to;
    return 1;
}

int InputHook::release() {
    const HWND pending = g_releaseOwner;
    if (pending) {
        if (!old_window_ready(pending, true)) return 0;
    } else if (!wpf_input::RequestCleanup()) return 0;
    {
        std::lock_guard<std::mutex> lock(g_windowMutex);
        if (g_releaseOwner || (!g_inputWindowDestroyed && !detach_window(input_hwnd))) return 0;
        input_hwnd = nullptr;
    }
    remove_input_hooks();
    ReleaseMinHook();
    g_wpfHooksEnabled = false;
    wpf_input::SetTarget(nullptr);
    reset_device_hooks();
    reset_raw_hooks();
    reset_event_queues();
    reset_input_state();
    m_inputLock = 0;
    return 1;
}

int InputHook::lockInput(int lock) {
    if (lock < 0 || lock > 3)
        return 0;
    m_inputLock = lock;
    return 1;
}

bool InputHook::mouseLocked() {
    return m_inputLock == 1 || m_inputLock == 2;
}

bool InputHook::keyboardLocked() {
    return m_inputLock == 1 || m_inputLock == 3;
}

void InputHook::moveTo(LPARAM lp) {
    const SHORT x = static_cast<SHORT>(LOWORD(lp));
    const SHORT y = static_cast<SHORT>(HIWORD(lp));
    const LONG dx = x - m_lastMouseX;
    const LONG dy = y - m_lastMouseY;
    m_mouseState.lAxisX += dx;
    m_mouseState.lAxisY += dy;
    m_lastMouseX = x;
    m_lastMouseY = y;

    if (dx == 0 && dy == 0)
        return;

    std::lock_guard<std::mutex> lock(g_eventMutex);
    // Buffered DirectInput 读取的是事件队列，Raw Input 读取的是 WM_INPUT 后的原始包。
    if (dx != 0)
        push_dinput_event(g_mouseEvents, DIMOFS_X, static_cast<DWORD>(dx));
    if (dy != 0)
        push_dinput_event(g_mouseEvents, DIMOFS_Y, static_cast<DWORD>(dy));
    push_raw_event(make_raw_mouse(dx, dy, 0, 0));
}

void InputHook::button(LPARAM lp, int key, bool down) {
    moveTo(lp);
    if (0 <= key && key < 5) {
        m_mouseState.abButtons[key] = down ? 0x80 : 0;
        static constexpr int vk_buttons[] = {VK_LBUTTON, VK_MBUTTON, VK_RBUTTON, VK_XBUTTON1, VK_XBUTTON2};
        m_vkState[vk_buttons[key]] = down ? 0x80 : 0;
        std::lock_guard<std::mutex> lock(g_eventMutex);
        push_dinput_event(g_mouseEvents, mouse_button_offset(key), down ? 0x80 : 0);

        static constexpr USHORT down_flags[] = {RI_MOUSE_LEFT_BUTTON_DOWN, RI_MOUSE_MIDDLE_BUTTON_DOWN,
                                                RI_MOUSE_RIGHT_BUTTON_DOWN, RI_MOUSE_BUTTON_4_DOWN,
                                                RI_MOUSE_BUTTON_5_DOWN};
        static constexpr USHORT up_flags[] = {RI_MOUSE_LEFT_BUTTON_UP, RI_MOUSE_MIDDLE_BUTTON_UP,
                                              RI_MOUSE_RIGHT_BUTTON_UP, RI_MOUSE_BUTTON_4_UP, RI_MOUSE_BUTTON_5_UP};
        push_raw_event(make_raw_mouse(0, 0, down ? down_flags[key] : up_flags[key], 0));
    }
}

void InputHook::updateWheel(WPARAM wp, LPARAM lp, bool horizontal) {
    moveTo(lp);
    const SHORT delta = static_cast<SHORT>(HIWORD(wp));
    m_wheelDelta += delta;
    std::lock_guard<std::mutex> lock(g_eventMutex);
    push_dinput_event(g_mouseEvents, DIMOFS_Z, static_cast<DWORD>(static_cast<LONG>(delta)));
    push_raw_event(make_raw_mouse(0, 0, horizontal ? RI_MOUSE_HWHEEL : RI_MOUSE_WHEEL, static_cast<USHORT>(delta)));
}

LONG InputHook::consumeWheelDelta() {
    const LONG delta = m_wheelDelta;
    m_wheelDelta = 0;
    return delta;
}

namespace {
void synchronize_modifier(WPARAM vk, int generic, int left, int right, BYTE value) {
    auto* state = InputHook::m_vkState;
    if (vk == generic) state[left] = value;
    if (vk == generic || vk == left || vk == right)
        state[generic] = state[left] | state[right];
}

void update_virtual_key(WPARAM vk, bool down) {
    const BYTE value = down ? 0x80 : 0;
    const bool toggle = vk == VK_CAPITAL || vk == VK_NUMLOCK || vk == VK_SCROLL;
    const BYTE low = (InputHook::m_vkState[vk] & 1)
        ^ (toggle && down && !InputHook::isKeyDown(static_cast<int>(vk)) ? 1 : 0);
    InputHook::m_vkState[vk] = value | low;
    synchronize_modifier(vk, VK_SHIFT, VK_LSHIFT, VK_RSHIFT, value);
    synchronize_modifier(vk, VK_CONTROL, VK_LCONTROL, VK_RCONTROL, value);
    synchronize_modifier(vk, VK_MENU, VK_LMENU, VK_RMENU, value);
}
}

void InputHook::updateKey(WPARAM vk, bool down) {
    if (vk >= 256)
        return;

    const BYTE value = down ? 0x80 : 0;
    update_virtual_key(vk, down);

    // DirectInput 键盘数组使用 DIK/扫描码下标，不能直接拿 VK 当下标。
    const BYTE dik = dik_code(vk);
    if (dik != 0) {
        m_keyboardState[dik] = value;
        std::lock_guard<std::mutex> lock(g_eventMutex);
        push_dinput_event(g_keyboardEvents, dik, key_data(down));
        push_raw_event(make_raw_keyboard(vk, down));
    }
}

bool InputHook::isKeyDown(int vk) {
    return 0 <= vk && vk < 256 && (m_vkState[vk] & 0x80);
}

void InputHook::updateCursor(HCURSOR cursor, bool visible) {
    m_cursor = cursor;
    m_cursorVisible = visible;

    CursorShapeInfo info;
    if (cursor && cursor_shape::FromCursor(cursor, visible, info)) {
        m_cursorHash = info.hash;
        m_cursorMeta = cursor_shape::PackMeta(info, true);
        return;
    }

    // SetCursor(NULL) 表示目标隐藏系统光标，这是一个有效状态。
    info.visible = false;
    m_cursorHash = 0;
    m_cursorMeta = cursor_shape::PackMeta(info, cursor == nullptr);
}

unsigned long long InputHook::cursorShapeHash() {
    return m_cursorHash;
}

unsigned long long InputHook::cursorShapeMeta() {
    return m_cursorMeta;
}

namespace {

HRESULT __stdcall hkAcquire(IDirectInputDevice8W *) {
    return DI_OK;
}

HRESULT __stdcall hkPoll(IDirectInputDevice8W *) {
    return DI_OK;
}

HRESULT __stdcall hkGetDeviceState(IDirectInputDevice8W *device, DWORD size, LPVOID ptr) {
    bool is_mouse = false;
    bool is_keyboard = false;
    const bool known_device = dinput_device_kind(device, is_mouse, is_keyboard);

    if (ptr && (is_keyboard || (!known_device && size == 256)) && size == 256) {
        fill_keyboard_state(ptr);
        return DI_OK;
    }
    if (ptr && (is_mouse || (!known_device && same_vtable(device, g_mouseVtablePtr))) &&
        (size == sizeof(DIMOUSESTATE) || size == sizeof(DIMOUSESTATE2))) {
        fill_mouse_state(size, ptr);
        return DI_OK;
    }

    void *raw = g_mouseGetDeviceStateRaw;
    if (same_vtable(device, g_keyboardVtablePtr) && g_keyboardGetDeviceStateRaw)
        raw = g_keyboardGetDeviceStateRaw;
    if (raw)
        return reinterpret_cast<GetDeviceStateFn>(raw)(device, size, ptr);
    return DIERR_NOTINITIALIZED;
}

HRESULT __stdcall hkGetDeviceData(IDirectInputDevice8W *device, DWORD object_size, LPDIDEVICEOBJECTDATA data,
                                  LPDWORD count, DWORD flags) {
    bool is_mouse = false;
    bool is_keyboard = false;
    const bool known_device = dinput_device_kind(device, is_mouse, is_keyboard);
    if (is_keyboard)
        return read_dinput_events(g_keyboardEvents, object_size, data, count, flags);
    if (is_mouse)
        return read_dinput_events(g_mouseEvents, object_size, data, count, flags);
    if (!known_device && same_vtable(device, g_keyboardVtablePtr))
        return read_dinput_events(g_keyboardEvents, object_size, data, count, flags);
    if (!known_device && same_vtable(device, g_mouseVtablePtr))
        return read_dinput_events(g_mouseEvents, object_size, data, count, flags);

    void *raw = g_mouseGetDeviceDataRaw;
    if (same_vtable(device, g_keyboardVtablePtr) && g_keyboardGetDeviceDataRaw)
        raw = g_keyboardGetDeviceDataRaw;
    if (raw)
        return reinterpret_cast<GetDeviceDataFn>(raw)(device, object_size, data, count, flags);
    return DIERR_NOTINITIALIZED;
}

SHORT WINAPI hkGetKeyState(int vk) {
    const bool simulated = wpf_input::ActiveThread();
    if (wpf_input::HasTarget() && !simulated)
        return reinterpret_cast<GetKeyStateFn>(g_getKeyStateRaw)(vk);
    if (simulated && vk >= 0 && vk < 256)
        return static_cast<SHORT>((InputHook::m_vkState[vk] & 1) | (InputHook::isKeyDown(vk) ? 0x8000 : 0));
    SHORT original = 0;
    if (!simulated && !virtual_key_locked(vk) && g_getKeyStateRaw)
        original = reinterpret_cast<GetKeyStateFn>(g_getKeyStateRaw)(vk);
    if (InputHook::isKeyDown(vk))
        return static_cast<SHORT>(original | 0x8000);
    return original;
}

SHORT WINAPI hkGetAsyncKeyState(int vk) {
    const bool simulated = wpf_input::ActiveThread();
    if (wpf_input::HasTarget() && !simulated)
        return reinterpret_cast<GetKeyStateFn>(g_getAsyncKeyStateRaw)(vk);
    SHORT original = 0;
    if (!simulated && !virtual_key_locked(vk) && g_getAsyncKeyStateRaw)
        original = reinterpret_cast<GetKeyStateFn>(g_getAsyncKeyStateRaw)(vk);
    if (InputHook::isKeyDown(vk))
        return static_cast<SHORT>(original | 0x8000);
    return original;
}

BOOL WINAPI hkGetKeyboardState(PBYTE key_state) {
    if (!key_state)
        return FALSE;

    if (wpf_input::ActiveThread()) {
        memcpy(key_state, InputHook::m_vkState, 256);
        return TRUE;
    }
    if (wpf_input::HasTarget())
        return reinterpret_cast<GetKeyboardStateFn>(g_getKeyboardStateRaw)(key_state);
    BOOL ret = TRUE;
    if (g_getKeyboardStateRaw)
        ret = reinterpret_cast<GetKeyboardStateFn>(g_getKeyboardStateRaw)(key_state);
    else
        memset(key_state, 0, 256);

    for (int i = 0; i < 256; ++i) {
        if (virtual_key_locked(i))
            key_state[i] &= 0x7F;
        if (InputHook::m_vkState[i] & 0x80)
            key_state[i] |= 0x80;
    }
    return ret;
}

HCURSOR WINAPI hkSetCursor(HCURSOR cursor) {
    HCURSOR ret = nullptr;
    if (wpf_input::Dispatching()) ret = InputHook::m_cursor;
    else if (g_setCursorRaw)
        ret = reinterpret_cast<SetCursorFn>(g_setCursorRaw)(cursor);

    InputHook::updateCursor(cursor, cursor != nullptr);
    return ret;
}

UINT WINAPI hkGetRawInputData(HRAWINPUT raw_input, UINT command, LPVOID data, PUINT size, UINT header_size) {
    if (fake_raw_handle(raw_input)) {
        if (header_size != sizeof(RAWINPUTHEADER))
            return static_cast<UINT>(-1);

        std::lock_guard<std::mutex> lock(g_eventMutex);
        // 这是脚本自己压进来的 Raw Input，锁定外部输入时也要放行。
        auto it = find_raw_event(raw_input);
        if (it == g_rawEvents.end()) return static_cast<UINT>(-1);
        const UINT ret = write_raw_input(it->second, command, data, size);
        if (ret != static_cast<UINT>(-1) && command == RID_INPUT && data) {
            if (it < g_rawEvents.begin() + g_retiredRawCount) --g_retiredRawCount;
            g_rawEvents.erase(it);
        }
        return ret;
    }

    if (real_raw_input_locked(raw_input))
        return blocked_raw_input_data(data, size);

    if (g_getRawInputDataRaw)
        return reinterpret_cast<GetRawInputDataFn>(g_getRawInputDataRaw)(raw_input, command, data, size, header_size);
    return static_cast<UINT>(-1);
}

UINT WINAPI hkGetRawInputBuffer(PRAWINPUT data, PUINT size, UINT header_size) {
    if (!size || header_size != sizeof(RAWINPUTHEADER))
        return static_cast<UINT>(-1);

    std::lock_guard<std::mutex> lock(g_eventMutex);
    const UINT available = static_cast<UINT>(g_rawEvents.size() - g_retiredRawCount);
    if (!data) {
        if (available > 0) {
            set_out(size, sizeof(RAWINPUT));
            return 0;
        }
        if (InputHook::mouseLocked() && InputHook::keyboardLocked())
            return empty_raw_input(size);
        if (g_getRawInputBufferRaw)
            return reinterpret_cast<GetRawInputBufferFn>(g_getRawInputBufferRaw)(data, size, header_size);
        set_out(size, 0);
        return 0;
    }

    const UINT capacity = *size / sizeof(RAWINPUT);
    const UINT copied = (std::min)(capacity, available);
    for (UINT i = 0; i < copied; ++i) {
        data[i] = g_rawEvents[g_retiredRawCount + i].second;
    }
    const auto first = g_rawEvents.begin() + g_retiredRawCount;
    g_rawEvents.erase(first, first + copied);
    set_out(size, copied * sizeof(RAWINPUT));

    if (copied > 0 || !g_getRawInputBufferRaw)
        return copied;
    if (has_input_lock())
        return read_filtered_raw_input_buffer(data, size, header_size);
    return reinterpret_cast<GetRawInputBufferFn>(g_getRawInputBufferRaw)(data, size, header_size);
}

BOOL WINAPI hkRegisterRawInputDevices(PCRAWINPUTDEVICE devices, UINT count, UINT size) {
    if (!devices || size != sizeof(RAWINPUTDEVICE))
        return FALSE;

    bool handled = false;
    {
        std::lock_guard<std::mutex> lock(g_eventMutex);
        for (UINT i = 0; i < count; ++i) {
            const RAWINPUTDEVICE &device = devices[i];
            if (raw_usage_is_mouse(device)) {
                handled = true;
                g_rawMouseRegistered = (device.dwFlags & RIDEV_REMOVE) == 0;
                g_registeredMouse = make_registered_device(kHidUsageMouse, device.hwndTarget);
                g_registeredMouse.dwFlags = device.dwFlags;
            } else if (raw_usage_is_keyboard(device)) {
                handled = true;
                g_rawKeyboardRegistered = (device.dwFlags & RIDEV_REMOVE) == 0;
                g_registeredKeyboard = make_registered_device(kHidUsageKeyboard, device.hwndTarget);
                g_registeredKeyboard.dwFlags = device.dwFlags;
            }
        }
    }

    BOOL ret = FALSE;
    if (g_registerRawInputDevicesRaw)
        ret = reinterpret_cast<RegisterRawInputDevicesFn>(g_registerRawInputDevicesRaw)(devices, count, size);
    return ret || handled;
}

UINT WINAPI hkGetRawInputDeviceInfoW(HANDLE device, UINT command, LPVOID data, PUINT size) {
    if (fake_raw_device(device))
        return write_fake_raw_device_info_w(device, command, data, size);
    if (g_getRawInputDeviceInfoWRaw)
        return reinterpret_cast<GetRawInputDeviceInfoWFn>(g_getRawInputDeviceInfoWRaw)(device, command, data, size);
    return static_cast<UINT>(-1);
}

UINT WINAPI hkGetRawInputDeviceInfoA(HANDLE device, UINT command, LPVOID data, PUINT size) {
    if (fake_raw_device(device))
        return write_fake_raw_device_info_a(device, command, data, size);
    if (g_getRawInputDeviceInfoARaw)
        return reinterpret_cast<GetRawInputDeviceInfoAFn>(g_getRawInputDeviceInfoARaw)(device, command, data, size);
    return static_cast<UINT>(-1);
}

UINT WINAPI hkGetRawInputDeviceList(PRAWINPUTDEVICELIST devices, PUINT count, UINT size) {
    if (count && size == sizeof(RAWINPUTDEVICELIST))
        return append_fake_raw_device_list(devices, count, size);

    if (g_getRawInputDeviceListRaw)
        return reinterpret_cast<GetRawInputDeviceListFn>(g_getRawInputDeviceListRaw)(devices, count, size);
    return static_cast<UINT>(-1);
}

UINT WINAPI hkGetRegisteredRawInputDevices(PRAWINPUTDEVICE devices, PUINT count, UINT size) {
    {
        std::lock_guard<std::mutex> lock(g_eventMutex);
        if (write_registered_raw_devices(devices, count, size) != static_cast<UINT>(-1))
            return devices ? *count : 0;
    }
    if (g_getRegisteredRawInputDevicesRaw)
        return reinterpret_cast<GetRegisteredRawInputDevicesFn>(g_getRegisteredRawInputDevicesRaw)(devices, count, size);
    return static_cast<UINT>(-1);
}

bool dispatch_left_button(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
    case GOSF_WM_LBUTTONDOWN:
        InputHook::button(lparam, 0, true);
        dispatch_window_message(hwnd, WM_LBUTTONDOWN, wparam ? wparam : MK_LBUTTON, lparam);
        return 1;
    case GOSF_WM_LBUTTONDBLCLK:
        InputHook::button(lparam, 0, true);
        dispatch_window_message(hwnd, WM_LBUTTONDBLCLK, wparam ? wparam : MK_LBUTTON, lparam);
        return 1;
    case GOSF_WM_LBUTTONUP:
        InputHook::button(lparam, 0, false);
        dispatch_window_message(hwnd, WM_LBUTTONUP, wparam, lparam);
        return 1;
    }
    return false;
}

bool dispatch_middle_button(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
    case GOSF_WM_MBUTTONDOWN:
        InputHook::button(lparam, 1, true);
        dispatch_window_message(hwnd, WM_MBUTTONDOWN, wparam ? wparam : MK_MBUTTON, lparam);
        return 1;
    case GOSF_WM_MBUTTONDBLCLK:
        InputHook::button(lparam, 1, true);
        dispatch_window_message(hwnd, WM_MBUTTONDBLCLK, wparam ? wparam : MK_MBUTTON, lparam);
        return 1;
    case GOSF_WM_MBUTTONUP:
        InputHook::button(lparam, 1, false);
        dispatch_window_message(hwnd, WM_MBUTTONUP, wparam, lparam);
        return 1;
    }
    return false;
}

bool dispatch_right_button(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
    case GOSF_WM_RBUTTONDOWN:
        InputHook::button(lparam, 2, true);
        dispatch_window_message(hwnd, WM_RBUTTONDOWN, wparam ? wparam : MK_RBUTTON, lparam);
        return 1;
    case GOSF_WM_RBUTTONDBLCLK:
        InputHook::button(lparam, 2, true);
        dispatch_window_message(hwnd, WM_RBUTTONDBLCLK, wparam ? wparam : MK_RBUTTON, lparam);
        return 1;
    case GOSF_WM_RBUTTONUP:
        InputHook::button(lparam, 2, false);
        dispatch_window_message(hwnd, WM_RBUTTONUP, wparam, lparam);
        return 1;
    }
    return false;
}

bool dispatch_mouse_motion(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
    case GOSF_WM_MOUSEMOVE:
        InputHook::moveTo(lparam);
        dispatch_window_message(hwnd, WM_MOUSEMOVE, wparam, lparam);
        return 1;
    case GOSF_WM_MOUSEWHEEL:
        InputHook::updateWheel(wparam, lparam, false);
        dispatch_window_message(hwnd, WM_MOUSEWHEEL, wparam, client_to_screen_lparam(hwnd, lparam));
        return 1;
    case GOSF_WM_MOUSEHWHEEL:
        InputHook::updateWheel(wparam, lparam, true);
        dispatch_window_message(hwnd, WM_MOUSEHWHEEL, wparam, client_to_screen_lparam(hwnd, lparam));
        return 1;
    }
    return false;
}

bool dispatch_keyboard(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
    case GOSF_WM_KEYDOWN:
        InputHook::updateKey(wparam, true);
        dispatch_window_message(hwnd, WM_KEYDOWN, wparam, lparam ? lparam : make_key_lparam(wparam, false));
        return 1;
    case GOSF_WM_KEYUP:
        InputHook::updateKey(wparam, false);
        dispatch_window_message(hwnd, WM_KEYUP, wparam, lparam ? lparam : make_key_lparam(wparam, true));
        return 1;
    case GOSF_WM_CHAR:
        dispatch_window_message(hwnd, WM_CHAR, wparam, lparam ? lparam : 1);
        return 1;    }
    return false;
}

bool dispatch_xbutton(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    UINT native = 0;
    switch (message) {
    case GOSF_WM_XBUTTONDOWN: native = WM_XBUTTONDOWN; break;
    case GOSF_WM_XBUTTONUP: native = WM_XBUTTONUP; break;
    case GOSF_WM_XBUTTONDBLCLK: native = WM_XBUTTONDBLCLK; break;
    default: return false;
    }
    InputHook::button(lparam, HIWORD(wparam) == XBUTTON1 ? 3 : 4, native != WM_XBUTTONUP);
    dispatch_window_message(hwnd, native, wparam, lparam);
    return true;
}

void cancel_release_timer() {
    KillTimer(nullptr, g_releaseTimer);
    g_releaseTimer = 0;
}

void CALLBACK deliver_double_click_release(HWND, UINT, UINT_PTR timer, DWORD) {
    if (!g_releaseTimer || timer != g_releaseTimer || GetTickCount64() < g_releaseDue) return;
    const HWND hwnd = g_releaseOwner;
    cancel_release_timer();
    ++g_inputDispatchDepth;
    auto released = std::move(g_releaseEvent);
    auto rejected = std::move(g_releaseOleRejected);
    wpf_input::OleDragScope scope(*rejected);
    dispatch_left_button(hwnd, GOSF_WM_LBUTTONUP, g_releaseButtons, g_releasePoint);
    --g_inputDispatchDepth;
    if (!g_releaseTimer) {
        HWND expected = hwnd;
        g_releaseOwner.compare_exchange_strong(expected, nullptr);
    }
    if (!*rejected) SetEvent(released.get());
}

bool arm_double_click_release(const GosfLeftDoubleClick& click) {
    wchar_t name[80];
    click.ReleaseEventName(name);
    g_releaseEvent.reset(OpenEventW(EVENT_MODIFY_STATE, FALSE, name));
    if (!g_releaseEvent) return false;
    g_releaseDue = GetTickCount64() + click.delay;
    g_releaseTimer = SetTimer(nullptr, 0, click.delay, deliver_double_click_release);
    if (!g_releaseTimer) {
        g_releaseEvent.reset();
        return false;
    }
    g_releasePoint = click.point;
    g_releaseButtons = click.buttons & ~MK_LBUTTON;
    return true;
}

LRESULT start_left_double_click(HWND hwnd, const GosfLeftDoubleClick click) {
    if (click.delay > USER_TIMER_MAXIMUM || !(InSendMessageEx(nullptr) & ISMEX_SEND)) return 0;
    std::shared_ptr<bool> rejected;
    try { rejected = std::make_shared<bool>(false); }
    catch (const std::bad_alloc&) { return 0; }
    {
        std::lock_guard<std::mutex> lock(g_windowMutex);
        if (hwnd != InputHook::input_hwnd || !window_attached(hwnd) || g_inputWindowDestroyed ||
            g_releaseOwner || InputHook::isKeyDown(VK_LBUTTON)) return 0;
        if (!arm_double_click_release(click)) return 0;
        g_releaseOwner = hwnd;
        if (!ReplyMessage(GOSF_DOUBLE_CLICK_ACCEPTED)) {
            cancel_release_timer();
            g_releaseEvent.reset();
            g_releaseOwner = nullptr;
            return 0;
        }
    }
    // Either callback can finish first. Both report rejection only to this double-click.
    g_releaseOleRejected = rejected;
    wpf_input::OleDragScope scope(*rejected);
    dispatch_left_button(hwnd, GOSF_WM_LBUTTONDBLCLK, click.buttons, click.point);
    return GOSF_DOUBLE_CLICK_ACCEPTED;
}

LRESULT dispatch_input(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    bool rejected = false;
    wpf_input::OleDragScope scope(rejected);
    ++g_inputDispatchDepth;
    const bool handled = dispatch_left_button(hwnd, message, wparam, lparam) ||
        dispatch_middle_button(hwnd, message, wparam, lparam) ||
        dispatch_right_button(hwnd, message, wparam, lparam) ||
        dispatch_xbutton(hwnd, message, wparam, lparam) ||
        dispatch_mouse_motion(hwnd, message, wparam, lparam) ||
        dispatch_keyboard(hwnd, message, wparam, lparam);
    --g_inputDispatchDepth;
    if (!handled) return 0;
    return rejected ? GOSF_UNSUPPORTED_OLE_DRAG : 1;
}

LRESULT CALLBACK gosfWndProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    const auto original = original_proc(hwnd);
    if (!original) return DefWindowProcW(hwnd, message, wparam, lparam);
    if (message == WM_NCDESTROY) {
        {
            std::lock_guard<std::mutex> lock(g_windowMutex);
            if (hwnd == g_releaseOwner) {
                if (g_releaseTimer) {
                    cancel_release_timer();
                    g_releaseEvent.reset();
                    g_releaseOleRejected.reset();
                }
                g_releaseOwner = nullptr;
            }
            if (hwnd == InputHook::input_hwnd) {
                wpf_input::SetTarget(nullptr);
                g_inputWindowDestroyed = true;
            }
            g_windowProcedures.erase(hwnd);
        }
        return CallWindowProcW(original, hwnd, message, wparam, lparam);
    }
    if (hwnd != InputHook::input_hwnd || g_inputWindowDestroyed)
        return CallWindowProcW(original, hwnd, message, wparam, lparam);
    if (message == WM_COPYDATA && lparam) {
        const auto* data = reinterpret_cast<const COPYDATASTRUCT*>(lparam);
        if (data->dwData && data->dwData == GosfLeftDoubleClickMessage()) {
            if (data->cbData != sizeof(GosfLeftDoubleClick) || !data->lpData) return 0;
            return start_left_double_click(hwnd, *static_cast<const GosfLeftDoubleClick*>(data->lpData));
        }
    }
    if (hwnd == g_releaseOwner && (message == g_prepareSwitchMessage ||
            (message >= GOSF_WM_MOUSEMOVE && message <= GOSF_WM_MOUSEHWHEEL) ||
            message == GOSF_WM_KEYDOWN || message == GOSF_WM_KEYUP || message == GOSF_WM_CHAR))
        return GOSF_INPUT_PENDING;
    if (message == g_prepareSwitchMessage) {
        const auto& keys = InputHook::m_vkState;
        if (g_inputDispatchDepth || (!wparam && std::any_of(std::begin(keys), std::end(keys),
                [](BYTE state) { return (state & 0x80) != 0; }))) return 0;
        return wpf_input::RequestCleanup() ? 1 : 0;
    }
    if (wpf_input::HandleCleanup(message)) return 1;
    if (const auto result = dispatch_input(hwnd, message, wparam, lparam)) return result;
    if (wpf_input::SuppressMessage(message)) return 1;
    if ((InputHook::mouseLocked() && mouse_window_message(message)) ||
        (InputHook::keyboardLocked() && keyboard_window_message(message))) return 1;
    return ::CallWindowProc(original, hwnd, message, wparam, lparam);
}

} // namespace

} // namespace gosf::hook
