#include "wiki/wiki.h"

#include "blocks/toml_read.h"
#include "core/json.h"

#include <algorithm>
#include <cstdlib>
#include <format>
#include <set>

namespace vf::wiki {
namespace {

constexpr const char* kStatus[kStatusCount] = {"idea", "planned", "in_game"};
constexpr const char* kKind[kKindCount] = {"text", "number", "link", "grid"};

std::string quoted(std::string_view s) { // a JSON string is a TOML string
    std::string out;
    json_append_escaped(out, s);
    return out;
}

std::string quoted(const std::vector<std::string>& list) {
    std::string s = "[";
    for (usize i = 0; i < list.size(); ++i) {
        s += (i != 0 ? ", " : "") + quoted(list[i]);
    }
    return s + "]";
}

std::string key_name(const std::string& k) { // ids may have a dot
    return k.find('.') == std::string::npos ? k : quoted(k);
}

bool read_value(blocks::TomlReader& r, const toml::node& n, std::string* out) {
    if (const auto f = n.value_exact<f64>()) {
        *out = std::format("{}", *f);
        return true;
    }
    return r.value_text(n, out);
}

bool read_field(blocks::TomlReader& r, const toml::node& n, Section* s) {
    const toml::table* t = n.as_table();
    if (!t) {
        return r.fail(n, "a field is { id = \"health\", title = \"...\", kind = \"number\" }");
    }
    Field f;
    std::string kind = "text";
    r.keys(*t, {"id", "title", "kind", "to", "key", "optional", "back", "filter", "names"});
    r.str(*t, "id", &f.id);
    r.str(*t, "title", &f.title);
    r.str(*t, "kind", &kind);
    r.str(*t, "to", &f.to);
    r.str(*t, "key", &f.key);
    r.boolean(*t, "optional", &f.optional);
    r.str(*t, "back", &f.back);
    r.boolean(*t, "filter", &f.filter);
    if (const toml::node* names = t->get("names")) {
        const toml::table* list = names->as_table();
        for (const auto& [value, name] : list ? *list : toml::table()) {
            if (!read_value(r, name, &f.names[std::string(value.str())])) {
                return false;
            }
        }
        if (!list) {
            return r.fail(*names, "'names' is a table: value = \"how people read it\"");
        }
    }
    if (!parse_kind(kind, &f.kind)) {
        return r.fail(n, "'kind' is text, number or link");
    }
    s->fields.push_back(std::move(f));
    return r.ok();
}

bool read_group(blocks::TomlReader& r, const toml::node& n, Section* s) {
    const toml::table* t = n.as_table();
    if (!t) {
        return r.fail(n, "a group is { id = \"ores\", title = \"...\", match = [\"*_ore\"] }");
    }
    Group g;
    r.keys(*t, {"id", "title", "match"});
    r.str(*t, "id", &g.id);
    r.str(*t, "title", &g.title);
    r.strings(*t, "match", &g.match);
    s->groups.push_back(std::move(g));
    return r.ok();
}

bool read_section(blocks::TomlReader& r, const toml::table& t, Wiki* w) {
    Section s;
    r.keys(t, {"id", "title", "fields", "source", "more", "list", "title_from", "picture_from", "variants",
               "pictures", "groups", "inside"});
    r.str(t, "id", &s.id);
    r.str(t, "title", &s.title);
    r.strings(t, "source", &s.source);
    r.strings(t, "more", &s.more);
    r.str(t, "list", &s.list);
    r.str(t, "title_from", &s.title_from);
    r.str(t, "picture_from", &s.picture_from);
    r.str(t, "inside", &s.inside);
    r.boolean(t, "variants", &s.variants);
    r.strings(t, "pictures", &s.pictures);
    for (const auto& [key, read] : {std::pair("fields", &read_field), std::pair("groups", &read_group)}) {
        const toml::node* n = t.get(key);
        const toml::array* a = n ? n->as_array() : nullptr;
        if (n && !a) {
            return r.fail(*n, std::format("'{}' is a list of tables", key));
        }
        for (usize i = 0; a && i < a->size(); ++i) {
            if (!read(r, *a->get(i), &s)) {
                return false;
            }
        }
    }
    w->sections.push_back(std::move(s));
    return r.ok();
}

bool read_entry(blocks::TomlReader& r, const toml::table& t, Wiki* w) {
    Entry x;
    std::string status = "idea";
    r.keys(t, {"section", "id", "title", "status", "text", "fields", "links", "cards", "picture", "group",
               "parts", "changed"});
    r.str(t, "section", &x.section);
    r.str(t, "id", &x.id);
    r.str(t, "title", &x.title);
    r.str(t, "status", &status);
    r.str(t, "text", &x.text);
    r.strings(t, "links", &x.links);
    r.strings(t, "cards", &x.cards);
    r.str(t, "picture", &x.picture);
    r.str(t, "group", &x.group);
    r.strings(t, "parts", &x.parts);
    r.str(t, "changed", &x.changed);
    if (!parse_status(status, &x.status)) {
        return r.fail(*t.get("status"), "'status' is idea, planned or in_game");
    }
    if (const toml::node* n = t.get("fields")) {
        const toml::table* fields = n->as_table();
        if (!fields) {
            return r.fail(*n, "'fields' is a table");
        }
        for (const auto& [key, v] : *fields) {
            std::vector<std::string>& to = x.fields[std::string(key.str())];
            if (const toml::array* a = v.as_array()) {
                for (const toml::node& one : *a) {
                    if (!read_value(r, one, &to.emplace_back())) {
                        return false;
                    }
                }
            } else if (!read_value(r, v, &to.emplace_back())) {
                return false;
            }
        }
    }
    w->entries.push_back(std::move(x));
    return r.ok();
}

} // namespace

const char* status_name(Status s) {
    return kStatus[static_cast<usize>(s)];
}

bool parse_status(std::string_view s, Status* out) {
    for (usize i = 0; i < kStatusCount; ++i) {
        if (s == kStatus[i]) {
            *out = static_cast<Status>(i);
            return true;
        }
    }
    return false;
}

const char* kind_name(Kind k) {
    return kKind[static_cast<usize>(k)];
}

bool parse_kind(std::string_view s, Kind* out) {
    for (usize i = 0; i < kKindCount; ++i) {
        if (s == kKind[i]) {
            *out = static_cast<Kind>(i);
            return true;
        }
    }
    return false;
}

const Field* Section::find(std::string_view field) const {
    const auto it = std::find_if(fields.begin(), fields.end(), [&](const Field& f) { return f.id == field; });
    return it == fields.end() ? nullptr : &*it;
}

const Section* Wiki::find_section(std::string_view id) const {
    const auto it =
        std::find_if(sections.begin(), sections.end(), [&](const Section& s) { return s.id == id; });
    return it == sections.end() ? nullptr : &*it;
}

const Entry* Wiki::find(std::string_view section, std::string_view id) const {
    const auto it = std::find_if(entries.begin(), entries.end(),
                                 [&](const Entry& e) { return e.id == id && e.section == section; });
    return it == entries.end() ? nullptr : &*it;
}

bool valid_id(std::string_view id) {
    return !id.empty() && id.size() <= 64 && std::all_of(id.begin(), id.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
               c == '_' || c == '.';
    });
}

