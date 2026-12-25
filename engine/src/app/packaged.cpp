#include "app/packaged.h"

#include "core/types.h"
#include "platform/platform.h"

#include <algorithm>
#include <format>
#include <toml++/toml.hpp>

namespace vf {

bool read_start_file(const std::string& dir, std::vector<std::string>* argv, Packaged* out,
                     std::string* error) {
    const std::string path = dir + "/start.toml";
    if (!platform::file_exists(path)) {
        return true;
    }
    std::string text;
    if (!platform::file_read_all(path, &text, usize{1} << 16, error)) {
        *error = std::format("{}: {}", path, *error);
        return false;
    }
    const toml::parse_result parsed = toml::parse(text, path);
    if (!parsed) {
        *error =
            std::format("{}:{}: {}", path, parsed.error().source().begin.line, parsed.error().description());
        return false;
    }
    const toml::table& t = parsed.table();
    std::vector<std::string> args;
    if (const auto game = t["game"].value<std::string>()) {
        args.insert(args.end(), {"--game", *game});
    }
    const auto strings = [&](const char* key, const char* before) {
        const toml::array* list = t[key].as_array();
        if (!list) {
            return !t.contains(key);
        }
        for (const toml::node& n : *list) {
            if (!n.is_string()) {
                return false;
            }
            if (before) {
                args.emplace_back(before);
            }
            args.push_back(n.value_or(std::string()));
        }
        return true;
    };
    out->title = t["title"].value_or(std::string());
    // It names a folder.
    const bool good = !out->title.empty() && out->title.size() <= 64 && out->title.front() != '.' &&
                      out->title.find_first_of("\\/:*?\"<>|") == std::string::npos;
    if (!good || !strings("content", "--content") || !strings("args", nullptr)) {
        *error = std::format("{}: needs a title that can name a folder; 'content' and 'args' are lists of "
                             "strings",
                             path);
        return false;
    }
    if (!platform::set_work_dir(dir)) {
        *error = std::format("cannot work in {}", dir);
        return false;
    }
    argv->insert(argv->begin(), args.begin(), args.end());
    out->on = true;
    out->log_dir = platform::user_config_dir() + "games/" + out->title + "/logs";
    return true;
}

} // namespace vf
