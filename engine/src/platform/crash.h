#pragma once

#include "core/types.h"

#include <string>
#include <string_view>

// Reports about crashes (docs/architecture/09-ai-integration.md, "Отчёт о падении"; ADR-085): a text with
// the stack, a minidump and copies of the log and the command journal in <log_dir>/crashes/. They stay on
// this computer. Rust panics are caught before; what the OS kills at once (__fastfail) leaves no report.
namespace vf::platform {

// Watches the whole process from now on. The newest 10 reports are kept. Returns the report of a crash
// that nobody was told about yet ("" if none).
std::string crash_watch(std::string_view log_dir);
void crash_about(std::string_view text); // the same for the whole run: build, arguments, graphics card
void crash_run(u64 ticks_run);           // cheap: every tick
// A report without a crash: the engine goes on. Returns its path, "" if it could not be written.
std::string crash_report(std::string_view what);

} // namespace vf::platform
