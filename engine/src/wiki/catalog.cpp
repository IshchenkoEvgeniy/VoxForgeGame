// The content of the game as entries of the encyclopedia, and both together: rows, links, problems.
#include "wiki/wiki.h"

#include <algorithm>
#include <format>
#include <set>
#include <toml++/toml.hpp>

namespace vf::wiki {
namespace {

constexpr usize kMaxDataValues = 64; // of one key

void flatten(const toml::node& n, const std::string& key, Values* out) {
    if (const toml::table* t = n.as_table()) {
        for (const auto& [k, v] : *t) {
            flatten(v, key.empty() ? std::string(k.str()) : key + "." + std::string(k.str()), out);
        }
        return;
    }
    if (const toml::array* a = n.as_array()) {
        for (const toml::node& v : *a) {
            flatten(v, key, out);
        }
        return;
    }
    std::string text;
    if (const auto s = n.value_exact<std::string>()) {
        text = *s;
    } else if (const auto i = n.value_exact<i64>()) {
        text = std::format("{}", *i);
    } else if (const auto f = n.value_exact<f64>()) {
        text = std::format("{}", *f);
    } else if (const auto b = n.value_exact<bool>()) {
        text = *b ? "true" : "false";
    }
    std::vector<std::string>& to = (*out)[key];
    if (!text.empty() && to.size() < kMaxDataValues) {
        to.push_back(std::move(text));
    }
}

std::string_view without_number(std::string_view id) { // den_12 -> den
    const usize end = id.find_last_not_of("0123456789");
    return end != std::string_view::npos && end > 0 && end + 1 < id.size() && id[end] == '_'
               ? id.substr(0, end)
               : id;
}

} // namespace

const std::vector<std::string>* DataEntry::get(std::string_view key) const {
    const auto it = values.find(key);
    return it == values.end() || it->second.empty() ? nullptr : &it->second;
}

std::vector<std::string> DataEntry::get_all(std::string_view keys) const {
    std::vector<std::string> out;
    while (!keys.empty()) {
        const usize space = std::min(keys.find(' '), keys.size());
        if (const std::vector<std::string>* v = get(keys.substr(0, space))) {
            out.insert(out.end(), v->begin(), v->end());
        }
        keys.remove_prefix(std::min(space + 1, keys.size()));
    }
    return out;
}

void read_data(const Section& s, std::string_view text, const std::string& file, bool more, Data* out) {
    const toml::parse_result parsed = toml::parse(text, file);
    if (!parsed) {
        out->errors.push_back(std::format("{}:{}: TOML syntax error: {}", file,
                                          parsed.error().source().begin.line, parsed.error().description()));
        return;
    }
    std::vector<DataEntry>& list = out->sections[s.id];
    std::map<std::string, usize, std::less<>> index;
    for (usize i = 0; i < list.size(); ++i) {
        index.emplace(list[i].id, i);
    }
    const auto add = [&](std::string_view name, const toml::table& t) {
        const std::string id(s.variants ? without_number(name) : name);
        const auto it = index.find(id);
        if (it != index.end()) {
            if (more) {
                Values v;
                flatten(t, {}, &v);
                list[it->second].values.merge(v); // what the entry has itself stays
            } else {
                ++list[it->second].variants;
            }
            return;
        }
        if (more) {
            return;
        }
        if (!valid_id(id) || list.size() >= kMaxEntries) {
            out->errors.push_back(
                std::format("{}:{}: '{}' cannot be an entry", file, t.source().begin.line, id));
            return;
        }
        DataEntry e;
        e.id = id;
        e.file = file;
        e.line = t.source().begin.line;
        flatten(t, {}, &e.values);
        index.emplace(id, list.size());
        list.push_back(std::move(e));
    };
    if (!s.list.empty() && !more) {
        const toml::node_view<const toml::node> n = parsed.table().at_path(s.list);
        const toml::array* a = n.as_array();
        for (usize i = 0; a && i < a->size(); ++i) {
            const toml::table* t = a->get(i)->as_table();
            const auto name = t ? (*t)["name"].value<std::string>() : std::nullopt;
            if (name) {
                add(*name, *t);
            }
        }
        if (!a) {
            out->errors.push_back(std::format("{}: there is no list '{}'", file, s.list));
        }
        return;
    }
    for (const auto& [key, v] : parsed.table()) {
        if (const toml::table* t = v.as_table()) {
            add(key.str(), *t);
        }
    }
}

std::string_view value_id(std::string_view v) {
    v = v.substr(0, v.find('['));
    const usize colon = v.rfind(':');
    return colon == std::string_view::npos ? v : v.substr(colon + 1);
}

std::string link_key(const Wiki& w, std::string_view section, std::string_view value) {
    const Section* s = w.find_section(section);
    const std::string_view id = value_id(value);
    return std::string(section) + "/" + std::string(s && s->variants ? without_number(id) : id);
}

std::string lower(std::string_view s) {
    std::string out(s);
    for (usize i = 0; i < out.size(); ++i) {
        const u8 c = static_cast<u8>(out[i]);
        if (c >= 'A' && c <= 'Z') {
            out[i] = static_cast<char>(c + 32);
        } else if (c == 0xD0 && i + 1 < out.size()) { // А..Я, Ё are D0 90..AF, D0 81
            const u8 d = static_cast<u8>(out[i + 1]);
            if (d >= 0x90 && d <= 0x9F) {
                out[i + 1] = static_cast<char>(d + 0x20);
            } else if (d >= 0xA0 && d <= 0xAF) {
                out[i] = static_cast<char>(0xD1);
                out[i + 1] = static_cast<char>(d - 0x20);
            } else if (d == 0x81) {
                out[i] = static_cast<char>(0xD1);
                out[i + 1] = static_cast<char>(0x91);
            }
            ++i;
        }
    }
    return out;
}

std::string_view Row::text() const {
    if (entry && !entry->text.empty()) {
        return entry->text;
    }
    const std::vector<std::string>* about = data ? data->get("about") : nullptr;
    return about ? std::string_view(about->front()) : std::string_view();
}

std::vector<std::string> Row::values(const Field& f, bool* from_data) const {
    std::vector<std::string> v = data ? data->get_all(f.data_key()) : std::vector<std::string>();
    if (from_data) {
        *from_data = !v.empty();
    }
    if (v.empty() && entry) {
        const auto it = entry->fields.find(f.id);
        return it == entry->fields.end() ? v : it->second;
    }
    return v;
}

const Row* Index::find(std::string_view key) const {
    const auto it = by_key.find(key);
    return it == by_key.end() ? nullptr : &rows[it->second];
}

const Row* Index::follow(const Wiki& w, const Field& f, std::string_view value) const {
    const std::string key = link_key(w, f.to, value);
    const Row* r = find(key);
    for (usize i = 0; !r && i < aliases.size(); ++i) {
        r = matches(aliases[i].first, key) ? &rows[aliases[i].second] : nullptr;
    }
    return r;
}

namespace {
// Which rows are parts of others, and the group of each.
void arrange(Index* x) {
    for (u32 i = 0; i < x->rows.size(); ++i) {
        const Entry* e = x->rows[i].entry;
        for (usize k = 0; e && k < e->parts.size(); ++k) {
            x->aliases.emplace_back(e->section + "/" + e->parts[k], i);
        }
    }
    for (u32 i = 0; i < x->rows.size(); ++i) {
        Row& r = x->rows[i];
        const std::string key = r.key();
        for (usize k = 0; r.whole < 0 && !(r.entry && !r.entry->parts.empty()) && k < x->aliases.size();
             ++k) {
            if (matches(x->aliases[k].first, key)) {
                Row& whole = x->rows[x->aliases[k].second];
                r.whole = static_cast<i32>(x->aliases[k].second);
                whole.parts.push_back(i);
                whole.status = r.data ? Status::InGame : whole.status;
            }
        }
        const std::vector<Group>& groups = r.section->groups;
        for (usize g = 0; r.group < 0 && g < groups.size(); ++g) {
            const bool chosen = r.entry && !r.entry->group.empty();
            const bool in = chosen ? groups[g].id == r.entry->group
                                   : std::any_of(groups[g].match.begin(), groups[g].match.end(),
                                                 [&](const std::string& p) { return matches(p, r.id); });
            r.group = in ? static_cast<i32>(g) : -1;
        }
    }
    for (Row& r : x->rows) {
        r.group = x->whole(r).group;
    }
}
} // namespace

Index build_index(const Wiki& w, const Data& d) {
    Index x;
    std::map<std::pair<std::string_view, std::string_view>, const Entry*> written;
    for (const Entry& e : w.entries) {
        written.emplace(std::pair<std::string_view, std::string_view>(e.section, e.id), &e);
    }
    for (const Section& s : w.sections) {
        const auto add = [&](Row r) {
            r.section = &s;
            const std::vector<std::string>* name = r.data ? r.data->get("name") : nullptr;
            r.title = r.entry && !r.entry->title.empty() ? r.entry->title
                      : name && s.list.empty()           ? name->front() // in a list the name is the id
                                                         : std::string();
            r.status = r.data ? Status::InGame : r.entry->status;
            x.by_key.emplace(r.key(), static_cast<u32>(x.rows.size()));
            x.rows.push_back(std::move(r));
        };
        const auto it = d.sections.find(s.id);
        if (it != d.sections.end()) {
            for (const DataEntry& e : it->second) {
                const auto note = written.find({s.id, e.id});
                Row r;
                r.data = &e;
                r.entry = note == written.end() ? nullptr : note->second;
                r.id = e.id;
                add(std::move(r));
            }
        }
        for (const Entry& e : w.entries) {
            if (e.section == s.id && !x.by_key.contains(s.id + "/" + e.id)) {
                Row r;
                r.entry = &e;
                r.id = e.id;
                add(std::move(r));
            }
        }
    }
    arrange(&x);
    for (u32 i = 0; i < x.rows.size(); ++i) {
        const Row& r = x.rows[i];
        std::set<u32> once;
        const auto link = [&](const Row* to, const std::string& key, const Field* f) {
            const u32 at = to ? static_cast<u32>(to - x.rows.data()) : 0;
            if (to && once.insert(at).second) {
                x.links.push_back({i, at, f});
            } else if (!to) {
                x.broken.push_back({r.key(), std::format("{}: there is no entry '{}'",
                                                         f ? f->id : std::string("links"), key)});
            }
        };
        for (const Field& f : r.section->fields) {
            const std::vector<std::string> v =
                f.kind == Kind::Link ? r.values(f) : std::vector<std::string>();
            std::set<std::string> told;
            once.clear();
            for (const std::string& one : v) {
                const std::string key = link_key(w, f.to, one);
                if (told.insert(key).second) {
                    link(x.follow(w, f, one), key, &f);
                }
            }
        }
        once.clear();
        for (usize k = 0; r.entry && k < r.entry->links.size(); ++k) {
            link(x.find(r.entry->links[k]), r.entry->links[k], nullptr);
        }
    }
    // Titles from another section: of what a field refers to, or of the same id.
    std::vector<std::string> titles(x.rows.size());
    for (u32 i = 0; i < x.rows.size(); ++i) {
        const Row& r = x.rows[i];
        if (r.title.empty() && !r.section->title_from.empty()) {
            if (const Row* same = x.find(r.section->title_from + "/" + std::string(r.id))) {
                titles[i] = same->title;
            }
        }
    }
    for (const Link& l : x.links) {
        const Row& r = x.rows[l.from];
        if (l.field && l.field->id == r.section->title_from && r.title.empty() && titles[l.from].empty()) {
            titles[l.from] = x.rows[l.to].title;
        }
    }
    for (u32 i = 0; i < x.rows.size(); ++i) {
        Row& r = x.rows[i];
        if (r.title.empty()) {
            r.title = titles[i].empty() ? std::string(r.id) : titles[i];
        }
    }
    return x;
}

std::vector<Problem> check(const Wiki& w, const Data& d, const Index& x) {
    std::vector<Problem> out;
    for (const std::string& e : d.errors) {
        out.push_back({{}, e, {}});
    }
    out.insert(out.end(), x.broken.begin(), x.broken.end());
    for (const Row& r : x.rows) {
        if (r.data) {
            for (const Field& f : r.section->fields) { // the content wins: the other value is never seen
                if (r.entry && r.entry->fields.contains(f.id) && !r.data->get_all(f.data_key()).empty()) {
                    out.push_back({r.key(), std::format("{}: is in {} already", f.id, r.data->file)});
                }
            }
            continue;
        }
        if (!r.parts.empty()) { // it is what its parts are
            continue;
        }
        if (r.status == Status::InGame && !r.section->source.empty()) {
            out.push_back({r.key(), "says it is in the game, but the content has no such id", {}});
        }
        if (r.text().empty()) {
            out.push_back({r.key(), "has no text", {}});
        }
        if (r.status != Status::Idea) { // an idea may be as rough as it likes
            std::string empty, titles;
            for (const Field& f : r.section->fields) {
                if (!f.optional && r.values(f).empty()) {
                    empty += (empty.empty() ? "" : ", ") + f.id;
                    titles += (titles.empty() ? "" : ", ") + f.title;
                }
            }
            if (!empty.empty() && r.section->source.empty()) {
                out.push_back({r.key(), "empty fields: " + empty, titles});
            }
        }
    }
    (void)w;
    return out;
}

} // namespace vf::wiki
