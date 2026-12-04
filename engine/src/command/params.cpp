#include "command/params.h"

#include <algorithm>
#include <format>
#include <yyjson.h>

namespace vf::params {

bool check_keys(yyjson_val* params, std::initializer_list<std::string_view> allowed, std::string* error) {
    if (!params || !yyjson_is_obj(params)) {
        return true;
    }
    size_t idx, max;
    yyjson_val *k, *v;
    yyjson_obj_foreach(params, idx, max, k, v) {
        const std::string_view key(yyjson_get_str(k), yyjson_get_len(k));
        if (std::find(allowed.begin(), allowed.end(), key) == allowed.end()) {
            std::string list;
            for (std::string_view a : allowed) {
                list += list.empty() ? std::string(a) : ", " + std::string(a);
            }
            *error = std::format("unknown parameter '{}' (allowed: {})", key, list.empty() ? "none" : list);
            return false;
        }
    }
    return true;
}

yyjson_val* get(yyjson_val* params, const char* key) {
    return params && yyjson_is_obj(params) ? yyjson_obj_get(params, key) : nullptr;
}

bool get_u64(yyjson_val* params, const char* key, u64 def, u64 min, u64 max, u64* out, std::string* error) {
    yyjson_val* v = get(params, key);
    if (!v) {
        *out = def;
        return true;
    }
    if (!yyjson_is_uint(v) || yyjson_get_uint(v) < min || yyjson_get_uint(v) > max) {
        *error = std::format("'{}' must be an integer in {}..{}", key, min, max);
        return false;
    }
    *out = yyjson_get_uint(v);
    return true;
}

bool get_str(yyjson_val* params, const char* key, std::string_view* out, std::string* error, bool required) {
    yyjson_val* v = get(params, key);
    if (!v) {
        if (required) {
            *error = std::format("missing required parameter '{}'", key);
            return false;
        }
        return true;
    }
    if (!yyjson_is_str(v)) {
        *error = std::format("'{}' must be a string", key);
        return false;
    }
    *out = std::string_view(yyjson_get_str(v), yyjson_get_len(v));
    return true;
}

bool get_bool(yyjson_val* params, const char* key, bool def, bool* out, std::string* error) {
    yyjson_val* v = get(params, key);
    if (!v) {
        *out = def;
        return true;
    }
    if (!yyjson_is_bool(v)) {
        *error = std::format("'{}' must be true or false", key);
        return false;
    }
    *out = yyjson_get_bool(v);
    return true;
}

} // namespace vf::params
