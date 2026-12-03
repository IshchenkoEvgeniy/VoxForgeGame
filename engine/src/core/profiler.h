#pragma once

// Profiling macros (Tracy). Compiled out when TRACY_ENABLE is not defined (Release).
// Games profile through VfEngineApi::profile_begin/end so there is exactly one Tracy instance.
#include <tracy/Tracy.hpp>

#define VF_PROFILE_SCOPE(name)       ZoneScopedN(name)
#define VF_PROFILE_FRAME()           FrameMark
#define VF_PROFILE_PLOT(name, value) TracyPlot(name, value)
#define VF_PROFILE_THREAD_NAME(name) tracy::SetThreadName(name)
