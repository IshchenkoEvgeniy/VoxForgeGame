#include "platform/platform.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <random>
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

u64 random_seed() {
    std::random_device device;
    return 1 + device() % 999'999'999u;
}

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

bool process_alive(u32 pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
    if (!h) {
        return GetLastError() == ERROR_ACCESS_DENIED; // exists, but belongs to someone else
    }
    DWORD code = 0;
    const bool alive = GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
    CloseHandle(h);
    return alive;
}

u64 boot_time() {
    FILETIME now{};
    GetSystemTimeAsFileTime(&now);
    const u64 ticks = (u64{now.dwHighDateTime} << 32) | now.dwLowDateTime; // 100 ns since 1601
    return ticks / 10'000'000 - 11'644'473'600ull - GetTickCount64() / 1000;
}

std::string local_time_text() {
    SYSTEMTIME t{};
    GetLocalTime(&t);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04u-%02u-%02u %02u:%02u", t.wYear, t.wMonth, t.wDay, t.wHour,
                  t.wMinute);
    return buf;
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

static std::vector<std::string> names_in(std::string_view dir, bool folders) {
    std::vector<std::string> names;
    std::wstring pattern = widen(dir);
    if (!pattern.empty() && pattern.back() != L'\\' && pattern.back() != L'/') {
        pattern += L'\\';
    }
    pattern += L'*';
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) {
        return names;
    }
    do {
        const std::wstring_view name = fd.cFileName;
        if (((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) == folders && name != L"." &&
            name != L"..") {
            names.push_back(narrow(fd.cFileName));
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(names.begin(), names.end()); // stable order for callers
    return names;
}

std::vector<std::string> dir_list(std::string_view dir) {
    return names_in(dir, false);
}

std::vector<std::string> dir_list_folders(std::string_view dir) {
    return names_in(dir, true);
}

bool dir_exists(std::string_view path) {
    const DWORD a = GetFileAttributesW(widen(path).c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

bool dir_move(std::string_view from, std::string_view to) {
    return MoveFileExW(widen(from).c_str(), widen(to).c_str(), 0) != 0;
}

bool file_link(std::string_view from, std::string_view to) {
    return CreateHardLinkW(widen(to).c_str(), widen(from).c_str(), nullptr) != 0;
}

bool file_read_all(std::string_view path, std::string* out, usize max_bytes, std::string* error) {
    HANDLE h = CreateFileW(widen(path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        *error = std::string("cannot open '") + std::string(path) + "': " + last_error_message();
        return false;
    }
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(h, &size) || static_cast<u64>(size.QuadPart) > max_bytes) {
        *error = std::string("'") + std::string(path) + "' is too large or unreadable";
        CloseHandle(h);
        return false;
    }
    out->resize(static_cast<usize>(size.QuadPart));
    usize done = 0;
    while (done < out->size()) {
        DWORD got = 0;
        const DWORD chunk = static_cast<DWORD>(std::min<usize>(out->size() - done, 1u << 30));
        if (!ReadFile(h, out->data() + done, chunk, &got, nullptr) || got == 0) {
            *error = std::string("read error in '") + std::string(path) + "': " + last_error_message();
            CloseHandle(h);
            return false;
        }
        done += got;
    }
    CloseHandle(h);
    return true;
}

std::string path_parent(std::string_view path) {
    const usize slash = path.find_last_of("\\/");
    return slash == std::string_view::npos ? std::string() : std::string(path.substr(0, slash));
}

bool file_write_atomic(std::string_view path, std::string_view data, std::string* error) {
    const std::string parent = path_parent(path);
    if (!parent.empty() && !dir_create_all(parent)) {
        *error = "cannot create directory '" + parent + "': " + last_error_message();
        return false;
    }
    const std::string tmp = std::string(path) + ".tmp";
    HANDLE h = CreateFileW(widen(tmp).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        *error = "cannot create '" + tmp + "': " + last_error_message();
        return false;
    }
    usize done = 0;
    bool ok = true;
    while (done < data.size() && ok) {
        DWORD put = 0;
        const DWORD chunk = static_cast<DWORD>(std::min<usize>(data.size() - done, 1u << 30));
        ok = WriteFile(h, data.data() + done, chunk, &put, nullptr) && put > 0;
        done += put;
    }
    ok = ok && FlushFileBuffers(h);
    CloseHandle(h);
    if (!ok || !MoveFileExW(widen(tmp).c_str(), widen(path).c_str(),
                            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        *error = "cannot write '" + std::string(path) + "': " + last_error_message();
        DeleteFileW(widen(tmp).c_str());
        return false;
    }
    return true;
}

std::string temp_dir() {
    wchar_t buf[MAX_PATH + 1];
    const DWORD n = GetTempPathW(MAX_PATH + 1, buf);
    return n ? narrow(std::wstring_view(buf, n)) : std::string(".\\");
}

std::string user_config_dir() {
    wchar_t buf[MAX_PATH + 1];
    const DWORD n = GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH + 1);
    if (n == 0 || n > MAX_PATH) {
        return std::string(".\\");
    }
    std::string dir = narrow(std::wstring_view(buf, n)) + "/VoxForge/";
    if (!dir_create_all(dir)) {
        return std::string(".\\");
    }
    return dir;
}

std::string program_dir() {
    wchar_t buf[2048];
    const DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    return n == 0 || n == std::size(buf) ? std::string(".") : path_parent(narrow(std::wstring_view(buf, n)));
}

bool set_work_dir(std::string_view path) {
    return SetCurrentDirectoryW(widen(path).c_str()) != 0;
}

void message_box(const std::string& title, const std::string& text) {
    MessageBoxW(nullptr, widen(text).c_str(), widen(title).c_str(), MB_OK | MB_ICONERROR);
}

bool ask_box(const std::string& title, const std::string& question) {
    return MessageBoxW(nullptr, widen(question).c_str(), widen(title).c_str(),
                       MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES;
}

void show_in_folder(std::string_view path) {
    const std::wstring args = L"/select,\"" + widen(path_absolute(path)) + L"\"";
    ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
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
