#include "AutomationContext.h"
#include "AutomationResult.h"

#include "base/AutomationModes.h"
#include "base/Utils.h"

#include <GosfInputAutomation.h>

#include <Windows.h>
#include <cwchar>
#include <map>
#include <string>
#include <vector>

namespace {

using gosf::input::KeyboardBackend;
using gosf::input::WinMouse;

struct key_combo_t {
    long vk = 0;
    std::vector<long> modifiers;
};

bool is_named_vk(const std::map<std::wstring, long> &vkmap, const wchar_t *text, long &vk) {
    if (text == nullptr || text[0] == L'\0')
        return false;

    std::wstring key = text;
    wstring2lower(key);
    auto it = vkmap.find(key);
    if (it == vkmap.end())
        return false;

    vk = it->second;
    return true;
}

bool resolve_char_key_combo(const wchar_t ch, key_combo_t &combo) {
    const SHORT mapped = ::VkKeyScanW(ch);
    if (mapped == -1)
        return false;

    combo = {};
    combo.vk = LOBYTE(mapped);

    const BYTE shift_state = HIBYTE(mapped);
    if (shift_state & 1)
        combo.modifiers.push_back(VK_SHIFT);
    if (shift_state & 2)
        combo.modifiers.push_back(VK_CONTROL);
    if (shift_state & 4)
        combo.modifiers.push_back(VK_MENU);

    return combo.vk != 0;
}

bool resolve_text_key_combo(const std::map<std::wstring, long> &vkmap, const wchar_t *text, key_combo_t &combo) {
    long named_vk = 0;
    if (is_named_vk(vkmap, text, named_vk)) {
        combo = {};
        combo.vk = named_vk;
        return true;
    }

    if (text == nullptr || text[0] == L'\0' || text[1] != L'\0')
        return false;

    return resolve_char_key_combo(text[0], combo);
}

long key_combo_down(KeyboardBackend *keypad, const key_combo_t &combo) {
    for (long modifier : combo.modifiers) {
        if (keypad->KeyDown(modifier) != 1)
            return 0;
    }
    return keypad->KeyDown(combo.vk);
}

long key_combo_up(KeyboardBackend *keypad, const key_combo_t &combo) {
    long ret = keypad->KeyUp(combo.vk);
    if (ret != 1)
        return ret;

    for (auto it = combo.modifiers.rbegin(); it != combo.modifiers.rend(); ++it) {
        if (keypad->KeyUp(*it) != 1)
            return 0;
    }
    return 1;
}

long key_combo_press(KeyboardBackend *keypad, const key_combo_t &combo) {
    if (combo.modifiers.empty())
        return keypad->KeyPress(combo.vk);

    if (key_combo_down(keypad, combo) != 1)
        return 0;
    return key_combo_up(keypad, combo);
}

} // namespace

void gosf::AutomationCore::BindWindow(LONG_PTR hwnd, const wchar_t *display, const wchar_t *mouse, const wchar_t *keypad,
                            long mode, long *ret) {
    BindWindowEx(hwnd, hwnd, display, mouse, keypad, mode, ret);
}

void gosf::AutomationCore::BindWindowEx(LONG_PTR display_hwnd, LONG_PTR input_hwnd, const wchar_t *display,
                              const wchar_t *mouse, const wchar_t *keypad, long mode, long *ret) {
    if (m_context->bkproc.IsBind())
        m_context->bkproc.UnBindWindow();
    internal::set_result(ret, m_context->bkproc.BindWindowEx(display_hwnd, input_hwnd, display, mouse, keypad, mode));
}

void gosf::AutomationCore::UnBindWindow(long *ret) {
    internal::set_result(ret, m_context->bkproc.UnBindWindow());
}

void gosf::AutomationCore::SwitchTarget(LONG_PTR hwnd, long *ret) {
    internal::set_result(ret, m_context->bkproc.SwitchTarget(reinterpret_cast<HWND>(hwnd)));
}

