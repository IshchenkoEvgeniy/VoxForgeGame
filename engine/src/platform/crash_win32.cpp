#include "platform/crash.h"
#include "platform/platform.h"

#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>
// Win32 headers need this order: windows.h first.
// clang-format off
#include <windows.h>
#include <dbghelp.h>
// clang-format on

namespace vf::platform {
namespace {

constexpr usize kKeep = 10;
constexpr DWORD kPatienceMs = 20'000;

// The heap may be broken or locked when the report is written: everything it needs lies here already.
struct Watch {
    std::string dir; // of the reports
    wchar_t wide_dir[1024] = {}, log[1024] = {}, journal[1024] = {};
    char about[4096] = {};
    std::atomic<u64> run{0};
    HANDLE wake = nullptr, done = nullptr;
    std::atomic_flag crashed = ATOMIC_FLAG_INIT;
    std::mutex report; // crash_report from several threads
    // Of the thread that crashed.
    DWORD thread = 0;
    HANDLE thread_handle = nullptr;
    EXCEPTION_POINTERS* exception = nullptr;
    EXCEPTION_POINTERS own{}; // abort() has none
    EXCEPTION_RECORD own_record{};
    CONTEXT own_context{};
    char text[65536] = {};
    usize size = 0;
    wchar_t stem[1200] = {};
};

Watch& watch() {
    static Watch* w = new Watch; // never destroyed: a crash may come during the exit
    return *w;
}

void put(const char* format, ...) {
    Watch& w = watch();
    va_list args;
    va_start(args, format);
    const int n = std::vsnprintf(w.text + w.size, sizeof(w.text) - w.size, format, args);
    va_end(args);
    if (n > 0) {
        w.size = std::min(w.size + static_cast<usize>(n), sizeof(w.text) - 1);
    }
}

HANDLE create(const wchar_t* suffix, DWORD how) {
    wchar_t path[1300];
    std::swprintf(path, std::size(path), L"%ls%ls", watch().stem, suffix);
    return CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr, how, FILE_ATTRIBUTE_NORMAL, nullptr);
}

bool write_text(const wchar_t* suffix, const char* data, usize size) {
    const HANDLE h = create(suffix, CREATE_ALWAYS);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD put_bytes = 0;
    const bool ok = WriteFile(h, data, static_cast<DWORD>(size), &put_bytes, nullptr) && put_bytes == size;
    CloseHandle(h);
    return ok;
}

const char* exception_name(DWORD code) {
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION:
        return "access violation";
    case EXCEPTION_STACK_OVERFLOW:
        return "stack overflow";
    case EXCEPTION_ILLEGAL_INSTRUCTION:
        return "illegal instruction";
    case EXCEPTION_INT_DIVIDE_BY_ZERO:
        return "integer division by zero";
    case EXCEPTION_IN_PAGE_ERROR:
        return "a page could not be read";
    case 0xE06D7363:
        return "C++ exception that nobody caught";
    case 0xE0000001:
        return "abort: a failed assertion or an exception in noexcept code, see the end of the log";
    default:
        return "exception";
    }
}

