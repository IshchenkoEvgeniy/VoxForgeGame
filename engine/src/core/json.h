#pragma once

#include "core/types.h"

#include <string>
#include <string_view>
#include <vector>

namespace vf {

// Streaming JSON writer (cold path: RPC responses, reflection, logs). Commas are inserted
// automatically; keys must be written with key() inside objects.
class JsonWriter {
  public:
    void begin_object();
    void end_object();
    void begin_array();
    void end_array();
    void key(std::string_view k);
    void string(std::string_view v);
    void i64(i64 v);
    void u64(u64 v);
    void f64(f64 v);
    void boolean(bool v);
    void null();
    void raw(std::string_view json); // pre-serialized JSON value

    const std::string& str() const { return m_out; }
    std::string take() { return std::move(m_out); }
    bool empty() const { return m_out.empty(); }

  private:
    void before_value();

    std::string m_out;
    std::vector<bool> m_first; // per open container: no element written yet
    bool m_after_key = false;
};

void json_append_escaped(std::string& out, std::string_view s); // with surrounding quotes

} // namespace vf
