#include "launcher/launcher.h"

#include "blocks/toml_read.h"
#include "plan/plan.h"

#include <algorithm>
#include <format>
#include <set>

namespace vf::launcher {
namespace {

// Length of the valid UTF-8 sequence at `i`; 0: none begins there.
usize utf8_length(std::string_view s, usize i) {
    const auto c = static_cast<unsigned char>(s[i]);
    const usize n = c < 0x80                ? 1
                    : c >= 0xC2 && c < 0xE0 ? 2
                    : c >= 0xE0 && c < 0xF0 ? 3
                    : c >= 0xF0 && c < 0xF5 ? 4
                                            : 0;
    if (n == 0 || i + n > s.size()) {
        return 0;
    }
    for (usize k = 1; k < n; ++k) {
        if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) {
            return 0;
        }
    }
    return n;
}

std::string clean(std::string_view s) {
    while (!s.empty() && s.back() == '\r') {
        s.remove_suffix(1);
    }
    if (const usize last = s.rfind('\r'); last != std::string_view::npos) {
        s.remove_prefix(last + 1);
    }
    std::string out;
    for (usize i = 0; i < s.size();) {
        if (s[i] == '\x1b') { // ESC [ ... letter
            ++i;
            if (i < s.size() && s[i] == '[') {
                ++i;
                while (i < s.size() && !(s[i] >= '@' && s[i] <= '~')) {
                    ++i;
                }
                ++i;
            }
            continue;
        }
        const usize n = utf8_length(s, i);
        if (n == 0) {
            out += '?';
            ++i;
        } else {
            if (s[i] == '\t') {
                out += "    ";
            } else if (static_cast<unsigned char>(s[i]) >= 0x20) {
                out.append(s, i, n);
            }
            i += n;
        }
    }
    return out;
}

} // namespace

const Item* Board::find(std::string_view id) const {
    const auto it = std::find_if(items.begin(), items.end(), [&](const Item& i) { return i.id == id; });
    return it == items.end() ? nullptr : &*it;
}

bool parse_board(std::string_view text, std::string_view path, Board* out, std::string* error) {
    const toml::parse_result parsed = toml::parse(text, path);
    if (!parsed) {
        *error = std::format("{}:{}: TOML syntax error: {}", path, parsed.error().source().begin.line,
                             parsed.error().description());
        return false;
    }
    const toml::table& t = parsed.table();
    blocks::TomlReader r(path, error);
    i32 format = 1;
    Board b;
    std::set<std::string> ids, groups;
    r.keys(t, {"format", "title", "group", "item"});
    r.integer(t, "format", 1, 1, &format);
    r.str(t, "title", &b.title);
    for (const char* kind : {"group", "item"}) {
        const toml::node* n = t.get(kind);
        const toml::array* list = n ? n->as_array() : nullptr;
        if (n && !list) {
            return r.fail(*n, std::format("write [[{}]]", kind));
        }
        for (usize i = 0; list && i < list->size(); ++i) {
            const toml::table* c = list->get(i)->as_table();
            if (!c) {
                return r.fail(*n, std::format("write [[{}]]", kind));
            }
            if (kind[0] == 'g') {
                Group g;
                r.keys(*c, {"id", "title"});
                r.str(*c, "id", &g.id);
                r.str(*c, "title", &g.title);
                if (r.ok() && (!plan::valid_id(g.id) || g.title.empty() || !groups.insert(g.id).second)) {
                    return r.fail(*c, "a group needs an 'id' of its own (a-z, 0-9, '-') and a 'title'");
                }
                b.groups.push_back(std::move(g));
                continue;
            }
            Item x;
            r.keys(*c, {"id", "title", "doc", "group", "command", "cwd", "open", "window", "alone"});
            r.str(*c, "id", &x.id);
            r.str(*c, "title", &x.title);
            r.str(*c, "doc", &x.doc);
            r.str(*c, "group", &x.group);
            r.strings(*c, "command", &x.command);
            r.str(*c, "cwd", &x.cwd);
            r.str(*c, "open", &x.open);
            r.boolean(*c, "window", &x.window);
            r.str(*c, "alone", &x.alone);
            if (!r.ok()) {
                return false;
            }
            if (!plan::valid_id(x.id) || x.title.empty() || !ids.insert(x.id).second) {
                return r.fail(*c, "an item needs an 'id' of its own (a-z, 0-9, '-') and a 'title'");
            }
            if (!groups.contains(x.group)) {
                return r.fail(*c, std::format("item '{}': unknown group '{}'", x.id, x.group));
            }
            if ((x.command.empty() || x.command[0].empty()) == x.open.empty()) {
                return r.fail(*c, std::format("item '{}' needs either 'command' or 'open'", x.id));
            }
            b.items.push_back(std::move(x));
        }
    }
    if (!r.ok()) {
        return false;
    }
    if (b.items.size() > kMaxItems) {
        *error = std::format("{}: more than {} items", path, kMaxItems);
        return false;
    }
    *out = std::move(b);
    return true;
}

std::vector<std::string> log_lines(std::string_view text, usize max, bool cut) {
    std::vector<std::string> out;
    if (cut) {
        const usize first = text.find('\n');
        text.remove_prefix(first == std::string_view::npos ? text.size() : first + 1);
    }
    while (!text.empty()) {
        const usize end = text.find('\n');
        out.push_back(clean(text.substr(0, end)));
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
    }
    if (out.size() > max) {
        out.erase(out.begin(), out.end() - static_cast<std::ptrdiff_t>(max));
    }
    return out;
}

} // namespace vf::launcher