void gosf::AutomationCore::LockInput(long lock, long *ret) {
    internal::set_result(ret, m_context->bkproc.LockInput(lock));
}

void gosf::AutomationCore::GetBindWindow(LONG_PTR *ret) {
    internal::set_result(ret, m_context->bkproc.GetBindWindow());
}

void gosf::AutomationCore::IsBind(long *ret) {
    internal::set_result(ret, m_context->bkproc.IsBind());
}

void gosf::AutomationCore::GetCursorPos(long *x, long *y, long *ret) {
    long cursor_x = 0;
    long cursor_y = 0;
    internal::set_result(ret, m_context->bkproc.Mouse(&WinMouse::GetCursorPos, cursor_x, cursor_y));
    internal::set_result(x, cursor_x);
    internal::set_result(y, cursor_y);
}

void gosf::AutomationCore::GetCursorShape(std::wstring &ret) {
    if (!m_context->bkproc.Mouse(&WinMouse::GetCursorShape, ret)) ret.clear();
}

void gosf::AutomationCore::MoveR(long x, long y, long *ret) {
    internal::set_result(ret, m_context->bkproc.Mouse(&WinMouse::MoveR, x, y));
}

void gosf::AutomationCore::MoveTo(long x, long y, long *ret) {
    internal::set_result(ret, m_context->bkproc.Mouse(&WinMouse::MoveTo, x, y));
}

void gosf::AutomationCore::MoveToEx(long x, long y, long w, long h, std::wstring &ret) {
    int dst_x = x;
    int dst_y = y;
    if (m_context->bkproc.Mouse(&WinMouse::MoveToEx, x, y, w, h, dst_x, dst_y)) {
        ret = std::to_wstring(dst_x) + L"," + std::to_wstring(dst_y);
    } else {
        ret.clear();
    }
}

void gosf::AutomationCore::MoveToSmooth(long x, long y, long duration, long *ret) {
    internal::set_result(ret, m_context->bkproc.Mouse(&WinMouse::MoveToSmooth, x, y, duration));
}

void gosf::AutomationCore::MoveToExSmooth(long x, long y, long w, long h, long duration, std::wstring &ret) {
    int dst_x = x;
    int dst_y = y;
    if (m_context->bkproc.Mouse(&WinMouse::MoveToExSmooth, x, y, w, h, duration, dst_x, dst_y)) {
        ret = std::to_wstring(dst_x) + L"," + std::to_wstring(dst_y);
    } else {
        ret.clear();
    }
}

void gosf::AutomationCore::MovePath(const wchar_t *path, long duration, long *ret) {
    internal::set_result(ret, m_context->bkproc.Mouse(&WinMouse::MovePath, path ? path : L"", duration));
}

void gosf::AutomationCore::DragPath(const wchar_t *path, long duration, long *ret) {
    internal::set_result(ret, m_context->bkproc.Mouse(&WinMouse::DragPath, path ? path : L"", duration));
}

void gosf::AutomationCore::SetMouseTrajectory(long mode, long min_duration, long max_duration, long jitter, long start_delay,
                                long end_delay, long *ret) {
    const long result = m_context->bkproc.Mouse(&WinMouse::SetMouseTrajectory,
        static_cast<int>(mode), static_cast<int>(min_duration), static_cast<int>(max_duration),
        static_cast<int>(jitter), static_cast<int>(start_delay), static_cast<int>(end_delay));
    internal::set_result(ret, result);
}

void gosf::AutomationCore::LeftClick(long *ret) {
    internal::set_result(ret, m_context->bkproc.Mouse(&WinMouse::LeftClick));
}

void gosf::AutomationCore::LeftDoubleClick(long *ret) {
    internal::set_result(ret, m_context->bkproc.Mouse(&WinMouse::LeftDoubleClick));
}

