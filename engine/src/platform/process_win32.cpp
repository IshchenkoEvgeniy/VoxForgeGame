#include "platform/platform.h"
#include "platform/process.h"

#include <algorithm>
#include <vector>
// clang-format off
#include <windows.h>
#include <shellapi.h>
// clang-format on

namespace vf::platform {

struct Process {
    HANDLE process = nullptr;
    HANDLE job = nullptr;
};

namespace {

std::wstring wide(std::string_view s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<usize>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

// One argument as CommandLineToArgvW and the C runtime read it back.
void append_quoted(std::wstring* line, const std::wstring& arg) {
    if (!line->empty()) {
        *line += L' ';
    }
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
        *line += arg;
        return;
    }
    *line += L'"';
    usize slashes = 0;
    for (const wchar_t c : arg) {
        if (c == L'\\') {
            ++slashes;
            continue;
        }
        line->append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        slashes = 0;
        *line += c;
    }
    line->append(slashes * 2, L'\\');
    *line += L'"';
}

struct CloseWindows {
    std::vector<DWORD> pids;
    u32 count = 0;
};

BOOL CALLBACK close_window(HWND window, LPARAM user) {
    auto* c = reinterpret_cast<CloseWindows*>(user);
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (IsWindowVisible(window) && std::find(c->pids.begin(), c->pids.end(), pid) != c->pids.end()) {
        PostMessageW(window, WM_CLOSE, 0, 0);
        ++c->count;
    }
    return TRUE;
}

} // namespace

Process* process_start(std::span<const std::string> command, std::string_view cwd, std::string_view log_path,
                       std::string* error) {
    std::wstring line;
    for (const std::string& a : command) {
        append_quoted(&line, wide(a));
    }
    (void)dir_create_all(path_parent(log_path));
    SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
    HANDLE out = CreateFileW(wide(log_path).c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                             &inherit, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE) {
        *error = "cannot write " + std::string(log_path) + ": " + last_error_message();
        return nullptr;
    }
    HANDLE in = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING,
                            0, nullptr);
    HANDLE job = CreateJobObjectW(nullptr, nullptr);

    // Only these two handles go to the program: not the sockets and files of the engine.
    HANDLE handles[2] = {out, in};
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<char> memory(size);
    auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(memory.data());
    bool ok = in != INVALID_HANDLE_VALUE && job && InitializeProcThreadAttributeList(list, 1, 0, &size);
    const bool listed = ok;
    ok = ok && UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles, sizeof(handles),
                                         nullptr, nullptr);
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = in;
    si.StartupInfo.hStdOutput = out;
    si.StartupInfo.hStdError = out;
    si.lpAttributeList = list;
    PROCESS_INFORMATION pi{};
    const std::wstring dir = wide(cwd);
    // Suspended until it is in the job: nothing it starts gets away.
    ok = ok && CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE,
                              CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT, nullptr,
                              dir.empty() ? nullptr : dir.c_str(), &si.StartupInfo, &pi);
    if (!ok) {
        *error = "cannot start " + command[0] + ": " + last_error_message();
    } else if (!AssignProcessToJobObject(job, pi.hProcess)) {
        *error = "cannot watch " + command[0] + ": " + last_error_message();
        TerminateProcess(pi.hProcess, 1);
        ok = false;
    } else {
        ResumeThread(pi.hThread);
    }
    if (listed) {
        DeleteProcThreadAttributeList(list);
    }
    CloseHandle(out);
    if (in != INVALID_HANDLE_VALUE) {
        CloseHandle(in);
    }
    if (pi.hThread) {
        CloseHandle(pi.hThread);
    }
    if (ok) {
        return new Process{pi.hProcess, job};
    }
    if (pi.hProcess) {
        CloseHandle(pi.hProcess);
    }
    if (job) {
        CloseHandle(job);
    }
    return nullptr;
}

bool process_ended(Process* p, i32* exit_code) {
    if (WaitForSingleObject(p->process, 0) != WAIT_OBJECT_0) {
        return false;
    }
    DWORD code = 0;
    GetExitCodeProcess(p->process, &code);
    *exit_code = static_cast<i32>(code);
    return true;
}

u32 process_ask_to_close(Process* p) {
    constexpr usize kMax = 256;
    std::vector<char> memory(sizeof(JOBOBJECT_BASIC_PROCESS_ID_LIST) + kMax * sizeof(ULONG_PTR));
    auto* list = reinterpret_cast<JOBOBJECT_BASIC_PROCESS_ID_LIST*>(memory.data());
    if (!QueryInformationJobObject(p->job, JobObjectBasicProcessIdList, list,
                                   static_cast<DWORD>(memory.size()), nullptr)) {
        return 0;
    }
    CloseWindows c;
    for (DWORD i = 0; i < list->NumberOfProcessIdsInList; ++i) {
        c.pids.push_back(static_cast<DWORD>(list->ProcessIdList[i]));
    }
    EnumWindows(close_window, reinterpret_cast<LPARAM>(&c));
    return c.count;
}

void process_end_all(Process* p) {
    TerminateJobObject(p->job, 1);
}

void process_release(Process* p) {
    if (p) {
        CloseHandle(p->process);
        CloseHandle(p->job); // no limits are set: the programs go on
        delete p;
    }
}

bool open_with_system(std::string_view path, std::string* error) {
    const auto r = reinterpret_cast<INT_PTR>(
        ShellExecuteW(nullptr, L"open", wide(path).c_str(), nullptr, nullptr, SW_SHOWNORMAL));
    if (r <= 32) {
        *error = "cannot open " + std::string(path) + ": " + last_error_message();
        return false;
    }
    return true;
}

bool file_read_tail(std::string_view path, usize max_bytes, std::string* out, bool* cut) {
    out->clear();
    *cut = false;
    HANDLE f =
        CreateFileW(wide(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        return false;
    }
    LARGE_INTEGER size{};
    bool ok = GetFileSizeEx(f, &size) != 0;
    const u64 all = ok ? static_cast<u64>(size.QuadPart) : 0;
    const u64 n = std::min<u64>(all, max_bytes);
    LARGE_INTEGER from{};
    from.QuadPart = static_cast<LONGLONG>(all - n);
    ok = ok && SetFilePointerEx(f, from, nullptr, FILE_BEGIN);
    out->resize(static_cast<usize>(n));
    DWORD got = 0;
    ok = ok && ReadFile(f, out->data(), static_cast<DWORD>(n), &got, nullptr);
    out->resize(ok ? got : 0);
    *cut = n < all;
    CloseHandle(f);
    return ok;
}

} // namespace vf::platform
