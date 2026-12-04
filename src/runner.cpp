#include "runner.hpp"
#include "display.hpp"

#include <windows.h>
#include <objbase.h>
#include <psapi.h>
#include <shellapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <vector>

namespace changeresol {

namespace {

struct UniqueHandle {
    HANDLE h = nullptr;
    UniqueHandle() = default;
    explicit UniqueHandle(HANDLE handle) noexcept : h(handle) {}
    ~UniqueHandle() noexcept { reset(); }
    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;
    void reset(HANDLE next = nullptr) noexcept {
        if (h != nullptr && h != INVALID_HANDLE_VALUE) {
            CloseHandle(h);
        }
        h = next;
    }
    explicit operator bool() const noexcept { return h != nullptr && h != INVALID_HANDLE_VALUE; }
};

std::wstring build_mutex_name(const std::wstring& deviceName) {
    std::wstring resolved = resolve_device_name(deviceName);
    if (resolved.empty()) {
        resolved = L"PRIMARY";
    }
    std::wstring out = L"Local\\ChangeResol_";
    for (wchar_t ch : resolved) {
        if (std::iswalnum(ch)) {
            out.push_back(static_cast<wchar_t>(std::towupper(ch)));
        } else {
            out.push_back(L'_');
        }
    }
    return out;
}

std::wstring basename_only(std::wstring_view pathOrExe) {
    const size_t pos = pathOrExe.find_last_of(L"\\/");
    return std::wstring(pos == std::wstring_view::npos ? pathOrExe : pathOrExe.substr(pos + 1));
}

std::vector<DWORD> find_pids_by_name(std::wstring_view exeName) {
    std::vector<DWORD> pids;
    if (exeName.empty()) {
        return pids;
    }

    const std::wstring targetName = basename_only(exeName);
    UniqueHandle snap(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    if (!snap) {
        return pids;
    }

    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap.h, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, targetName.c_str()) == 0) {
                pids.push_back(pe.th32ProcessID);
            }
        } while (Process32NextW(snap.h, &pe));
    }
    return pids;
}

bool contains_pid(const std::vector<DWORD>& pids, DWORD pid) {
    return std::find(pids.begin(), pids.end(), pid) != pids.end();
}

void trim_working_set() noexcept {
    // Kernel32 exports K32EmptyWorkingSet on Windows 7+; reduces idle wrapper RAM below ~1 MB.
    EmptyWorkingSet(GetCurrentProcess());
}

LRESULT CALLBACK shutdown_wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_QUERYENDSESSION:
        return TRUE;
    case WM_ENDSESSION:
        if (wParam != FALSE) {
            auto* res = reinterpret_cast<ScopedResolution*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            if (res) {
                res->restore();
            }
            PostQuitMessage(0);
        }
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

class ShutdownListenerWindow {
public:
    explicit ShutdownListenerWindow(ScopedResolution* resolutionGuard) noexcept {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = shutdown_wnd_proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = kClassName;
        atom_ = RegisterClassExW(&wc);

        // Must be a top-level hidden window (NOT HWND_MESSAGE) to receive WM_QUERYENDSESSION / WM_ENDSESSION.
        hwnd_ = CreateWindowExW(
            0, kClassName, L"", WS_OVERLAPPED,
            0, 0, 0, 0, nullptr, nullptr, wc.hInstance, nullptr);
        if (hwnd_) {
            SetWindowLongPtrW(hwnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(resolutionGuard));
        }
    }

    ~ShutdownListenerWindow() noexcept {
        if (hwnd_) {
            DestroyWindow(hwnd_);
            hwnd_ = nullptr;
        }
        if (atom_ != 0) {
            UnregisterClassW(kClassName, GetModuleHandleW(nullptr));
            atom_ = 0;
        }
    }

    ShutdownListenerWindow(const ShutdownListenerWindow&) = delete;
    ShutdownListenerWindow& operator=(const ShutdownListenerWindow&) = delete;

private:
    static constexpr const wchar_t* kClassName = L"ChangeResolShutdownListener";
    ATOM atom_ = 0;
    HWND hwnd_ = nullptr;
};

bool pump_messages_quit_requested() {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            return true;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return false;
}

bool wait_handle_zero_cpu(HANDLE hProcess) {
    for (;;) {
        const DWORD res = MsgWaitForMultipleObjects(1, &hProcess, FALSE, INFINITE, QS_ALLINPUT);
        if (res == WAIT_OBJECT_0) {
            return true;
        }
        if (res == WAIT_OBJECT_0 + 1) {
            if (pump_messages_quit_requested()) {
                return false;
            }
            continue;
        }
        return false;
    }
}

bool sleep_pumping_messages(DWORD ms) {
    const ULONGLONG deadline = GetTickCount64() + ms;
    for (;;) {
        const ULONGLONG now = GetTickCount64();
        const DWORD remaining = (now >= deadline) ? 0 : static_cast<DWORD>(deadline - now);
        const DWORD res = MsgWaitForMultipleObjects(0, nullptr, FALSE, remaining, QS_ALLINPUT);
        if (res == WAIT_OBJECT_0) {
            if (pump_messages_quit_requested()) {
                return false;
            }
            continue;
        }
        return true;
    }
}