void gosf::AutomationCore::LeftDown(long *ret) {
    internal::set_result(ret, m_context->bkproc.Mouse(&WinMouse::LeftDown));
}

void gosf::AutomationCore::LeftUp(long *ret) {
    internal::set_result(ret, m_context->bkproc.Mouse(&WinMouse::LeftUp));
}

void gosf::AutomationCore::MiddleClick(long *ret) {
    internal::set_result(ret, m_context->bkproc.Mouse(&WinMouse::MiddleClick));
}

void gosf::AutomationCore::MiddleDoubleClick(long *ret) {
    internal::set_result(ret, m_context->bkproc.Mouse(&WinMouse::MiddleDoubleClick));
}

void gosf::AutomationCore::MiddleDown(long *ret) {
    internal::set_result(ret, m_context->bkproc.Mouse(&WinMouse::MiddleDown));
}

void gosf::AutomationCore::MiddleUp(long *ret) {
    internal::set_result(ret, m_context->bkproc.Mouse(&WinMouse::MiddleUp));
}

void gosf::AutomationCore::RightClick(long *ret) {
    internal::set_result(ret, m_context->bkproc.Mouse(&WinMouse::RightClick));
}

void gosf::AutomationCore::RightDoubleClick(long *ret) {
    internal::set_result(ret, m_context->bkproc.Mouse(&WinMouse::RightDoubleClick));
}

void gosf::AutomationCore::RightDown(long *ret) {
    internal::set_result(ret, m_context->bkproc.Mouse(&WinMouse::RightDown));
}

void gosf::AutomationCore::RightUp(long *ret) {
    internal::set_result(ret, m_context->bkproc.Mouse(&WinMouse::RightUp));
}

void gosf::AutomationCore::XButton1Click(long *ret) {
    internal::set_result(ret, m_context->bkproc.Mouse(&WinMouse::XButton1Click));
}

void gosf::AutomationCore::XButton1DoubleClick(long *ret) {
    internal::set_result(ret, m_context->bkproc.Mouse(&WinMouse::XButton1DoubleClick));
}

void gosf::AutomationCore::XButton1Down(long *ret) {
    internal::set_result(ret, m_context->bkproc.Mouse(&WinMouse::XButton1Down));
}

void gosf::AutomationCore::XButton1Up(long *ret) {
    internal::set_result(ret, m_context->bkproc.Mouse(&WinMouse::XButton1Up));
}

void gosf::AutomationCore::XButton2Click(long *ret) {
    internal::set_result(ret, m_context->bkproc.Mouse(&WinMouse::XButton2Click));
}

void gosf::AutomationCore::XButton2DoubleClick(long *ret) {
    internal::set_result(ret, m_context->bkproc.Mouse(&WinMouse::XButton2DoubleClick));
}

void gosf::AutomationCore::XButton2Down(long *ret) {
    internal::set_result(ret, m_context->bkproc.Mouse(&WinMouse::XButton2Down));
}

void gosf::AutomationCore::XButton2Up(long *ret) {
    internal::set_result(ret, m_context->bkproc.Mouse(&WinMouse::XButton2Up));
}

void gosf::AutomationCore::Wheel(long delta, long *ret) {
    internal::set_result(ret, m_context->bkproc.Mouse(&WinMouse::Wheel, delta));
}

void gosf::AutomationCore::HWheel(long delta, long *ret) {
    internal::set_result(ret, m_context->bkproc.Mouse(&WinMouse::HWheel, delta));
}

void gosf::AutomationCore::WheelDown(long *ret) {
    internal::set_result(ret, m_context->bkproc.Mouse(&WinMouse::WheelDown));
}

void gosf::AutomationCore::WheelUp(long *ret) {
    internal::set_result(ret, m_context->bkproc.Mouse(&WinMouse::WheelUp));
}

