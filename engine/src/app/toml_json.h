#pragma once

#include "core/json.h"

#include <toml++/toml.hpp>

namespace vf {

// A TOML value as JSON, so that content files go through the same schemas as commands.
inline void write_json(JsonWriter& out, const toml::node& n) {
    if (const toml::table* t = n.as_table()) {
        out.begin_object();
        for (const auto& [key, value] : *t) {
            out.key(key.str());
            write_json(out, value);
        }
        out.end_object();
    } else if (const toml::array* a = n.as_array()) {
        out.begin_array();
        for (const toml::node& value : *a) {
            write_json(out, value);
        }
        out.end_array();
    } else if (const auto* s = n.as_string()) {
        out.string(s->get());
    } else if (const auto* i = n.as_integer()) {
        out.i64(i->get());
    } else if (const auto* f = n.as_floating_point()) {
        out.f64(f->get());
    } else if (const auto* b = n.as_boolean()) {
        out.boolean(b->get());
    } else {
        out.null(); // dates: the schema refuses them
    }
}

} // namespace vf
