#pragma once

#include "core/types.h"

#include <cstring>
#include <string>
#include <string_view>
#include <type_traits>

// Little-endian binary writer and bounds-checked reader for file formats and history deltas. The
// reader never reads past the end: after a short read `ok()` is false and values are zero.
namespace vf {

class ByteWriter {
  public:
    template <class T> void put(T v) {
        static_assert(std::is_trivially_copyable_v<T>);
        m_buf.append(reinterpret_cast<const char*>(&v), sizeof(T));
    }
    void bytes(const void* p, usize n) { m_buf.append(static_cast<const char*>(p), n); }
    std::string& buffer() { return m_buf; }
    std::string take() { return std::move(m_buf); }
    usize size() const { return m_buf.size(); }

  private:
    std::string m_buf;
};

class ByteReader {
  public:
    explicit ByteReader(std::string_view data) : m_p(data.data()), m_end(data.data() + data.size()) {}

    template <class T> T get() {
        T v{};
        if (need(sizeof(T))) {
            std::memcpy(&v, m_p, sizeof(T));
            m_p += sizeof(T);
        }
        return v;
    }
    bool bytes(void* dst, usize n) {
        if (!need(n)) {
            return false;
        }
        std::memcpy(dst, m_p, n);
        m_p += n;
        return true;
    }
    bool ok() const { return m_ok; }
    usize remaining() const { return static_cast<usize>(m_end - m_p); }

  private:
    bool need(usize n) {
        if (!m_ok || static_cast<usize>(m_end - m_p) < n) {
            m_ok = false;
            return false;
        }
        return true;
    }
    const char* m_p;
    const char* m_end;
    bool m_ok = true;
};

} // namespace vf