void begin_text(const char* what) {
    Watch& w = watch();
    w.size = 0;
    SYSTEMTIME t{};
    GetLocalTime(&t);
    std::swprintf(w.stem, std::size(w.stem), L"%ls/%04u-%02u-%02u_%02u-%02u-%02u-%03u", w.wide_dir, t.wYear,
                  t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    put("%s\n\ntime: %04u-%02u-%02u %02u:%02u:%02u\nticks run: %llu\n%s\n", what, t.wYear, t.wMonth, t.wDay,
        t.wHour, t.wMinute, t.wSecond, static_cast<unsigned long long>(w.run.load()), w.about);
}

void copy_logs() {
    Watch& w = watch();
    wchar_t path[1300];
    std::swprintf(path, std::size(path), L"%ls.log.jsonl", w.stem);
    CopyFileW(w.log, path, FALSE);
    std::swprintf(path, std::size(path), L"%ls.commands.jsonl", w.stem);
    if (CopyFileW(w.journal, path, FALSE)) {
        const HANDLE h = create(L".commands.jsonl", OPEN_EXISTING); // how far a replay has to go
        if (h != INVALID_HANDLE_VALUE) {
            char line[64];
            const int n = std::snprintf(line, sizeof(line), "{\"run\":%llu,\"crash\":true}\n",
                                        static_cast<unsigned long long>(w.run.load()));
            DWORD done = 0;
            SetFilePointer(h, 0, nullptr, FILE_END);
            WriteFile(h, line, static_cast<DWORD>(n), &done, nullptr);
            CloseHandle(h);
        }
    }
}

void put_stack() {
    Watch& w = watch();
    const HANDLE process = GetCurrentProcess();
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES | SYMOPT_FAIL_CRITICAL_ERRORS);
    if (!SymInitialize(process, nullptr, TRUE)) {
        put("\nno symbols: error %lu\n", GetLastError());
    }
    CONTEXT context = *w.exception->ContextRecord;
    STACKFRAME64 f{};
    f.AddrPC = {context.Rip, 0, AddrModeFlat};
    f.AddrFrame = {context.Rbp, 0, AddrModeFlat};
    f.AddrStack = {context.Rsp, 0, AddrModeFlat};
    put("\nstack:\n");
    for (int i = 0; i < 64; ++i) {
        if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, process, w.thread_handle, &f, &context, nullptr,
                         SymFunctionTableAccess64, SymGetModuleBase64, nullptr) ||
            f.AddrPC.Offset == 0) {
            break;
        }
        alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 512] = {};
        SYMBOL_INFO* symbol = reinterpret_cast<SYMBOL_INFO*>(buffer);
        symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
        symbol->MaxNameLen = 500;
        DWORD64 offset = 0;
        IMAGEHLP_MODULE64 module{};
        module.SizeOfStruct = sizeof(module);
        const bool has_module = SymGetModuleInfo64(process, f.AddrPC.Offset, &module);
        put("  %s!", has_module ? module.ModuleName : "?");
        if (SymFromAddr(process, f.AddrPC.Offset, &offset, symbol)) {
            put("%s", symbol->Name);
        } else {
            put("0x%llx", static_cast<unsigned long long>(f.AddrPC.Offset -
                                                          (has_module ? module.BaseOfImage : DWORD64{0})));
        }
        IMAGEHLP_LINE64 line{};
        line.SizeOfStruct = sizeof(line);
        DWORD column = 0;
        if (SymGetLineFromAddr64(process, f.AddrPC.Offset, &column, &line)) {
            put("  %s:%lu", line.FileName, line.LineNumber);
        }
        put("\n");
    }
}

// Waits for the crash of another thread: that one may have no stack left.
DWORD WINAPI writer(void*) {
    Watch& w = watch();
    WaitForSingleObject(w.wake, INFINITE);
    const EXCEPTION_RECORD& r = *w.exception->ExceptionRecord;
    char what[256];
    int n = std::snprintf(what, sizeof(what), "crash: %s (0x%08lx) in thread %lu",
                          exception_name(r.ExceptionCode), r.ExceptionCode, w.thread);
    if (r.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r.NumberParameters >= 2 && n > 0) {
        std::snprintf(what + n, sizeof(what) - static_cast<usize>(n), ", %s 0x%llx",
                      r.ExceptionInformation[0] == 1 ? "writing" : "reading",
                      static_cast<unsigned long long>(r.ExceptionInformation[1]));
    }
    begin_text(what);
    write_text(L".txt", w.text, w.size); // first what is certain to work
    copy_logs();
    const HANDLE unseen = create(L".unseen", CREATE_ALWAYS);
    if (unseen != INVALID_HANDLE_VALUE) {
        CloseHandle(unseen);
    }
    const HANDLE dump = create(L".dmp", CREATE_ALWAYS);
    if (dump != INVALID_HANDLE_VALUE) {
        MINIDUMP_EXCEPTION_INFORMATION info{w.thread, w.exception, FALSE};
        MiniDumpWriteDump(
            GetCurrentProcess(), GetCurrentProcessId(), dump,
            static_cast<MINIDUMP_TYPE>(MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithThreadInfo),
            &info, nullptr, nullptr);
        CloseHandle(dump);
    }
    put_stack();
    write_text(L".txt", w.text, w.size);
    SetEvent(w.done);
    return 0;
}

