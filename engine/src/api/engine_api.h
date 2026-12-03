#pragma once

#include "vf/vf_api.h"

#include <string_view>

namespace vf::api {

// The VfEngineApi table handed to game modules. NULL entries are not implemented yet (v0.x).
const VfEngineApi* engine_api();

// Per-thread error message returned by VfEngineApi::last_error.
void set_last_error(std::string_view message);

} // namespace vf::api
