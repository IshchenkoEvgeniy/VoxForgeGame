#pragma once

// Strict reading of the TOML files of blocks/ (internal): unknown keys and wrong types are errors
// with the file and the line.
#include "core/types.h"

#include <format>
#include <initializer_list>
#include <string>
#include <string_view>
#include <toml++/toml.hpp>
#include <vector>

namespace vf::blocks {

class TomlReader {
  public:
    TomlReader(std::string_view path, std::string* error) : m_path(path), m_error(error) {}

    bool ok() const { return m_ok; }
    bool fail(const toml::node& n, const std::string& msg) {
        if (m_ok) { // the first error is reported
            *m_error = std::format("{}:{}: {}", m_path, n.source().begin.line, msg);
            m_ok = false;
        }
        return false;
    }
    bool keys(const toml::table& t, std::initializer_list<std::string_view> allowed) {
        for (const auto& [key, node] : t) {
            bool known = false;
            for (const std::string_view a : allowed) {
                known = known || key.str() == a;
            }
            if (!known) {
                std::string list;
                for (const std::string_view a : allowed) {
                    list += list.empty() ? "" : ", ";
                    list += a;
                }
                return fail(node, std::format("unknown key '{}' (allowed: {})", key.str(), list));
            }
        }
        return true;
    }
    void str(const toml::table& t, std::string_view key, std::string* out) {
        if (const toml::node* n = t.get(key)) {
            if (const auto v = n->value_exact<std::string>()) {
                *out = *v;
            } else {
                fail(*n, std::format("'{}' must be a string", key));
            }
        }
    }
    void boolean(const toml::table& t, std::string_view key, bool* out) {
        if (const toml::node* n = t.get(key)) {
            if (const auto v = n->value_exact<bool>()) {
                *out = *v;
            } else {
                fail(*n, std::format("'{}' must be true or false", key));
            }
        }
    }
    void integer(const toml::table& t, std::string_view key, i32 lo, i32 hi, i32* out) {
        if (const toml::node* n = t.get(key)) {
            const auto v = n->value_exact<i64>();
            if (v && *v >= lo && *v <= hi) {
                *out = static_cast<i32>(*v);
            } else {
                fail(*n, std::format("'{}' must be an integer {}..{}", key, lo, hi));
            }
        }
    }
    void strings(const toml::table& t, std::string_view key, std::vector<std::string>* out) {
        if (const toml::node* n = t.get(key)) {
            const toml::array* a = n->as_array();
            if (!a) {
                fail(*n, std::format("'{}' must be an array of strings", key));
                return;
            }
            out->clear();
            for (const toml::node& e : *a) {
                if (const auto v = e.value_exact<std::string>()) {
                    out->push_back(*v);
                } else {
                    fail(e, std::format("'{}' must be an array of strings", key));
                }
            }
        }
    }
    // Property values may be strings, integers or booleans; kept as text.
    bool value_text(const toml::node& n, std::string* out) {
        if (const auto b = n.value_exact<bool>()) {
            *out = *b ? "true" : "false";
        } else if (const auto i = n.value_exact<i64>()) {
            *out = std::format("{}", *i);
        } else if (const auto s = n.value_exact<std::string>()) {
            *out = *s;
        } else {
            return fail(n, "expected a name, an integer or a boolean");
        }
        return true;
    }
    bool values(const toml::node& n, std::vector<std::string>* out) { // one value or an array
        out->clear();
        if (const toml::array* a = n.as_array()) {
            for (const toml::node& e : *a) {
                out->emplace_back();
                if (!value_text(e, &out->back())) {
                    return false;
                }
            }
            return !out->empty() || fail(n, "expected at least one value");
        }
        out->emplace_back();
        return value_text(n, &out->back());
    }

  private:
    std::string m_path;
    std::string* m_error;
    bool m_ok = true;
};

struct Rule;
struct Shape;
// Names in `when`, rules and orientation refer to properties that exist and fit.
bool check_shape(TomlReader& r, const toml::table& root, const Shape& s);
// [[rule]] tables, the same in templates and families.
bool read_rules(TomlReader& r, const toml::node& node, std::vector<Rule>* out);

} // namespace vf::blocks
