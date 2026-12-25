// The encyclopedia of the project: wiki.* (ADR-090). docs/architecture/11-voxel-editor.md, "Энциклопедия".
#include "app/engine.h"
#include "app/wiki_doc.h"
#include "command/commands.h"
#include "command/params.h"
#include "platform/platform.h"

#include <algorithm>
#include <format>
#include <yyjson.h>

namespace vf {
namespace {

using namespace wiki;
using params::check_keys;

bool get_open(VfEngine& e, std::string* error) {
    if (!e.wiki.open) {
        *error = "no encyclopedia is open: call wiki.open or wiki.new first";
        return false;
    }
    if (!refresh_wiki(e.wiki, error)) {
        *error = std::format("the file of the encyclopedia was changed and is broken, correct it first: {}",
                             *error);
        return false;
    }
    return true;
}

std::string text_of(yyjson_val* v) {
    return {yyjson_get_str(v), yyjson_get_len(v)};
}

// An array of strings; false with an error for anything else. Absent: `*has` = false.
bool get_strings(yyjson_val* p, const char* key, bool* has, std::vector<std::string>* out,
                 std::string* error) {
    yyjson_val* v = params::get(p, key);
    *has = v != nullptr;
    out->clear();
    bool ok = !v || yyjson_is_arr(v);
    usize i, n;
    yyjson_val* x;
    if (ok && v) {
        yyjson_arr_foreach(v, i, n, x) {
            ok = ok && yyjson_is_str(x);
            out->emplace_back(ok ? text_of(x) : std::string());
        }
    }
    if (!ok) {
        *error = std::format("'{}' must be an array of strings", key);
    }
    return ok;
}

void write_strings(JsonWriter& out, const std::vector<std::string>& list) {
    out.begin_array();
    for (const std::string& s : list) {
        out.string(s);
    }
    out.end_array();
}

void write_brief(const Row& r, JsonWriter& out) {
    out.key("entry");
    out.string(r.key());
    out.key("title");
    out.string(r.title);
    out.key("status");
    out.string(status_name(r.status));
    if (r.group >= 0) {
        out.key("group");
        out.string(r.section->groups[static_cast<usize>(r.group)].id);
    }
}

void write_part_of(const Index& x, const Row& r, JsonWriter& out) {
    if (r.whole >= 0) {
        out.key("part_of");
        out.string(x.whole(r).key());
    }
}

void write_row(const WikiRuntime& w, const Row& r, JsonWriter& out) {
    const Index& x = w.index;
    out.begin_object();
    write_brief(r, out);
    write_part_of(x, r, out);
    if (!r.parts.empty()) {
        out.key("parts");
        out.begin_array();
        for (const u32 i : r.parts) {
            out.string(x.rows[i].key());
        }
        out.end_array();
    }
    if (r.data) { // where the game has it
        out.key("content");
        out.string(std::format("{}:{}", r.data->file, r.data->line));
        if (r.data->variants > 1) {
            out.key("variants");
            out.u64(r.data->variants);
        }
    }
    out.key("text");
    out.string(r.text());
    out.key("fields");
    out.begin_object();
    for (const Field& f : r.section->fields) {
        if (const std::vector<std::string> v = r.values(f); !v.empty()) {
            out.key(f.id);
            if (v.size() == 1) {
                out.string(v.front());
            } else {
                write_strings(out, v);
            }
        }
    }
    out.end_object();
    const u32 self = static_cast<u32>(&r - x.rows.data());
    out.key("links");
    write_strings(out, r.entry ? r.entry->links : std::vector<std::string>());
    out.key("linked_from");
    out.begin_array();
    for (const Link& l : x.links) {
        if (l.to == self) {
            out.begin_object();
            out.key("entry");
            out.string(x.rows[l.from].key());
            out.key("title");
            out.string(x.rows[l.from].title);
            out.key("field");
            out.string(l.field ? l.field->id : "links");
            out.end_object();
        }
    }
    out.end_array();
    if (r.entry && !r.entry->cards.empty()) {
        out.key("cards");
        out.begin_array();
        for (const std::string& id : r.entry->cards) {
            const plan::Card* c = w.plan.find(id);
            out.begin_object();
            out.key("id");
            out.string(id);
            if (c) {
                out.key("title");
                out.string(c->title);
                out.key("status");
                out.string(plan::status_name(c->status));
            }
            out.end_object();
        }
        out.end_array();
    }
    if (r.entry && !r.entry->picture.empty()) {
        out.key("picture");
        out.string(r.entry->picture);
    }
    if (r.entry && !r.entry->changed.empty()) {
        out.key("changed");
        out.string(r.entry->changed);
    }
    out.end_object();
}

void write_count(const Index& x, const Section* s, JsonWriter& out) {
    u64 n[kStatusCount] = {}, all = 0;
    for (const Row& r : x.rows) {
        if (!s || r.section == s) {
            ++n[static_cast<usize>(r.status)];
            ++all;
        }
    }
    out.key("count");
    out.u64(all);
    for (usize i = 0; i < kStatusCount; ++i) {
        out.key(status_name(static_cast<Status>(i)));
        out.u64(n[i]);
    }
}

void write_problems(const std::vector<Problem>& list, usize limit, JsonWriter& out) {
    out.begin_array();
    for (usize i = 0; i < list.size() && i < limit; ++i) {
        out.begin_object();
        if (!list[i].entry.empty()) {
            out.key("entry");
            out.string(list[i].entry);
        }
        out.key("text");
        out.string(list[i].text);
        out.end_object();
    }
    out.end_array();
}

VfResult done(VfEngine& e, JsonWriter& out, const std::vector<std::string>* created = nullptr,
              const std::vector<std::string>* touched = nullptr) {
    out.begin_object();
    out.key("path");
    out.string(e.wiki.path);
    out.key("title");
    out.string(e.wiki.wiki.title);
    write_count(e.wiki.index, nullptr, out);
    if (created) {
        out.key("created");
        write_strings(out, *created);
    }
    if (touched) { // a link to what is not written yet is allowed, but told about
        std::vector<Problem> broken;
        for (const Problem& p : e.wiki.index.broken) {
            if (std::find(touched->begin(), touched->end(), p.entry) != touched->end()) {
                broken.push_back(p);
            }
        }
        if (!broken.empty()) {
            out.key("broken_links");
            write_problems(broken, 100, out);
        }
    }
    out.end_object();
    return VF_OK;
}

VfResult wiki_new(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view path, title, plan;
    if (!check_keys(p, {"path", "title", "plan"}, error) || !params::get_str(p, "path", &path, error, true) ||
        !params::get_str(p, "title", &title, error, false) ||
        !params::get_str(p, "plan", &plan, error, false))
        return VF_ERR_INVALID_ARG;
    const std::string file(path);
    if (!file.ends_with(kWikiExt)) {
        *error = std::format("'path' must end with {}", kWikiExt);
        return VF_ERR_INVALID_ARG;
    }
    if (platform::file_exists(file)) {
        *error = std::format("{} exists: use wiki.open", file);
        return VF_ERR_ALREADY_EXISTS;
    }
    Wiki w;
    w.title = title;
    w.plan = plan;
    if (!platform::file_write_atomic(file, wiki_to_toml(w), error))
        return VF_ERR_UNKNOWN;
    return open_wiki(e.wiki, file, error) ? done(e, out) : VF_ERR_VALIDATION;
}

VfResult wiki_open(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view path;
    if (!check_keys(p, {"path"}, error) || !params::get_str(p, "path", &path, error, true))
        return VF_ERR_INVALID_ARG;
    return open_wiki(e.wiki, path, error) ? done(e, out) : VF_ERR_VALIDATION;
}

VfResult wiki_info(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error))
        return VF_ERR_INVALID_ARG;
    if (!get_open(e, error))
        return VF_ERR_VALIDATION;
    const WikiRuntime& w = e.wiki;
    out.begin_object();
    out.key("path");
    out.string(w.path);
    out.key("title");
    out.string(w.wiki.title);
    out.key("plan");
    out.string(w.wiki.plan);
    write_count(w.index, nullptr, out);
    out.key("problems");
    out.u64(wiki_problems(w).size());
    out.key("sections");
    out.begin_array();
    for (const Section& s : w.wiki.sections) {
        out.begin_object();
        out.key("id");
        out.string(s.id);
        out.key("title");
        out.string(s.title);
        write_count(w.index, &s, out);
        out.key("fields");
        out.begin_array();
        for (const Field& f : s.fields) {
            out.begin_object();
            out.key("id");
            out.string(f.id);
            out.key("title");
            out.string(f.title);
            out.key("kind");
            out.string(kind_name(f.kind));
            if (!f.to.empty()) {
                out.key("to");
                out.string(f.to);
            }
            if (!f.key.empty()) {
                out.key("key");
                out.string(f.key);
            }
            if (f.optional) {
                out.key("optional");
                out.boolean(true);
            }
            if (!f.back.empty()) {
                out.key("back");
                out.string(f.back);
            }
            if (f.filter) {
                out.key("filter");
                out.boolean(true);
            }
            if (!f.names.empty()) {
                out.key("names");
                out.begin_object();
                for (const auto& [value, name] : f.names) {
                    out.key(value);
                    out.string(name);
                }
                out.end_object();
            }
            out.end_object();
        }
        out.end_array();
        if (!s.groups.empty()) {
            std::vector<u64> n(s.groups.size());
            for (const Row& r : w.index.rows) {
                if (r.section == &s && r.group >= 0 && r.whole < 0) {
                    ++n[static_cast<usize>(r.group)];
                }
            }
            out.key("groups");
            out.begin_array();
            for (usize i = 0; i < s.groups.size(); ++i) {
                out.begin_object();
                out.key("id");
                out.string(s.groups[i].id);
                out.key("title");
                out.string(s.groups[i].title);
                out.key("match");
                write_strings(out, s.groups[i].match);
                out.key("count");
                out.u64(n[i]);
                out.end_object();
            }
            out.end_array();
        }
        if (!s.inside.empty()) {
            out.key("inside");
            out.string(s.inside);
        }
        for (const auto& [key, list] : {std::pair("source", &s.source), std::pair("more", &s.more),
                                        std::pair("pictures", &s.pictures)}) {
            if (!list->empty()) {
                out.key(key);
                write_strings(out, *list);
            }
        }
        out.end_object();
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

VfResult wiki_find(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view section, text, status, group;
    u64 limit = 0, offset = 0;
    Status only = Status::Idea;
    if (!check_keys(p, {"section", "group", "text", "status", "limit", "offset"}, error) ||
        !params::get_str(p, "section", &section, error, false) ||
        !params::get_str(p, "group", &group, error, false) ||
        !params::get_str(p, "text", &text, error, false) ||
        !params::get_str(p, "status", &status, error, false) ||
        !params::get_u64(p, "limit", 50, 1, 1000, &limit, error) ||
        !params::get_u64(p, "offset", 0, 0, kMaxEntries * kMaxSections, &offset, error))
        return VF_ERR_INVALID_ARG;
    if (!status.empty() && !parse_status(status, &only)) {
        *error = "'status' is idea, planned or in_game";
        return VF_ERR_INVALID_ARG;
    }
    if (!get_open(e, error))
        return VF_ERR_VALIDATION;
    if (!section.empty() && !e.wiki.wiki.find_section(section)) {
        *error = std::format("there is no section '{}' (wiki.info lists them)", section);
        return VF_ERR_NOT_FOUND;
    }
    const std::string wanted = lower(text);
    u64 found = 0;
    out.begin_object();
    out.key("entries");
    out.begin_array();
    for (const Row& r : e.wiki.index.rows) {
        if ((!section.empty() && r.section->id != section) || (!status.empty() && r.status != only) ||
            (!group.empty() && (r.group < 0 || r.section->groups[static_cast<usize>(r.group)].id != group)) ||
            (!wanted.empty() && lower(r.title).find(wanted) == std::string::npos &&
             lower(r.id).find(wanted) == std::string::npos &&
             lower(r.text()).find(wanted) == std::string::npos)) {
            continue;
        }
        if (found >= offset && found < offset + limit) {
            out.begin_object();
            write_brief(r, out);
            write_part_of(e.wiki.index, r, out);
            out.end_object();
        }
        ++found;
    }
    out.end_array();
    out.key("found");
    out.u64(found);
    out.end_object();
    return VF_OK;
}

VfResult wiki_get(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    bool has = false;
    std::vector<std::string> keys;
    if (!check_keys(p, {"entries"}, error) || !get_strings(p, "entries", &has, &keys, error))
        return VF_ERR_INVALID_ARG;
    if (!get_open(e, error))
        return VF_ERR_VALIDATION;
    for (const std::string& k : keys) {
        if (!e.wiki.index.find(k)) {
            *error = std::format("there is no entry '{}' (\"section/id\", wiki.find lists them)", k);
            return VF_ERR_NOT_FOUND;
        }
    }
    out.begin_object();
    out.key("entries");
    out.begin_array();
    for (const std::string& k : keys) {
        write_row(e.wiki, *e.wiki.index.find(k), out);
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

bool edit_list(yyjson_val* v, const char* name, std::vector<std::string>* list, std::string* error) {
    bool has = false;
    std::vector<std::string> given;
    if (!get_strings(v, name, &has, &given, error)) {
        return false;
    }
    if (has) {
        *list = given;
    }
    if (!get_strings(v, (std::string("add_") + name).c_str(), &has, &given, error)) {
        return false;
    }
    for (const std::string& s : given) {
        if (std::find(list->begin(), list->end(), s) == list->end()) {
            list->push_back(s);
        }
    }
    if (!get_strings(v, (std::string("remove_") + name).c_str(), &has, &given, error)) {
        return false;
    }
    for (const std::string& s : given) {
        std::erase(*list, s);
    }
    return true;
}

bool edit_fields(yyjson_val* fields, const Section& s, const DataEntry* data, Entry* x, std::string* error) {
    usize i, n;
    yyjson_val *k, *v;
    yyjson_obj_foreach(fields, i, n, k, v) {
        const std::string id = text_of(k);
        const Field* f = s.find(id);
        if (!f) {
            std::string list;
            for (const Field& o : s.fields) {
                list += (list.empty() ? "" : ", ") + o.id;
            }
            *error = std::format("section '{}' has no field '{}' (it has: {})", s.id, id, list);
            return false;
        }
        std::vector<std::string> values;
        const auto add = [&](yyjson_val* one) {
            if (yyjson_is_str(one)) {
                values.push_back(text_of(one));
            } else if (yyjson_is_int(one)) {
                values.push_back(std::format("{}", yyjson_get_sint(one)));
            } else if (yyjson_is_num(one)) {
                values.push_back(std::format("{}", yyjson_get_num(one)));
            } else if (yyjson_is_bool(one)) {
                values.push_back(yyjson_get_bool(one) ? "true" : "false");
            } else {
                *error = std::format("field '{}': a text, a number, a list of them, or null to clear it", id);
                return false;
            }
            return true;
        };
        if (yyjson_is_arr(v)) {
            usize a, m;
            yyjson_val* one;
            yyjson_arr_foreach(v, a, m, one) {
                if (!add(one)) {
                    return false;
                }
            }
        } else if (!yyjson_is_null(v) && !add(v)) {
            return false;
        }
        std::erase(values, std::string());
        if (values.empty()) {
            x->fields.erase(id);
            continue;
        }
        if (data && !data->get_all(f->data_key()).empty()) {
            *error = std::format("field '{}' comes from the content, change it there: {}:{}", id, data->file,
                                 data->line);
            return false;
        }
        x->fields[id] = std::move(values);
    }
    return true;
}

bool edit_entry(const WikiRuntime& r, Wiki& w, yyjson_val* v, std::vector<std::string>* created,
                std::vector<std::string>* touched, std::string* error) {
    std::string_view key, title, status, text, picture, rename, group;
    if (!yyjson_is_obj(v)) {
        *error = "'entries' must be an array of objects";
        return false;
    }
    if (!check_keys(v,
                    {"entry", "rename", "title", "status", "text", "fields", "links", "add_links",
                     "remove_links", "cards", "add_cards", "remove_cards", "picture", "group", "parts",
                     "add_parts", "remove_parts"},
                    error) ||
        !params::get_str(v, "entry", &key, error, true) ||
        !params::get_str(v, "rename", &rename, error, false) ||
        !params::get_str(v, "title", &title, error, false) ||
        !params::get_str(v, "status", &status, error, false) ||
        !params::get_str(v, "text", &text, error, false) ||
        !params::get_str(v, "group", &group, error, false) ||
        !params::get_str(v, "picture", &picture, error, false))
        return false;
    const usize slash = key.find('/');
    const std::string section(key.substr(0, slash));
    std::string id(slash == key.npos ? std::string_view() : key.substr(slash + 1));
    const Section* s = w.find_section(section);
    if (!s) {
        *error = std::format("there is no section '{}' (wiki.info lists them)", section);
        return false;
    }
    for (u32 n = 1; id.empty(); ++n) {
        const std::string free = std::format("entry-{}", n);
        id = w.find(section, free) || r.index.find(section + "/" + free) ? std::string() : free;
    }
    const std::string full = section + "/" + id;
    const Row* row = r.index.find(full);
    const DataEntry* data = row ? row->data : nullptr;
    const Entry* old = w.find(section, id);
    const Entry before = old ? *old : Entry();
    if (!old) {
        if (!data) {
            if (title.empty()) {
                *error = std::format("there is no entry '{}'; a new one needs a title", full);
                return false;
            }
            created->push_back(full);
        }
        Entry& x = w.entries.emplace_back();
        x.section = section;
        x.id = id;
        x.status = data ? Status::InGame : Status::Idea;
    }
    Entry& x = *w.find(section, id);
    if (params::get(v, "title")) {
        x.title = title;
    }
    if (params::get(v, "text")) {
        x.text = text;
    }
    if (params::get(v, "picture")) {
        x.picture = picture;
    }
    if (params::get(v, "group")) {
        x.group = group;
    }
    if (!status.empty()) {
        Status to = x.status;
        if (!parse_status(status, &to)) {
            *error = "'status' is idea, planned or in_game";
            return false;
        }
        if (data && to != Status::InGame) {
            *error = std::format("'{}' is in the content of the game ({}:{}), its status is in_game", full,
                                 data->file, data->line);
            return false;
        }
        x.status = to;
    }
    if (yyjson_val* fields = params::get(v, "fields")) {
        if (!yyjson_is_obj(fields)) {
            *error = "'fields' is an object: field -> value";
            return false;
        }
        if (!edit_fields(fields, *s, data, &x, error)) {
            return false;
        }
    }
    if (!edit_list(v, "links", &x.links, error) || !edit_list(v, "cards", &x.cards, error) ||
        !edit_list(v, "parts", &x.parts, error)) {
        return false;
    }
    if (!(x == before) || !rename.empty()) {
        x.changed = platform::local_time_text().substr(0, 10);
    }
    if (!rename.empty() && rename != id) {
        const std::string to(rename);
        if (data) {
            *error = std::format("'{}' is named by the content: {}:{}", full, data->file, data->line);
            return false;
        }
        if (w.find(section, to)) {
            *error = std::format("there is an entry '{}/{}' already", section, to);
            return false;
        }
        rename_entry(&w, section, id, to);
        touched->push_back(section + "/" + to);
        return true;
    }
    touched->push_back(full);
    if (data && x.title.empty() && x.text.empty() && x.fields.empty() && x.links.empty() && x.cards.empty() &&
        x.picture.empty() && x.group.empty() && x.parts.empty()) { // nothing is left to say about it
        std::erase_if(w.entries, [&](const Entry& o) { return o.section == section && o.id == id; });
    }
    return true;
}

bool edit_groups(yyjson_val* v, Section* s, std::string* error) {
    if (!yyjson_is_arr(v)) {
        *error = "'groups' must be an array of objects";
        return false;
    }
    std::vector<Group> old = std::move(s->groups);
    s->groups.clear();
    usize i, n;
    yyjson_val* g;
    yyjson_arr_foreach(v, i, n, g) {
        std::string_view id, title;
        bool has = false;
        Group x;
        if (!yyjson_is_obj(g) || !check_keys(g, {"id", "title", "match"}, error) ||
            !params::get_str(g, "id", &id, error, true) ||
            !params::get_str(g, "title", &title, error, false) ||
            !get_strings(g, "match", &has, &x.match, error)) {
            *error = std::format("groups[{}]: {}", i, error->empty() ? "not an object" : *error);
            return false;
        }
        for (const Group& o : old) { // what is not given stays
            if (o.id == id) {
                x.title = o.title;
                x.match = has ? x.match : o.match;
            }
        }
        x.id = id;
        x.title = title.empty() ? (x.title.empty() ? std::string(id) : x.title) : std::string(title);
        s->groups.push_back(std::move(x));
    }
    return true;
}

bool edit_names(yyjson_val* v, Field* f, std::string* error) {
    if (v && !yyjson_is_obj(v)) {
        *error = "'names' is an object: value -> how people read it";
        return false;
    }
    usize i, n;
    yyjson_val *k, *name;
    yyjson_obj_foreach(v, i, n, k, name) {
        if (!yyjson_is_str(name)) {
            *error = "'names' holds texts";
            return false;
        }
        f->names[text_of(k)] = text_of(name);
    }
    return true;
}

bool edit_section(Wiki& w, yyjson_val* v, std::string* error) {
    std::string_view id, title, list, title_from, picture_from, inside;
    if (!yyjson_is_obj(v)) {
        *error = "'sections' must be an array of objects";
        return false;
    }
    if (!check_keys(v,
                    {"id", "title", "fields", "source", "more", "list", "title_from", "picture_from",
                     "variants", "pictures", "groups", "inside"},
                    error) ||
        !params::get_str(v, "id", &id, error, true) || !params::get_str(v, "title", &title, error, false) ||
        !params::get_str(v, "list", &list, error, false) ||
        !params::get_str(v, "title_from", &title_from, error, false) ||
        !params::get_str(v, "inside", &inside, error, false) ||
        !params::get_str(v, "picture_from", &picture_from, error, false))
        return false;
    auto it =
        std::find_if(w.sections.begin(), w.sections.end(), [&](const Section& s) { return s.id == id; });
    if (it == w.sections.end()) {
        Section fresh;
        fresh.id = id;
        w.sections.push_back(std::move(fresh));
        it = w.sections.end() - 1;
    }
    Section& s = *it;
    if (params::get(v, "title")) {
        s.title = title;
    }
    if (params::get(v, "list")) {
        s.list = list;
    }
    if (params::get(v, "title_from")) {
        s.title_from = title_from;
    }
    if (params::get(v, "picture_from")) {
        s.picture_from = picture_from;
    }
    if (params::get(v, "inside")) {
        s.inside = inside;
    }
    if (yyjson_val* groups = params::get(v, "groups"); groups && !edit_groups(groups, &s, error)) {
        return false;
    }
    if (!params::get_bool(v, "variants", s.variants, &s.variants, error)) {
        return false;
    }
    for (const auto& [key, to] :
         {std::pair("source", &s.source), std::pair("more", &s.more), std::pair("pictures", &s.pictures)}) {
        bool has = false;
        std::vector<std::string> given;
        if (!get_strings(v, key, &has, &given, error)) {
            return false;
        }
        if (has) {
            *to = std::move(given);
        }
    }
    yyjson_val* fields = params::get(v, "fields");
    if (!fields) {
        return true;
    }
    if (!yyjson_is_arr(fields)) {
        *error = "'fields' must be an array of objects";
        return false;
    }
    s.fields.clear();
    usize i, n;
    yyjson_val* f;
    yyjson_arr_foreach(fields, i, n, f) {
        std::string_view fid, ftitle, kind, to, key, back;
        if (!yyjson_is_obj(f) ||
            !check_keys(f, {"id", "title", "kind", "to", "key", "optional", "back", "filter", "names"},
                        error) ||
            !params::get_str(f, "id", &fid, error, true) ||
            !params::get_str(f, "title", &ftitle, error, false) ||
            !params::get_str(f, "kind", &kind, error, false) ||
            !params::get_str(f, "to", &to, error, false) ||
            !params::get_str(f, "back", &back, error, false) ||
            !params::get_str(f, "key", &key, error, false)) {
            *error = std::format("fields[{}]: {}", i, error->empty() ? "not an object" : *error);
            return false;
        }
        Field x;
        x.id = fid;
        x.title = ftitle.empty() ? fid : ftitle;
        x.to = to;
        x.key = key;
        x.back = back;
        if (!params::get_bool(f, "optional", false, &x.optional, error) ||
            !params::get_bool(f, "filter", false, &x.filter, error) ||
            !edit_names(params::get(f, "names"), &x, error)) {
            return false;
        }
        if (!kind.empty() && !parse_kind(kind, &x.kind)) {
            *error = std::format("fields[{}]: 'kind' is text, number, link or grid", i);
            return false;
        }
        s.fields.push_back(std::move(x));
    }
    for (Entry& e : w.entries) { // values of a field that is gone go with it
        if (e.section == s.id) {
            std::erase_if(e.fields, [&](const auto& x) { return s.find(x.first) == nullptr; });
        }
    }
    return true;
}

VfResult wiki_set(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view title, plan;
    if (!check_keys(p, {"title", "plan", "sections", "entries"}, error) ||
        !params::get_str(p, "title", &title, error, false) ||
        !params::get_str(p, "plan", &plan, error, false))
        return VF_ERR_INVALID_ARG;
    yyjson_val *sections = params::get(p, "sections"), *entries = params::get(p, "entries");
    if ((sections && !yyjson_is_arr(sections)) || (entries && !yyjson_is_arr(entries))) {
        *error = "'sections' and 'entries' are arrays of objects";
        return VF_ERR_INVALID_ARG;
    }
    if (!get_open(e, error))
        return VF_ERR_VALIDATION;
    Wiki next = e.wiki.wiki;
    if (params::get(p, "title")) {
        next.title = title;
    }
    if (params::get(p, "plan")) {
        next.plan = plan;
    }
    usize i, n;
    yyjson_val* v;
    if (sections) {
        yyjson_arr_foreach(sections, i, n, v) {
            if (!edit_section(next, v, error)) {
                *error = std::format("sections[{}]: {}", i, *error);
                return VF_ERR_INVALID_ARG;
            }
        }
    }
    std::vector<std::string> created, touched;
    if (entries) {
        yyjson_arr_foreach(entries, i, n, v) {
            if (!edit_entry(e.wiki, next, v, &created, &touched, error)) {
                *error = std::format("entries[{}]: {}", i, *error);
                return VF_ERR_INVALID_ARG;
            }
        }
    }
    return commit_wiki(e.wiki, std::move(next), error) ? done(e, out, &created, &touched) : VF_ERR_VALIDATION;
}

VfResult wiki_remove(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    bool has = false;
    std::vector<std::string> entries, sections;
    if (!check_keys(p, {"entries", "sections"}, error) || !get_strings(p, "entries", &has, &entries, error) ||
        !get_strings(p, "sections", &has, &sections, error))
        return VF_ERR_INVALID_ARG;
    if (!get_open(e, error))
        return VF_ERR_VALIDATION;
    Wiki next = e.wiki.wiki;
    for (const std::string& key : entries) {
        const usize slash = key.find('/');
        const std::string section = key.substr(0, slash),
                          id = slash == std::string::npos ? std::string() : key.substr(slash + 1);
        const Row* row = e.wiki.index.find(key);
        if (!next.find(section, id)) {
            *error = row ? std::format("'{}' comes from the content, remove it there: {}:{}", key,
                                       row->data->file, row->data->line)
                         : std::format("there is no entry '{}'", key);
            return VF_ERR_NOT_FOUND;
        }
        if (row && row->data) { // only what was written about it; it stays, and links to it too
            std::erase_if(next.entries, [&](const Entry& x) { return x.section == section && x.id == id; });
        } else {
            remove_entry(&next, section, id);
        }
    }
    for (const std::string& id : sections) {
        if (!next.find_section(id)) {
            *error = std::format("there is no section '{}'", id);
            return VF_ERR_NOT_FOUND;
        }
        std::erase_if(next.entries, [&](const Entry& x) { return x.section == id; });
        for (Entry& x : next.entries) {
            std::erase_if(x.links, [&](const std::string& l) { return l.starts_with(id + "/"); });
        }
        std::erase_if(next.sections, [&](const Section& s) { return s.id == id; });
    }
    return commit_wiki(e.wiki, std::move(next), error) ? done(e, out) : VF_ERR_VALIDATION;
}

VfResult history(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error, bool forward) {
    if (!check_keys(p, {}, error))
        return VF_ERR_INVALID_ARG;
    if (!get_open(e, error) || !undo_wiki(e.wiki, forward, error))
        return VF_ERR_VALIDATION;
    return done(e, out);
}
VfResult wiki_undo(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    return history(e, p, out, error, false);
}
VfResult wiki_redo(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    return history(e, p, out, error, true);
}

VfResult wiki_check(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view section;
    u64 limit = 0;
    if (!check_keys(p, {"section", "limit"}, error) ||
        !params::get_str(p, "section", &section, error, false) ||
        !params::get_u64(p, "limit", 100, 1, 5000, &limit, error))
        return VF_ERR_INVALID_ARG;
    if (!get_open(e, error))
        return VF_ERR_VALIDATION;
    std::vector<Problem> list = wiki_problems(e.wiki);
    if (!section.empty()) {
        std::erase_if(list,
                      [&](const Problem& x) { return !x.entry.starts_with(std::string(section) + "/"); });
    }
    out.begin_object();
    out.key("count");
    out.u64(list.size());
    out.key("problems");
    write_problems(list, limit, out);
    out.end_object();
    return VF_OK;
}

VfResult wiki_show(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    bool show = true, edit = false;
    std::string_view entry, text;
    if (!check_keys(p, {"show", "entry", "edit", "text"}, error) ||
        !params::get_bool(p, "show", true, &show, error) ||
        !params::get_bool(p, "edit", false, &edit, error) ||
        !params::get_str(p, "text", &text, error, false) ||
        !params::get_str(p, "entry", &entry, error, false))
        return VF_ERR_INVALID_ARG;
    if (!entry.empty()) {
        if (!get_open(e, error))
            return VF_ERR_VALIDATION;
        if (!e.wiki.index.find(entry) && !e.wiki.wiki.find_section(entry)) {
            *error = std::format("there is no entry or section '{}' (wiki.find lists them)", entry);
            return VF_ERR_NOT_FOUND;
        }
        e.wiki.focus = entry;
        e.wiki.focus_edit = edit;
    }
    e.wiki.focus_text = text;
    e.wiki.shown = show;
    if (show) { // one page at a time
        e.plan.shown = e.board.shown = e.stages.shown = false;
    }
    out.begin_object();
    out.key("shown");
    out.boolean(show);
    out.key("path");
    out.string(e.wiki.path);
    out.end_object();
    return VF_OK;
}

} // namespace

#define VF_W_STRINGS R"({"type":"array","items":{"type":"string"}})"
#define VF_W_STATUS  R"({"type":"string","enum":["idea","planned","in_game"]})"

void register_wiki_commands(VfEngine& e) {
    constexpr u32 kAi = VF_CMD_FLAG_AI_EXPOSED;
    constexpr const char* kNone = R"({"type":"object","properties":{},"additionalProperties":false})";
    const NativeCommandDesc list[] = {
        {"wiki.new", CmdKind::Command, kAi,
         "Starts an encyclopedia of the project: sections (monsters, items, mechanics: whatever the game "
         "has) "
         "with entries. One text file in the repository of the project; every edit is written to it at once. "
         "plan: the *.vfplan.toml whose cards entries may name, relative to the file.",
         R"({"type":"object","properties":{"path":{"type":"string","description":"<name>.vfwiki.toml"},"title":{"type":"string"},"plan":{"type":"string"}},"required":["path"],"additionalProperties":false})",
         wiki_new},
        {"wiki.open", CmdKind::Command, kAi, "Opens an encyclopedia (*.vfwiki.toml).",
         R"({"type":"object","properties":{"path":{"type":"string"}},"required":["path"],"additionalProperties":false})",
         wiki_open},
        {"wiki.info", CmdKind::Query, kAi,
         "The encyclopedia in short: sections with their fields and how many entries are an idea, planned or "
         "in the game. Start here, then wiki.find and wiki.get.",
         kNone, wiki_info},
        {"wiki.find", CmdKind::Query, kAi,
         "Entries in short (entry: \"section/id\", title, status, group, part_of) by section, group, status "
         "and "
         "text in the title, "
         "id "
         "or description. found: how many there are in all.",
         R"({"type":"object","properties":{"section":{"type":"string"},"group":{"type":"string"},"text":{"type":"string"},"status":)" VF_W_STATUS
         R"(,"limit":{"type":"integer","minimum":1,"maximum":1000,"default":50},"offset":{"type":"integer","minimum":0,"default":0}},"additionalProperties":false})",
         wiki_find},
        {"wiki.get", CmdKind::Query, kAi,
         "Everything about some entries: text, fields, links in both directions, cards of the plan. content: "
         "the file and line of the game it comes from.",
         R"({"type":"object","properties":{"entries":{"type":"array","items":{"type":"string"},"description":"section/id"}},"required":["entries"],"additionalProperties":false})",
         wiki_get},
        {"wiki.set", CmdKind::Command, kAi,
         "Adds and changes entries and sections, all as one undo step; an error changes nothing. entry: "
         "\"section/id\"; an unknown one is new and needs a title; only \"section\" gives it a free id. Only "
         "given fields change; fields: {field: text, number, list or null}, a link holds ids of the section "
         "it "
         "goes to. rename: another id, links follow. An entry of the game's content gets its values and "
         "status "
         "from there, here only what the content does not say is added. sections: fields replaces the list; "
         "source: content files whose tables are entries (one '*' in the name), more: files that add values "
         "to them by id, key of a field: where it is in the content (\"surface.state\"). Many entries are "
         "easier to look through in "
         "groups of the section (match: ids with one '*'; group of an entry goes before it). parts of an "
         "entry: ids (one '*') shown inside it, as the leaves and the log of an oak.",
         R"({"type":"object","properties":{"title":{"type":"string"},"plan":{"type":"string"},"sections":{"type":"array","items":{"type":"object","properties":{"id":{"type":"string"},"title":{"type":"string"},"fields":{"type":"array","items":{"type":"object","properties":{"id":{"type":"string"},"title":{"type":"string"},"kind":{"type":"string","enum":["text","number","link","grid"],"description":"grid: every value is a row of cells, . empty, 1-9 a value of the first other link field"},"to":{"type":"string"},"key":{"type":"string"},"optional":{"type":"boolean","description":"wiki.check does not ask for it"},"back":{"type":"string","description":"a link seen from the other side: grows in"},"filter":{"type":"boolean","description":"the page offers to choose by it"},"names":{"type":"object","description":"value -> how people read it"}},"required":["id"],"additionalProperties":false}},"source":)" VF_W_STRINGS
         R"(,"more":)" VF_W_STRINGS
         R"(,"list":{"type":"string","description":"the entries are in this list of tables, e.g. hills.biomes"},"title_from":{"type":"string","description":"for entries without a name: a link field or a section with the same ids"},"picture_from":{"type":"string","description":"a link field"},"inside":{"type":"string","description":"a link field: entries are shown inside what it goes to, as a recipe in what it makes"},"groups":{"type":"array","description":"replaces the list","items":{"type":"object","properties":{"id":{"type":"string"},"title":{"type":"string"},"match":)" VF_W_STRINGS
         R"(},"required":["id"],"additionalProperties":false}},"variants":{"type":"boolean","description":"den_1, den_2 are one entry"},"pictures":)" VF_W_STRINGS
         R"(},"required":["id"],"additionalProperties":false}},"entries":{"type":"array","items":{"type":"object","properties":{"entry":{"type":"string"},"rename":{"type":"string"},"title":{"type":"string"},"status":)" VF_W_STATUS
         R"(,"text":{"type":"string"},"fields":{"type":"object"},"links":)" VF_W_STRINGS
         R"(,"add_links":)" VF_W_STRINGS R"(,"remove_links":)" VF_W_STRINGS R"(,"cards":)" VF_W_STRINGS
         R"(,"add_cards":)" VF_W_STRINGS R"(,"remove_cards":)" VF_W_STRINGS
         R"(,"picture":{"type":"string"},"group":{"type":"string"},"parts":)" VF_W_STRINGS
         R"(,"add_parts":)" VF_W_STRINGS R"(,"remove_parts":)" VF_W_STRINGS
         R"(},"required":["entry"],"additionalProperties":false}}},"additionalProperties":false})",
         wiki_set},
        {"wiki.remove", CmdKind::Command, kAi,
         "Removes entries with the links to them, and sections with their entries. Of an entry from the "
         "game's "
         "content only what was written about it goes.",
         R"({"type":"object","properties":{"entries":)" VF_W_STRINGS R"(,"sections":)" VF_W_STRINGS
         R"(},"additionalProperties":false})",
         wiki_remove},
        {"wiki.undo", CmdKind::Command, kAi, "Undoes the last change of the encyclopedia.", kNone, wiki_undo},
        {"wiki.redo", CmdKind::Command, kAi, "Repeats what wiki.undo took back.", kNone, wiki_redo},
        {"wiki.check", CmdKind::Query, kAi,
         "What is wrong or not finished: links to nothing, entries without a text, empty fields of planned "
         "entries, cards the plan does not have, content files with mistakes.",
         R"({"type":"object","properties":{"section":{"type":"string"},"limit":{"type":"integer","minimum":1,"maximum":5000,"default":100}},"additionalProperties":false})",
         wiki_check},
        {"wiki.show", CmdKind::Control, kAi,
         "Shows the Encyclopedia page of the editor window, or with show = false the viewport again. entry: "
         "\"section/id\" or a section to go to, with edit as a form. text: what to search for.",
         R"({"type":"object","properties":{"show":{"type":"boolean","default":true},"entry":{"type":"string"},"edit":{"type":"boolean","default":false},"text":{"type":"string"}},"additionalProperties":false})",
         wiki_show},
    };
    for (const NativeCommandDesc& d : list) {
        e.commands.add_native(d);
    }
}

} // namespace vf
