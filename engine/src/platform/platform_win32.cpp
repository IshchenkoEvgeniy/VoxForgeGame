#include "platform/platform.h"

#include <atomic>
// Win32 headers need this order: windows.h first.
// clang-format off
#include <windows.h>
#include <shellapi.h>
// clang-format on

namespace vf::platform {
namespace {

std::wstring widen(std::string_view s) {
    if (s.empty()) {
        return {};
    }
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<usize>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string narrow(std::wstring_view w) {
    if (w.empty()) {
        return {};
    }
    const int n =
        WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<usize>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::atomic<bool> g_interrupt{false};

BOOL WINAPI console_handler(DWORD type) {
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT || type == CTRL_CLOSE_EVENT) {
        g_interrupt.store(true);
        return TRUE;
    }
    return FALSE;
}

i64 qpc_frequency() {
    static const i64 freq = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return static_cast<i64>(f.QuadPart);
    }();
    return freq;
}

} // namespace

// ---- time ----

u64 now_ns() {
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    const i64 freq = qpc_frequency();
    const i64 sec = c.QuadPart / freq;
    const i64 rem = c.QuadPart % freq;
    return static_cast<u64>(sec) * 1'000'000'000ull + static_cast<u64>(rem * 1'000'000'000ll / freq);
}

void sleep_ns(u64 ns) {
    // High-resolution waitable timer: ~0.5 ms precision instead of Sleep()'s 15.6 ms.
    static thread_local HANDLE timer =
        CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (timer) {
        LARGE_INTEGER due;
        due.QuadPart = -static_cast<LONGLONG>(ns / 100); // relative, 100 ns units
        if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) {
            WaitForSingleObject(timer, INFINITE);
            return;
        }
    }
    Sleep(static_cast<DWORD>(ns / 1'000'000));
}

// ---- process ----

std::vector<std::string> command_line_args() {
    std::vector<std::string> out;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        for (int i = 1; i < argc; ++i) {
            out.push_back(narrow(argv[i]));
        }
        LocalFree(argv);
    }
    return out;
}

u32 process_id() {
    return static_cast<u32>(GetCurrentProcessId());
}

void install_interrupt_handler() {
    SetConsoleCtrlHandler(console_handler, TRUE);
}

bool interrupt_requested() {
    return g_interrupt.load();
}

// ---- dynamic libraries ----

DynLib* dynlib_open(std::string_view path, std::string* error) {
    HMODULE h = LoadLibraryExW(widen(path).c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!h && error) {
        *error = last_error_message();
    }
    return reinterpret_cast<DynLib*>(h);
}

void* dynlib_symbol(DynLib* lib, const char* name) {
    return reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(lib), name));
}

void dynlib_close(DynLib* lib) {
    if (lib) {
        FreeLibrary(reinterpret_cast<HMODULE>(lib));
    }
}

// ---- files ----

bool file_exists(std::string_view path) {
    const DWORD attr = GetFileAttributesW(widen(path).c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

bool file_write_time(std::string_view path, u64* out_time) {
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (!GetFileAttributesExW(widen(path).c_str(), GetFileExInfoStandard, &data)) {
        return false;
    }
    *out_time =
        (static_cast<u64>(data.ftLastWriteTime.dwHighDateTime) << 32) | data.ftLastWriteTime.dwLowDateTime;
    return true;
}

bool file_copy(std::string_view from, std::string_view to, std::string* error) {
    if (!CopyFileW(widen(from).c_str(), widen(to).c_str(), FALSE)) {
        if (error) {
            *error = last_error_message();
        }
        return false;
    }
    return true;
}

bool file_delete(std::string_view path) {
    return DeleteFileW(widen(path).c_str()) != 0;
}

bool file_is_readable_exclusive(std::string_view path) {
    // Succeeds only if nobody has the file open for writing (the linker releases it when done).
    HANDLE h = CreateFileW(widen(path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    CloseHandle(h);
    return true;
}

bool dir_create_all(std::string_view path) {
    std::wstring w = widen(path);
    for (usize i = 1; i <= w.size(); ++i) {
        if (i == w.size() || w[i] == L'\\' || w[i] == L'/') {
            const std::wstring part = w.substr(0, i);
            if (part.size() == 2 && part[1] == L':') {
                continue; // drive letter
            }
            if (!CreateDirectoryW(part.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
                return false;
            }
        }
    }
    return true;
}

bool dir_remove_empty(std::string_view path) {
    return RemoveDirectoryW(widen(path).c_str()) != 0;
}

std::string temp_dir() {
    wchar_t buf[MAX_PATH + 1];
    const DWORD n = GetTempPathW(MAX_PATH + 1, buf);
    return n ? narrow(std::wstring_view(buf, n)) : std::string(".\\");
}

std::string path_absolute(std::string_view path) {
    const std::wstring w = widen(path);
    const DWORD n = GetFullPathNameW(w.c_str(), 0, nullptr, nullptr);
    if (n == 0) {
        return std::string(path);
    }
    std::wstring out(n, L'\0');
    const DWORD written = GetFullPathNameW(w.c_str(), n, out.data(), nullptr);
    out.resize(written);
    return narrow(out);
}

std::string path_filename_stem(std::string_view path) {
    const usize slash = path.find_last_of("\\/");
    std::string_view name = slash == std::string_view::npos ? path : path.substr(slash + 1);
    const usize dot = name.rfind('.');
    return std::string(dot == std::string_view::npos ? name : name.substr(0, dot));
}

std::string last_error_message() {
    const DWORD code = GetLastError();
    wchar_t* buf = nullptr;
    const DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                       FORMAT_MESSAGE_IGNORE_INSERTS,
                                   nullptr, code, 0, reinterpret_cast<LPWSTR>(&buf), 0, nullptr);
    std::string msg = n ? narrow(std::wstring_view(buf, n)) : std::string("unknown error");
    if (buf) {
        LocalFree(buf);
    }
    while (!msg.empty() && (msg.back() == '\n' || msg.back() == '\r' || msg.back() == ' ')) {
        msg.pop_back();
    }
    return msg + " (code " + std::to_string(code) + ")";
}

} // namespace vf::platform
