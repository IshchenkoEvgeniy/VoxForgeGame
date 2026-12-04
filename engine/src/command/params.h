#pragma once

#include "core/types.h"

#include <initializer_list>
#include <string>
#include <string_view>

struct yyjson_val;

// Strict parsing of built-in command params, with errors that say what to fix.
namespace vf::params {

// Fails on keys outside `allowed` (typos must not pass silently).
bool check_keys(yyjson_val* params, std::initializer_list<std::string_view> allowed, std::string* error);
yyjson_val* get(yyjson_val* params, const char* key); // NULL if absent
bool get_u64(yyjson_val* params, const char* key, u64 def, u64 min, u64 max, u64* out, std::string* error);
bool get_str(yyjson_val* params, const char* key, std::string_view* out, std::string* error, bool required);
bool get_bool(yyjson_val* params, const char* key, bool def, bool* out, std::string* error);

} // namespace vf::params