bool matches(std::string_view pattern, std::string_view id) {
    const usize star = pattern.find('*');
    if (star == std::string_view::npos) {
        return pattern == id;
    }
    const std::string_view end = pattern.substr(star + 1);
    return id.size() + 1 >= pattern.size() && id.starts_with(pattern.substr(0, star)) && id.ends_with(end);
}

namespace {
bool valid_pattern(std::string_view p) {
    std::string id(p);
    const usize star = id.find('*');
    if (star != std::string::npos) {
        id[star] = '_';
    }
    return valid_id(id);
}
} // namespace

bool validate(const Wiki& w, std::string* error) {
    if (w.entries.size() > kMaxEntries || w.sections.size() > kMaxSections) {
        *error = std::format("at most {} sections and {} entries", kMaxSections, kMaxEntries);
        return false;
    }
    constexpr const char* kId = "an id is 1..64 of a-z, 0-9, '-', '_', '.', and used once";
    std::set<std::string_view> ids;
    for (const Section& s : w.sections) {
        if (!valid_id(s.id) || !ids.insert(s.id).second) {
            *error = std::format("section '{}': {}", s.id, kId);
            return false;
        }
        if (s.title.empty() || s.title.size() > kMaxTitle || s.fields.size() > kMaxFields) {
            *error = std::format("section '{}': needs a title of up to {} bytes, at most {} fields", s.id,
                                 kMaxTitle, kMaxFields);
            return false;
        }
        for (const std::vector<std::string>* list : {&s.source, &s.more}) {
            for (const std::string& p : *list) {
                const usize star = p.find('*');
                if (!p.ends_with(".toml") ||
                    (star != std::string::npos && (p.find('*', star + 1) != std::string::npos ||
                                                   p.find_first_of("/\\", star) != std::string::npos))) {
                    *error =
                        std::format("section '{}': '{}' is not <folder>/<name>.toml with at most one '*' "
                                    "in the name",
                                    s.id, p);
                    return false;
                }
            }
        }
        std::set<std::string_view> fields;
        for (const Field& f : s.fields) {
            if (!valid_id(f.id) || !fields.insert(f.id).second || f.title.empty() ||
                f.title.size() > kMaxTitle) {
                *error = std::format("section '{}', field '{}': needs a title; {}", s.id, f.id, kId);
                return false;
            }
            if ((f.kind == Kind::Link) != !f.to.empty() || (!f.to.empty() && !w.find_section(f.to))) {
                *error = std::format("section '{}', field '{}': only a link has 'to', the id of a section",
                                     s.id, f.id);
                return false;
            }
        }
        std::set<std::string_view> groups;
        for (const Group& g : s.groups) {
            if (!valid_id(g.id) || !groups.insert(g.id).second || g.title.empty() ||
                g.title.size() > kMaxTitle || s.groups.size() > kMaxFields ||
                !std::all_of(g.match.begin(), g.match.end(), valid_pattern)) {
                *error = std::format("section '{}', group '{}': needs a title; 'match' holds ids with at "
                                     "most one '*'; {}",
                                     s.id, g.id, kId);
                return false;
            }
        }
        const auto is_link = [&](const std::string& id) {
            const Field* f = s.find(id);
            return f && f->kind == Kind::Link;
        };
        if ((!s.title_from.empty() && !is_link(s.title_from) && !w.find_section(s.title_from)) ||
            (!s.picture_from.empty() && !is_link(s.picture_from)) ||
            (!s.inside.empty() && !is_link(s.inside))) {
            *error =
                std::format("section '{}': 'title_from' is a link field or a section, 'picture_from' and "
                            "'inside' a link field",
                            s.id);
            return false;
        }
    }
    std::set<std::pair<std::string_view, std::string_view>> keys;
    for (const Entry& e : w.entries) {
        const Section* s = w.find_section(e.section);
        if (!s) {
            *error = std::format("entry '{}': there is no section '{}'", e.id, e.section);
            return false;
        }
        if (!valid_id(e.id) || !keys.emplace(e.section, e.id).second) {
            *error = std::format("entry '{}/{}': {} in its section", e.section, e.id, kId);
            return false;
        }
        if (e.title.size() > kMaxTitle || e.text.size() > kMaxText || e.links.size() > kMaxValues ||
            e.cards.size() > kMaxValues || (e.title.empty() && s->source.empty())) {
            *error = std::format("entry '{}/{}': needs a title of up to {} bytes, at most {} bytes of text",
                                 e.section, e.id, kMaxTitle, kMaxText);
            return false;
        }
        if ((!e.group.empty() && std::none_of(s->groups.begin(), s->groups.end(),
                                              [&](const Group& g) { return g.id == e.group; })) ||
            e.parts.size() > kMaxValues || !std::all_of(e.parts.begin(), e.parts.end(), valid_pattern)) {
            *error = std::format("entry '{}/{}': 'group' is a group of the section, 'parts' ids with at most "
                                 "one '*'",
                                 e.section, e.id);
            return false;
        }
        for (const auto& [id, values] : e.fields) {
            const Field* f = s->find(id);
            if (!f) {
                *error =
                    std::format("entry '{}/{}': section '{}' has no field '{}'", e.section, e.id, s->id, id);
                return false;
            }
            if (values.empty() || values.size() > kMaxValues) {
                *error =
                    std::format("entry '{}/{}', field '{}': 1..{} values", e.section, e.id, id, kMaxValues);
                return false;
            }
            for (const std::string& v : values) {
                bool ok = !v.empty() && v.size() <= kMaxValue;
                if (f->kind == Kind::Number && ok) {
                    char* end = nullptr;
                    (void)std::strtod(v.c_str(), &end);
                    ok = end == v.c_str() + v.size();
                }
                if (!ok || (f->kind == Kind::Link && !valid_id(v))) {
                    *error = std::format("entry '{}/{}', field '{}': '{}' is not {}", e.section, e.id, id, v,
                                         f->kind == Kind::Number ? "a number"
                                         : f->kind == Kind::Link ? "the id of an entry"
                                                                 : "a text of 1..2000 bytes");
                    return false;
                }
            }
        }
        for (const std::string& l : e.links) {
            const usize slash = l.find('/');
            if (slash == std::string::npos || !w.find_section(std::string_view(l).substr(0, slash)) ||
                !valid_id(std::string_view(l).substr(slash + 1))) {
                *error =
                    std::format("entry '{}/{}': the link '{}' is not \"section/id\"", e.section, e.id, l);
                return false;
            }
        }
    }
    return true;
}

