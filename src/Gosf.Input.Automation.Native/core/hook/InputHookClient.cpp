#include "InputHookClient.h"
#include "../base/WindowProcess.h"
#include "../base/AutomationModes.h"
#include "../base/Utils.h"
#include "../base/Environment.h"
#include "HookModule.h"
#include "HookExport.h"
#include "BlackBone/Process/Process.h"
#include "BlackBone/Process/RPC/RemoteFunction.hpp"
#include <mutex>
#include <unordered_map>

namespace {

struct HookBinding {
    gosf::WindowProcess process;
    long refs = 0;
    bool switching = false;
};

std::mutex g_mutex;
std::unordered_map<HWND, HookBinding> g_bind_refs;

std::wstring resolve_hook_dll(blackbone::Process &proc) {
    const auto module = proc.modules().GetMainModule();
    return module ? gosf::hook::ResolveHookModuleName(module->type == blackbone::eModType::mt_mod64) : L"";
}

long call_set_input_hook(HWND hwnd, int mode, DWORD pid) {
    if (pid == ::GetCurrentProcessId()) return ::SetInputHook(hwnd, mode);

    blackbone::Process proc;
    const NTSTATUS status = proc.Attach(pid);
    if (!NT_SUCCESS(status)) {
        setlog(L"input hook attach failed. pid=%d hwnd=%p status=0x%X", pid, hwnd, status);
        return 0;
    }

    long ret = 0;
    const std::wstring dll_name = resolve_hook_dll(proc);
    if (dll_name.empty()) return 0;
    bool injected = proc.modules().GetModule(dll_name) != nullptr;
    if (!injected) {
        const std::wstring dll_path = RuntimeEnvironment::getBasePath() + L"\\" + dll_name;
        if (::PathFileExistsW(dll_path.c_str())) {
            auto inject_ret = proc.modules().Inject(dll_path);
            injected = inject_ret ? true : false;
            if (!injected) {
                setlog(L"input hook inject failed. pid=%d hwnd=%p status=0x%X dll=%s", pid, hwnd, inject_ret.status,
                       dll_path.c_str());
            }
        } else {
            setlog(L"input hook dll not exists: %s", dll_path.c_str());
        }
    }

    if (injected) {
        using set_input_hook_t = long(__stdcall *)(HWND, int);
        auto remote = blackbone::MakeRemoteFunction<set_input_hook_t>(proc, dll_name, "SetInputHook");
        if (remote) {
            auto call_ret = remote(hwnd, mode);
            ret = call_ret.result();
        } else {
            setlog(L"remote function 'SetInputHook' not found in %s.", dll_name.c_str());
        }
    }

    proc.Detach();
    return ret;
}

long call_release_input_hook(HWND hwnd, DWORD pid) {
    if (pid == ::GetCurrentProcessId()) return ::ReleaseInputHook();

    blackbone::Process proc;
    const NTSTATUS status = proc.Attach(pid);
    if (!NT_SUCCESS(status)) {
        setlog(L"input hook release attach failed. pid=%d hwnd=%p status=0x%X", pid, hwnd, status);
        return 0;
    }

    long ret = 0;
    const std::wstring dll_name = resolve_hook_dll(proc);
    if (dll_name.empty()) return 0;
    using release_input_hook_t = long(__stdcall *)();
    auto remote = blackbone::MakeRemoteFunction<release_input_hook_t>(proc, dll_name, "ReleaseInputHook");
    if (remote) {
        auto call_ret = remote();
        ret = call_ret.result();
    } else {
        setlog(L"remote function 'ReleaseInputHook' not found in %s.", dll_name.c_str());
    }

    proc.Detach();
    return ret;
}

long call_switch_input_hook(HWND from, HWND to, DWORD pid) {
    if (pid == ::GetCurrentProcessId()) return ::SwitchInputHook(from, to);

    blackbone::Process proc;
    if (!NT_SUCCESS(proc.Attach(pid))) return 0;
    const std::wstring dll_name = resolve_hook_dll(proc);
    if (dll_name.empty()) return 0;
    using switch_input_hook_t = long(__stdcall *)(HWND, HWND);
    auto remote = blackbone::MakeRemoteFunction<switch_input_hook_t>(proc, dll_name, "SwitchInputHook");
    const long result = remote ? remote(from, to).result(0) : 0;
    proc.Detach();
    return result;
}

long call_set_input_lock(HWND hwnd, int lock, DWORD pid) {
    if (pid == ::GetCurrentProcessId()) return ::SetInputLock(lock);

    blackbone::Process proc;
    const NTSTATUS status = proc.Attach(pid);
    if (!NT_SUCCESS(status)) {
        setlog(L"input hook lock attach failed. pid=%d hwnd=%p status=0x%X", pid, hwnd, status);
        return 0;
    }

    long ret = 0;
    const std::wstring dll_name = resolve_hook_dll(proc);
    if (dll_name.empty()) return 0;
    using set_input_lock_t = long(__stdcall *)(int);
    auto remote = blackbone::MakeRemoteFunction<set_input_lock_t>(proc, dll_name, "SetInputLock");
    if (remote) {
        auto call_ret = remote(lock);
        ret = call_ret.result();
    } else {
        setlog(L"remote function 'SetInputLock' not found in %s.", dll_name.c_str());
    }

    proc.Detach();
    return ret;
}

bool call_cursor_shape(HWND hwnd, unsigned long long &hash, unsigned long long &meta, DWORD pid) {
    blackbone::Process proc;
    const NTSTATUS status = proc.Attach(pid);
    if (!NT_SUCCESS(status)) {
        setlog(L"input hook cursor attach failed. pid=%d hwnd=%p status=0x%X", pid, hwnd, status);
        return false;
    }

    const std::wstring dll_name = resolve_hook_dll(proc);
    if (dll_name.empty()) return false;
    using cursor_part_t = unsigned long(__stdcall *)();
    auto hash_low = blackbone::MakeRemoteFunction<cursor_part_t>(proc, dll_name, "GetInputCursorShapeHashLow");
    auto hash_high = blackbone::MakeRemoteFunction<cursor_part_t>(proc, dll_name, "GetInputCursorShapeHashHigh");
    auto meta_low = blackbone::MakeRemoteFunction<cursor_part_t>(proc, dll_name, "GetInputCursorShapeMetaLow");
    auto meta_high = blackbone::MakeRemoteFunction<cursor_part_t>(proc, dll_name, "GetInputCursorShapeMetaHigh");
    if (!hash_low || !hash_high || !meta_low || !meta_high) {
        proc.Detach();
        return false;
    }

    hash = static_cast<unsigned long long>(hash_low().result()) |
           (static_cast<unsigned long long>(hash_high().result()) << 32);
    meta = static_cast<unsigned long long>(meta_low().result()) |
           (static_cast<unsigned long long>(meta_high().result()) << 32);
    proc.Detach();
    return true;
}

} // namespace

