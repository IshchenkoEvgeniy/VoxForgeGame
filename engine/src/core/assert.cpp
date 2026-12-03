#include "core/assert.h"

#include "core/log.h"

#include <cstdlib>
#include <format>

namespace vf::detail {

void assert_fail(const char* expr, const char* file, int line, const char* msg) {
    log::write(log::Level::Error, "core", file, static_cast<u32>(line),
               std::format("assertion failed: {} — {}", expr, msg));
    log::flush();
    std::abort(); // a debugger attached to the process breaks here (SIGABRT)
}

} // namespace vf::detail