bool parse_wiki(std::string_view text, std::string_view path, Wiki* out, std::string* error) {
    const toml::parse_result parsed = toml::parse(text, path);
    if (!parsed) {
        *error = std::format("{}:{}: TOML syntax error: {}", path, parsed.error().source().begin.line,
                             parsed.error().description());
        return false;
    }
    const toml::table& t = parsed.table();
    blocks::TomlReader r(path, error);
    i32 format = 1;
    Wiki w;
    r.keys(t, {"format", "title", "plan", "section", "entry"});
    r.integer(t, "format", 1, 1, &format);
    r.str(t, "title", &w.title);
    r.str(t, "plan", &w.plan);
    for (const char* kind : {"section", "entry"}) {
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
            if (!(kind[0] == 's' ? read_section(r, *c, &w) : read_entry(r, *c, &w))) {
                return false;
            }
        }
    }
    if (!r.ok()) {
        return false;
    }
    if (!validate(w, error)) {
        *error = std::format("{}: {}", path, *error);
        return false;
    }
    *out = std::move(w);
    return true;
}

std::string wiki_to_toml(const Wiki& w) {
    std::string s = "# Encyclopedia of the project: open with `vfhost --editor <this file>` or wiki.open\n"
                    "format = 1\n";
    s += "title = " + quoted(w.title) + "\n";
    const auto line = [&](const char* key, const std::string& v) {
        if (!v.empty()) {
            s += std::format("{} = {}\n", key, quoted(v));
        }
    };
    const auto lines = [&](const char* key, const std::vector<std::string>& v) {
        if (!v.empty()) {
            s += std::format("{} = {}\n", key, quoted(v));
        }
    };
    line("plan", w.plan);
    for (const Section& x : w.sections) {
        s += "\n[[section]]\nid = " + quoted(x.id) + "\ntitle = " + quoted(x.title) + "\n";
        lines("source", x.source);
        lines("more", x.more);
        line("list", x.list);
        line("title_from", x.title_from);
        line("picture_from", x.picture_from);
        line("inside", x.inside);
        if (x.variants) {
            s += "variants = true\n";
        }
        lines("pictures", x.pictures);
        if (!x.groups.empty()) {
            s += "groups = [\n";
            for (const Group& g : x.groups) {
                s += std::format("    {{ id = {}, title = {}{} }},\n", quoted(g.id), quoted(g.title),
                                 g.match.empty() ? std::string() : ", match = " + quoted(g.match));
            }
            s += "]\n";
        }
        if (!x.fields.empty()) {
            s += "fields = [\n";
            for (const Field& f : x.fields) {
                s += std::format("    {{ id = {}, title = {}", quoted(f.id), quoted(f.title));
                if (f.kind != Kind::Text) {
                    s += std::format(", kind = \"{}\"", kind_name(f.kind));
                }
                if (!f.to.empty()) {
                    s += ", to = " + quoted(f.to);
                }
                if (!f.key.empty()) {
                    s += ", key = " + quoted(f.key);
                }
                s += f.optional ? ", optional = true" : "";
                s += f.back.empty() ? std::string() : ", back = " + quoted(f.back);
                s += f.filter ? ", filter = true" : "";
                if (!f.names.empty()) {
                    std::string names;
                    for (const auto& [value, name] : f.names) {
                        names += (names.empty() ? "" : ", ") + quoted(value) + " = " + quoted(name);
                    }
                    s += ", names = { " + names + " }";
                }
                s += " },\n";
            }
            s += "]\n";
        }
    }
    for (const Entry& e : w.entries) {
        s += "\n[[entry]]\nsection = " + quoted(e.section) + "\nid = " + quoted(e.id) + "\n";
        line("title", e.title);
        s += std::format("status = \"{}\"\n", status_name(e.status));
        if (!e.fields.empty()) {
            s += "fields = { ";
            bool first = true;
            for (const auto& [key, values] : e.fields) {
                s += std::format("{}{} = {}", first ? "" : ", ", key_name(key),
                                 values.size() == 1 ? quoted(values[0]) : quoted(values));
                first = false;
            }
            s += " }\n";
        }
        lines("links", e.links);
        lines("cards", e.cards);
        line("picture", e.picture);
        line("group", e.group);
        lines("parts", e.parts);
        line("changed", e.changed);
        line("text", e.text);
    }
    return s;
}

