#pragma once

#include "core/json.h"

#include <string>
#include <string_view>

namespace vf::editor {

// A JSON string literal (quoted, escaped) for command params built with std::format.
inline std::string jstr(std::string_view s) {
    std::string out;
    json_append_escaped(out, s);
    return out;
}

} // namespace vf::editor