[[noreturn]] void crashed(EXCEPTION_POINTERS* exception, DWORD code) {
    Watch& w = watch();
    if (w.crashed.test_and_set()) {
        Sleep(INFINITE); // another thread was first and ends the process
    }
    w.thread = GetCurrentThreadId();
    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &w.thread_handle, 0, FALSE,
                    DUPLICATE_SAME_ACCESS);
    w.exception = exception;
    SetEvent(w.wake);
    WaitForSingleObject(w.done, kPatienceMs);
    TerminateProcess(GetCurrentProcess(), code);
    std::_Exit(3);
}

LONG WINAPI on_exception(EXCEPTION_POINTERS* exception) {
    crashed(exception, exception->ExceptionRecord->ExceptionCode);
}

void on_abort(int) {
    Watch& w = watch();
    RtlCaptureContext(&w.own_context);
    w.own_record.ExceptionCode = 0xE0000001;
    w.own = {&w.own_record, &w.own_context};
    crashed(&w.own, 3);
}

void wide(std::string_view s, wchar_t* out, usize size) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out,
                                      static_cast<int>(size) - 1);
    out[n] = 0;
}

std::string report_path(std::string_view suffix) {
    const Watch& w = watch();
    char stem[1300 * 3] = {};
    WideCharToMultiByte(CP_UTF8, 0, w.stem, -1, stem, sizeof(stem) - 1, nullptr, nullptr);
    return std::string(stem).append(suffix);
}

} // namespace

std::string crash_watch(std::string_view log_dir) {
    Watch& w = watch();
    const std::string logs = path_absolute(log_dir);
    w.dir = logs + "/crashes";
    wide(w.dir, w.wide_dir, std::size(w.wide_dir));
    wide(logs + "/latest.jsonl", w.log, std::size(w.log));
    wide(logs + "/commands.jsonl", w.journal, std::size(w.journal));

    std::string unseen;
    std::vector<std::string> stems;
    for (const std::string& name : dir_list(w.dir)) {
        const std::string stem = name.substr(0, name.find('.'));
        if (name.ends_with(".unseen")) {
            unseen = w.dir + "/" + stem + ".txt";
            file_delete(w.dir + "/" + name);
        } else if (name.ends_with(".txt")) {
            stems.push_back(stem);
        }
    }
    std::sort(stems.begin(), stems.end());
    for (usize i = 0; i + kKeep < stems.size(); ++i) {
        for (const char* suffix : {".txt", ".dmp", ".log.jsonl", ".commands.jsonl"}) {
            file_delete(w.dir + "/" + stems[i] + suffix);
        }
    }
    if (w.wake || !dir_create_all(w.dir)) {
        return unseen;
    }
    w.wake = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    w.done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    const HANDLE thread = CreateThread(nullptr, 0, writer, nullptr, 0, nullptr);
    if (!w.wake || !w.done || !thread) {
        return unseen;
    }
    CloseHandle(thread);
    ULONG spare = 32 * 1024; // for the filter after a stack overflow of the main thread
    SetThreadStackGuarantee(&spare);
    SetUnhandledExceptionFilter(on_exception);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    std::signal(SIGABRT, on_abort);
    return unseen;
}

void crash_about(std::string_view text) {
    Watch& w = watch();
    const usize n = std::min(text.size(), sizeof(w.about) - 1);
    std::memcpy(w.about, text.data(), n);
    w.about[n] = 0;
}

void crash_run(u64 ticks_run) {
    watch().run.store(ticks_run, std::memory_order_relaxed);
}

std::string crash_report(std::string_view what) {
    Watch& w = watch();
    std::lock_guard lock(w.report);
    if (w.dir.empty() || !dir_create_all(w.dir)) {
        return {};
    }
    begin_text(std::string(what).c_str());
    if (!write_text(L".txt", w.text, w.size)) {
        return {};
    }
    copy_logs();
    return report_path(".txt");
}

} // namespace vf::platform