namespace {
// Calls f(list, value, is_key) for every list that may refer to an entry of `section`.
template <class F> void each_reference(Wiki* w, const std::string& section, F f) {
    for (Entry& e : w->entries) {
        const Section* s = w->find_section(e.section);
        for (const Field& x : s->fields) {
            const auto it = e.fields.find(x.id);
            if (x.kind == Kind::Link && x.to == section && it != e.fields.end()) {
                f(it->second, false);
                if (it->second.empty()) {
                    e.fields.erase(it);
                }
            }
        }
        f(e.links, true);
    }
}
} // namespace

void rename_entry(Wiki* w, const std::string& section, const std::string& id, const std::string& to) {
    if (Entry* e = w->find(section, id)) {
        e->id = to;
    }
    each_reference(w, section, [&](std::vector<std::string>& list, bool full) {
        const std::string prefix = full ? section + "/" : std::string();
        std::replace(list.begin(), list.end(), prefix + id, prefix + to);
    });
}

void remove_entry(Wiki* w, const std::string& section, const std::string& id) {
    std::erase_if(w->entries, [&](const Entry& e) { return e.section == section && e.id == id; });
    each_reference(w, section, [&](std::vector<std::string>& list, bool full) {
        std::erase(list, full ? section + "/" + id : id);
    });
}

} // namespace vf::wiki
