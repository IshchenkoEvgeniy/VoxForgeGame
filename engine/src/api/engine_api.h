#pragma once

#include "vf/vf_api.h"

#include <string>
#include <string_view>

namespace vf::api {

// The VfEngineApi table handed to game modules. NULL entries are not implemented yet (v0.x).
const VfEngineApi* engine_api();

// Per-thread error message returned by VfEngineApi::last_error.
void set_last_error(std::string_view message);
std::string last_error_copy();

const char* result_name(VfResult r); // "VF_ERR_NOT_FOUND", ...

} // namespace vf::api
