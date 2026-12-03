#pragma once

namespace vf::detail {
[[noreturn]] void assert_fail(const char* expr, const char* file, int line, const char* msg);
} // namespace vf::detail

// VF_ASSERT: checked in debug/dev builds only. VF_VERIFY: always checked (cheap invariants).
#if defined(VF_DEV)
#define VF_ASSERT(cond, msg)                                                                                 \
    do {                                                                                                     \
        if (!(cond)) [[unlikely]]                                                                            \
            ::vf::detail::assert_fail(#cond, __FILE__, __LINE__, msg);                                       \
    } while (0)
#else
#define VF_ASSERT(cond, msg) ((void)0)
#endif

#define VF_VERIFY(cond, msg)                                                                                 \
    do {                                                                                                     \
        if (!(cond)) [[unlikely]]                                                                            \
            ::vf::detail::assert_fail(#cond, __FILE__, __LINE__, msg);                                       \
    } while (0)

#define VF_UNREACHABLE() ::vf::detail::assert_fail("unreachable", __FILE__, __LINE__, "")