namespace gosf::hook::input_hook_client {

long Bind(HWND hwnd, int mode) {
    std::lock_guard<std::mutex> lock(g_mutex);
    DWORD pid = 0;
    if (!::GetWindowThreadProcessId(hwnd, &pid)) return 0;
    auto &binding = g_bind_refs[hwnd];
    if (binding.switching) return 0;
    // 鼠标和键盘 dx 会共用同一个目标进程 Hook，宿主侧只做一次注入。
    if (binding.refs > 0) {
        if (binding.process.Id() != pid || !binding.process.IsReachable(hwnd)) return 0;
        ++binding.refs;
        return 1;
    }

    binding.process = gosf::WindowProcess(hwnd);
    const long ret = binding.process.Id() == pid ? call_set_input_hook(hwnd, mode, pid) : 0;
    if (ret == 1) {
        binding.refs = 1;
    } else {
        g_bind_refs.erase(hwnd);
    }
    return ret;
}

long UnBind(HWND hwnd) {
    if (!hwnd)
        return 1;

    std::lock_guard<std::mutex> lock(g_mutex);
    auto it = g_bind_refs.find(hwnd);
    if (it == g_bind_refs.end())
        return 1;

    auto &binding = it->second;
    if (binding.switching) return 0;
    if (binding.refs > 1) {
        --binding.refs;
        return 1;
    }

    if (!binding.process.HasExited()) {
        if (!binding.process.IsReachable(hwnd) || call_release_input_hook(hwnd, binding.process.Id()) != 1) return 0;
    }
    g_bind_refs.erase(it);
    return 1;
}

long SwitchTarget(HWND from, HWND to, int session_refs) {
    std::unique_lock<std::mutex> lock(g_mutex);
    auto current = g_bind_refs.find(from);
    if (current == g_bind_refs.end()) return 0;
    auto &source = current->second;
    if (source.switching || source.refs != session_refs || !source.process.IsReachable(from)) return 0;

    if (from != to) {
        const auto destination = g_bind_refs.try_emplace(to);
        if (!destination.second) return 0;
        destination.first->second.switching = true;
    }
    source.switching = true;
    const DWORD pid = source.process.Id();
    lock.unlock();

    // Cleanup calls the old window procedure, which can reenter this client on the UI thread.
    long result = 0;
    try {
        result = call_switch_input_hook(from, to, pid);
    } catch (...) {
        // A failed RPC leaves the original references available for cleanup or retry.
    }

    lock.lock();
    source.switching = false;
    if (from != to) {
        if (result == 1) {
            g_bind_refs.at(to) = std::move(source);
            g_bind_refs.erase(from);
        } else {
            g_bind_refs.erase(to);
        }
    }
    return result;
}

long LockInput(HWND hwnd, int lock) {
    if (lock < 0 || lock > 3)
        return 0;
    if (!hwnd)
        return lock == 0 ? 1 : 0;

    std::lock_guard<std::mutex> guard(g_mutex);
    const auto it = g_bind_refs.find(hwnd);
    if (it != g_bind_refs.end() && it->second.switching) return 0;
    if (it == g_bind_refs.end() || !it->second.process.IsReachable(hwnd))
        return lock == 0 ? 1 : 0;

    return call_set_input_lock(hwnd, lock, it->second.process.Id());
}

bool GetCursorShape(HWND hwnd, unsigned long long &hash, unsigned long long &meta) {
    if (!hwnd)
        return false;

    std::lock_guard<std::mutex> lock(g_mutex);
    const auto it = g_bind_refs.find(hwnd);
    if (it == g_bind_refs.end() || it->second.switching || !it->second.process.IsReachable(hwnd))
        return false;

    return call_cursor_shape(hwnd, hash, meta, it->second.process.Id());
}

} // namespace gosf::hook::input_hook_client
