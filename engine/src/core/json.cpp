#include "core/json.h"

#include <cmath>
#include <cstdio>
#include <format>

namespace vf {

void json_append_escaped(std::string& out, std::string_view s) {
    out.push_back('"');
    for (char ch : s) {
        const auto c = static_cast<unsigned char>(ch);
        switch (c) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (c < 0x20) {
                char esc[8];
                std::snprintf(esc, sizeof(esc), "\\u%04x", c);
                out += esc;
            } else {
                out.push_back(ch);
            }
        }
    }
    out.push_back('"');
}

void JsonWriter::before_value() {
    if (m_after_key) {
        m_after_key = false;
        return;
    }
    if (!m_first.empty()) {
        if (!m_first.back()) {
            m_out.push_back(',');
        }
        m_first.back() = false;
    }
}

void JsonWriter::begin_object() {
    before_value();
    m_out.push_back('{');
    m_first.push_back(true);
}

void JsonWriter::end_object() {
    m_out.push_back('}');
    if (!m_first.empty()) {
        m_first.pop_back();
    }
}

void JsonWriter::begin_array() {
    before_value();
    m_out.push_back('[');
    m_first.push_back(true);
}

void JsonWriter::end_array() {
    m_out.push_back(']');
    if (!m_first.empty()) {
        m_first.pop_back();
    }
}

void JsonWriter::key(std::string_view k) {
    before_value();
    json_append_escaped(m_out, k);
    m_out.push_back(':');
    m_after_key = true;
}

void JsonWriter::string(std::string_view v) {
    before_value();
    json_append_escaped(m_out, v);
}

void JsonWriter::i64(vf::i64 v) {
    before_value();
    m_out += std::to_string(v);
}

void JsonWriter::u64(vf::u64 v) {
    before_value();
    m_out += std::to_string(v);
}

void JsonWriter::f64(vf::f64 v) {
    before_value();
    if (!std::isfinite(v)) {
        m_out += "null"; // JSON has no NaN/Inf
        return;
    }
    m_out += std::format("{}", v); // shortest round-trip representation
}

void JsonWriter::boolean(bool v) {
    before_value();
    m_out += v ? "true" : "false";
}

void JsonWriter::null() {
    before_value();
    m_out += "null";
}

void JsonWriter::raw(std::string_view json) {
    before_value();
    m_out += json;
}

} // namespace vf
