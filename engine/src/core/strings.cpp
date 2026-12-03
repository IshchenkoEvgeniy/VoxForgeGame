#include "core/strings.h"

#include <deque>
#include <mutex>
#include <string>
#include <unordered_map>

namespace vf::strings {
namespace {

struct Table {
    std::mutex mutex;
    std::deque<std::string> storage{std::string()}; // deque: stable addresses; id 0 = ""
    std::unordered_map<std::string_view, u32> index{{std::string_view(), 0u}};
};

Table& table() {
    static Table t;
    return t;
}

} // namespace

u32 intern(std::string_view s) {
    Table& t = table();
    std::lock_guard lock(t.mutex);
    if (auto it = t.index.find(s); it != t.index.end()) {
        return it->second;
    }
    const auto id = static_cast<u32>(t.storage.size());
    const std::string& stored = t.storage.emplace_back(s);
    t.index.emplace(std::string_view(stored), id);
    return id;
}

std::string_view get(u32 id) {
    Table& t = table();
    std::lock_guard lock(t.mutex);
    return id < t.storage.size() ? std::string_view(t.storage[id]) : std::string_view();
}

} // namespace vf::strings
