#ifndef GOSF_HOOK_HOOK_PROTOCOL_H_
#define GOSF_HOOK_HOOK_PROTOCOL_H_
#include <WinUser.h>
#include <objbase.h>
#include <cwchar>
#define GOSF_UNSUPPORTED_OLE_DRAG 0x47534444
constexpr LRESULT GOSF_DOUBLE_CLICK_ACCEPTED = 0x47534443;
constexpr LRESULT GOSF_INPUT_PENDING = 0x4753504E;
inline UINT GosfLeftDoubleClickMessage() {
    static const UINT message = RegisterWindowMessageW(L"Gosf.Input.Automation.LeftDoubleClick.v1");
    return message;
}

// WM_COPYDATA marshals these fixed-width values between the controller and the window.
struct GosfLeftDoubleClick {
    GUID completion;
    DWORD delay;
    DWORD buttons;
    LONG point;

    void ReleaseEventName(wchar_t (&name)[80]) const {
        constexpr wchar_t prefix[] = L"Local\\Gosf.Input.Automation.LeftUp.";
        wcscpy_s(name, prefix);
        constexpr size_t offset = _countof(prefix) - 1;
        StringFromGUID2(completion, name + offset, _countof(name) - offset);
    }
};

#define GOSF_MAKE_MESSAGE(msg) (WM_USER + msg)
#define GOSF_WM_MOUSEMOVE (WM_USER + WM_MOUSEMOVE)
#define GOSF_WM_LBUTTONUP (WM_USER + WM_LBUTTONUP)
#define GOSF_WM_LBUTTONDOWN (WM_USER + WM_LBUTTONDOWN)
#define GOSF_WM_MBUTTONDOWN (WM_USER + WM_MBUTTONDOWN)
#define GOSF_WM_MBUTTONUP (WM_USER + WM_MBUTTONUP)
#define GOSF_WM_RBUTTONDOWN (WM_USER + WM_RBUTTONDOWN)
#define GOSF_WM_RBUTTONUP (WM_USER + WM_RBUTTONUP)
#define GOSF_WM_MOUSEWHEEL (WM_USER + WM_MOUSEWHEEL)
#define GOSF_WM_MOUSEHWHEEL (WM_USER + WM_MOUSEHWHEEL)
#define GOSF_WM_XBUTTONDOWN (WM_USER + WM_XBUTTONDOWN)
#define GOSF_WM_XBUTTONUP (WM_USER + WM_XBUTTONUP)
#define GOSF_WM_LBUTTONDBLCLK (WM_USER + WM_LBUTTONDBLCLK)
#define GOSF_WM_MBUTTONDBLCLK (WM_USER + WM_MBUTTONDBLCLK)
#define GOSF_WM_RBUTTONDBLCLK (WM_USER + WM_RBUTTONDBLCLK)
#define GOSF_WM_XBUTTONDBLCLK (WM_USER + WM_XBUTTONDBLCLK)
#define GOSF_WM_KEYDOWN (WM_USER + WM_KEYDOWN)
#define GOSF_WM_KEYUP (WM_USER + WM_KEYUP)
#define GOSF_WM_CHAR (WM_USER + WM_CHAR)
#endif // GOSF_HOOK_HOOK_PROTOCOL_H_
