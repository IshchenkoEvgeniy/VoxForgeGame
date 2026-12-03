#pragma once

#include "core/types.h"

#include <string_view>

// Interned strings: StringId 0 is the empty string. Ids are stable for the process lifetime and
// survive game hot reloads. Never persisted raw (saves store the text).
namespace vf::strings {

u32 intern(std::string_view s);
std::string_view get(u32 id); // empty view for unknown ids

} // namespace vf::strings
