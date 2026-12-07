#pragma once
#include "../../base/Types.h"
#include <bitset>

namespace gosf::input {

class KeyboardBackend {
  public:
    KeyboardBackend();

    virtual ~KeyboardBackend();

    virtual long Bind(HWND hwnd, long mode) = 0;

    virtual long UnBind();

    bool HasPressedKeys() const { return _keys.any(); }
    void SetTarget(HWND target) { _hwnd = target; }

    virtual long GetKeyState(long vk_code) = 0;

    virtual long KeyDown(long vk_code) = 0;

    // virtual long GetKeyState(long vk_code);

    virtual long KeyUp(long vk_code) = 0;

    virtual long WaitKey(long vk_code, unsigned long time_out) = 0;

    virtual long KeyPress(long vk_code) = 0;

    virtual long InputChar(wchar_t ch) = 0;

  protected:
    HWND _hwnd;
    int _mode;
    std::bitset<256> _keys;
};

} // namespace gosf::input