bool launch_direct_process(const LaunchConfig& cfg, HANDLE& processOut, std::wstring& errorOut) {
    std::wstring cmdLine = quote_win32_arg(cfg.target);
    if (!cfg.args.empty()) {
        cmdLine.push_back(L' ');
        cmdLine.append(cfg.args);
    }

    std::wstring workdir = cfg.workdir;
    if (workdir.empty()) {
        workdir = std::filesystem::path(cfg.target).parent_path().wstring();
    }
    const wchar_t* workdirPtr = workdir.empty() ? nullptr : workdir.c_str();

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};

    if (!CreateProcessW(
            cfg.target.c_str(),
            cmdLine.data(),
            nullptr,
            nullptr,
            FALSE,
            0,
            nullptr,
            workdirPtr,
            &si,
            &pi)) {
        errorOut = L"CreateProcessW failed for \"" + cfg.target + L"\" (Win32 error " +
                   std::to_wstring(GetLastError()) + L").";
        return false;
    }

    CloseHandle(pi.hThread);
    processOut = pi.hProcess;
    return true;
}

bool launch_uri_target(const LaunchConfig& cfg, HANDLE& optionalProcessOut, std::wstring& errorOut) {
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const bool needUninit = (coHr == S_OK || coHr == S_FALSE);

    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI | SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"open";
    sei.lpFile = cfg.target.c_str();
    sei.lpParameters = cfg.args.empty() ? nullptr : cfg.args.c_str();
    sei.lpDirectory = cfg.workdir.empty() ? nullptr : cfg.workdir.c_str();
    sei.nShow = SW_SHOWNORMAL;

    const BOOL ok = ShellExecuteExW(&sei);
    const DWORD err = ok ? 0 : GetLastError();
    if (needUninit) {
        CoUninitialize();
    }

    if (!ok) {
        errorOut = L"ShellExecuteExW failed for \"" + cfg.target + L"\" (Win32 error " +
                   std::to_wstring(err) + L").";
        return false;
    }

    optionalProcessOut = sei.hProcess;
    return true;
}

} // namespace

int run_session(const LaunchConfig& cfg, std::wstring& errorOut) {
    const bool uriMode = is_uri_target(cfg.target);
    if (uriMode) {
        if (!is_allowed_uri(cfg.target)) {
            errorOut = L"Disallowed launcher URI scheme: " + cfg.target;
            return 1;
        }
        if (cfg.waitProcess.empty()) {
            errorOut = L"URI targets (like steam://rungameid/730) require --wait-process <exe> (e.g. cs2.exe).";
            return 1;
        }
    } else {
        const DWORD attrs = GetFileAttributesW(cfg.target.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            errorOut = L"Target executable not found: " + cfg.target;
            return 1;
        }
    }

    const std::wstring mutexName = build_mutex_name(cfg.display);
    UniqueHandle mutex(CreateMutexW(nullptr, FALSE, mutexName.c_str()));
    if (!mutex) {
        errorOut = L"Failed to create display lock mutex (Win32 error " + std::to_wstring(GetLastError()) + L").";
        return 1;
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        errorOut = L"Another ChangeResol session is already active for this monitor.";
        return 1;
    }

    ScopedResolution resolution;
    ShutdownListenerWindow shutdownListener(&resolution);

    if (!resolution.apply(cfg.display, cfg.width, cfg.height, cfg.hz, cfg.scaling, errorOut)) {
        return 1;
    }

    if (cfg.waitProcess.empty()) {
        HANDLE rawProc = nullptr;
        if (!launch_direct_process(cfg, rawProc, errorOut)) {
            return 1;
        }
        UniqueHandle hProc(rawProc);
        trim_working_set();
        wait_handle_zero_cpu(hProc.h);
        return 0;
    }

    // Launcher / URI + --wait-process flow (e.g. Steam -> cs2.exe).
    const std::vector<DWORD> baselinePids = find_pids_by_name(cfg.waitProcess);

    if (uriMode) {
        HANDLE hShellProc = nullptr;
        if (!launch_uri_target(cfg, hShellProc, errorOut)) {
            return 1;
        }
        if (hShellProc) {
            CloseHandle(hShellProc);
        }
    } else {
        HANDLE hLauncher = nullptr;
        if (!launch_direct_process(cfg, hLauncher, errorOut)) {
            return 1;
        }
        CloseHandle(hLauncher);
    }

    DWORD targetPid = 0;
    const ULONGLONG startTick = GetTickCount64();
    const ULONGLONG timeoutMs = static_cast<ULONGLONG>(cfg.timeoutSec) * 1000ULL;

    while (GetTickCount64() - startTick <= timeoutMs) {
        const std::vector<DWORD> currentPids = find_pids_by_name(cfg.waitProcess);
        for (DWORD pid : currentPids) {
            if (!contains_pid(baselinePids, pid)) {
                targetPid = pid;
                break;
            }
        }
        if (targetPid != 0) {
            break;
        }

        // If the game was already running before launching the shortcut, attach after a 3s grace period.
        if (!currentPids.empty() && (GetTickCount64() - startTick) >= 3000ULL) {
            targetPid = currentPids.front();
            break;
        }

        if (!sleep_pumping_messages(250)) {
            return 0;
        }
    }

    if (targetPid == 0) {
        errorOut = L"Timed out after " + std::to_wstring(cfg.timeoutSec) +
                   L"s waiting for process \"" + cfg.waitProcess + L"\" to start.";
        return 1;
    }

    // Minimal SYNCHRONIZE access only: anti-cheat friendly, zero memory/handle inspection.
    UniqueHandle hGame(OpenProcess(SYNCHRONIZE, FALSE, targetPid));
    trim_working_set();

    if (hGame) {
        wait_handle_zero_cpu(hGame.h);
        return 0;
    }

    // Fallback when kernel anti-cheat strips SYNCHRONIZE rights (ERROR_ACCESS_DENIED).
    for (;;) {
        if (!sleep_pumping_messages(1000)) {
            return 0;
        }
        const std::vector<DWORD> alive = find_pids_by_name(cfg.waitProcess);
        if (!contains_pid(alive, targetPid)) {
            return 0;
        }
    }
}

} // namespace changeresol