void gosf::AutomationCore::SetMouseDelay(const wchar_t *type, long delay, long *ret) {
    internal::set_result(ret, 0L);
    if (!type || delay < 0)
        return;
    internal::set_result(ret, 1L);
    if (wcscmp(type, L"normal") == 0)
        MOUSE_NORMAL_DELAY = delay;
    else if (wcscmp(type, L"windows") == 0)
        MOUSE_WINDOWS_DELAY = delay;
    else if (wcscmp(type, L"dx") == 0)
        MOUSE_DX_DELAY = delay;
    else
        internal::set_result(ret, 0L);
}

void gosf::AutomationCore::GetKeyState(long vk_code, long *ret) {
    internal::set_result(ret, m_context->bkproc.Keyboard(&KeyboardBackend::GetKeyState, vk_code));
}

void gosf::AutomationCore::KeyDown(long vk_code, long *ret) {
    internal::set_result(ret, m_context->bkproc.Keyboard(&KeyboardBackend::KeyDown, vk_code));
}

void gosf::AutomationCore::KeyDownChar(const wchar_t *vk_code, long *ret) {
    internal::set_result(ret, 0L);
    key_combo_t combo;
    if (resolve_text_key_combo(m_context->vkmap, vk_code, combo))
        internal::set_result(ret, m_context->bkproc.Keyboard(key_combo_down, combo));
}

void gosf::AutomationCore::KeyUp(long vk_code, long *ret) {
    internal::set_result(ret, m_context->bkproc.Keyboard(&KeyboardBackend::KeyUp, vk_code));
}

void gosf::AutomationCore::KeyUpChar(const wchar_t *vk_code, long *ret) {
    internal::set_result(ret, 0L);
    key_combo_t combo;
    if (resolve_text_key_combo(m_context->vkmap, vk_code, combo))
        internal::set_result(ret, m_context->bkproc.Keyboard(key_combo_up, combo));
}

void gosf::AutomationCore::WaitKey(long vk_code, long time_out, long *ret) {
    unsigned long t = time_out < 0 ? 0xffffffffu : static_cast<unsigned long>(time_out);
    internal::set_result(ret, m_context->bkproc.Keyboard(&KeyboardBackend::WaitKey, vk_code, t));
}

void gosf::AutomationCore::KeyPress(long vk_code, long *ret) {
    internal::set_result(ret, m_context->bkproc.Keyboard(&KeyboardBackend::KeyPress, vk_code));
}

void gosf::AutomationCore::KeyPressChar(const wchar_t *vk_code, long *ret) {
    internal::set_result(ret, 0L);
    key_combo_t combo;
    if (resolve_text_key_combo(m_context->vkmap, vk_code, combo))
        internal::set_result(ret, m_context->bkproc.Keyboard(key_combo_press, combo));
}

void gosf::AutomationCore::SetKeypadDelay(const wchar_t *type, long delay, long *ret) {
    internal::set_result(ret, 0L);
    if (!type || delay < 0)
        return;
    internal::set_result(ret, 1L);
    if (wcscmp(type, L"normal") == 0)
        KEYPAD_NORMAL_DELAY = delay;
    else if (wcscmp(type, L"normal.hd") == 0)
        KEYPAD_NORMAL2_DELAY = delay;
    else if (wcscmp(type, L"windows") == 0)
        KEYPAD_WINDOWS_DELAY = delay;
    else if (wcscmp(type, L"dx") == 0)
        KEYPAD_DX_DELAY = delay;
    else
        internal::set_result(ret, 0L);
}

void gosf::AutomationCore::KeyPressStr(const wchar_t *key_str, long delay, long *ret) {
    internal::set_result(ret, 0L);
    if (!key_str)
        return;
    auto nlen = wcslen(key_str);
    for (size_t i = 0; i < nlen; ++i) {
        const long key_ret = m_context->bkproc.Keyboard(&KeyboardBackend::InputChar, key_str[i]);
        internal::set_result(ret, key_ret);
        if (key_ret == 0)
            return;
        ::Delay(delay > 0 ? delay : 1);
    }
}
