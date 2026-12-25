#include "board/board.h"

#include "blocks/toml_read.h"
#include "wiki/wiki.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <set>

namespace vf::board {

namespace {
constexpr const char* kKinds[kKindCount] = {"text", "number", "flag", "link", "value"};

// Positions of toml++ count code points; the text is bytes.
class Lines {
  public:
    explicit Lines(std::string_view text) : m_text(text) {
        m_start.push_back(0);
        for (usize i = 0; i < text.size(); ++i) {
            if (text[i] == '\n') {
                m_start.push_back(i + 1);
            }
        }
    }
    usize start(u32 line) const { return line - 1 < m_start.size() ? m_start[line - 1] : m_text.size(); }
    usize at(toml::source_position p) const {
        usize i = start(p.line);
        for (u32 c = 1; c < p.column && i < m_text.size(); ++c) {
            ++i;
            while (i < m_text.size() && (static_cast<u8>(m_text[i]) & 0xC0) == 0x80) {
                ++i;
            }
        }
        return i;
    }

  private:
    std::string_view m_text;
    std::vector<usize> m_start;
};

bool scalar(const toml::node& n, std::string* out) {
    if (const auto s = n.value_exact<std::string>()) {
        *out = *s;
    } else if (const auto i = n.value_exact<i64>()) {
        *out = std::format("{}", *i);
    } else if (const auto f = n.value_exact<f64>()) {
        *out = std::format("{}", *f);
    } else if (const auto b = n.value_exact<bool>()) {
        *out = *b ? "true" : "false";
    } else {
        return false;
    }
    return true;
}

bool parse(const File& f, toml::parse_result* out, std::string* error) {
    *out = toml::parse(f.text, f.name);
    if (!*out) {
        *error = std::format("{}:{}: TOML syntax error: {}", f.name, out->error().source().begin.line,
                             out->error().description());
        return false;
    }
    return true;
}

bool read_file(const std::vector<File>& files, u32 at, std::vector<Row>* out, std::string* error) {
    toml::parse_result parsed;
    if (!parse(files[at], &parsed, error)) {
        return false;
    }
    const usize first = out->size();
    for (const auto& [key, node] : parsed.table()) {
        const toml::table* t = node.as_table();
        if (!t) {
            continue;
        }
        Row r;
        r.id = key.str();
        r.file = at;
        r.line = key.source().begin.line;
        for (const auto& [k, v] : *t) {
            std::vector<std::string>& to = r.values[std::string(k.str())];
            std::string text;
            if (const toml::array* a = v.as_array()) {
                for (const toml::node& one : *a) {
                    if (scalar(one, &text)) {
                        to.push_back(text);
                    }
                }
            } else if (scalar(v, &text)) {
                to.push_back(text);
            }
        }
        out->push_back(std::move(r));
    }
    std::sort(out->begin() + static_cast<std::ptrdiff_t>(first), out->end(),
              [](const Row& a, const Row& b) { return a.line < b.line; });
    return true;
}

const Row* find_in(const std::vector<Row>& list, std::string_view id) {
    const auto it = std::find_if(list.begin(), list.end(), [&](const Row& r) { return r.id == id; });
    return it == list.end() ? nullptr : &*it;
}

// Takes over the new text of one file.
bool take(Content* c, u32 file, std::string text, std::string* error) {
    std::vector<File> files = c->files;
    files[file].text = std::move(text);
    std::vector<Row> fresh;
    if (!read_file(files, file, &fresh, error)) {
        return false;
    }
    std::vector<Row>& list = files[file].groups ? c->groups : c->rows;
    auto at = std::find_if(list.begin(), list.end(), [&](const Row& r) { return r.file >= file; });
    at = list.erase(at, std::find_if(at, list.end(), [&](const Row& r) { return r.file > file; }));
    list.insert(at, std::make_move_iterator(fresh.begin()), std::make_move_iterator(fresh.end()));
    c->files = std::move(files);
    return true;
}

const char* line_end(const std::string& text) {
    return text.find("\r\n") != std::string::npos ? "\r\n" : "\n";
}

struct Splice {
    usize from, to;
    std::string text;
};
} // namespace

const char* kind_name(Kind k) {
    return kKinds[static_cast<usize>(k)];
}

const Field* Setup::find(std::string_view id) const {
    const auto it = std::find_if(fields.begin(), fields.end(), [&](const Field& f) { return f.id == id; });
    return it == fields.end() ? nullptr : &*it;
}

bool parse_board(std::string_view text, std::string_view path, Setup* out, std::string* error) {
    const toml::parse_result parsed = toml::parse(text, path);
    if (!parsed) {
        *error = std::format("{}:{}: TOML syntax error: {}", path, parsed.error().source().begin.line,
                             parsed.error().description());
        return false;
    }
    blocks::TomlReader r(path, error);
    const toml::table& root = parsed.table();
    Setup s;
    i32 format = 0;
    r.keys(root, {"format", "title", "wiki", "icons", "rows", "groups", "field"});
    r.integer(root, "format", 1, 1, &format);
    if (r.ok() && format != 1) {
        return r.fail(root, "'format = 1' is needed");
    }
    r.str(root, "title", &s.title);
    r.str(root, "wiki", &s.wiki);
    r.str(root, "icons", &s.icons);
    for (const bool group : {false, true}) {
        const char* name = group ? "groups" : "rows";
        const toml::table* t = root[name].as_table();
        if (!t) {
            return r.fail(root, std::format("the table [{}] is needed", name));
        }
        Keys& k = group ? s.group : s.row;
        if (group) {
            r.keys(*t, {"folder", "title", "text", "icon", "order", "heading"});
        } else {
            r.keys(*t, {"folder", "title", "text", "icon", "order", "group", "pos", "after", "after_most",
                        "any", "optional", "hidden", "draft"});
        }
        r.str(*t, "folder", group ? &s.groups : &s.rows);
        i32 most = 0;
        r.integer(*t, "after_most", 1, 1000, &most);
        k.after_most = static_cast<u32>(most);
        const std::pair<const char*, std::string*> all[] = {
            {"title", &k.title}, {"text", &k.text},     {"icon", &k.icon},         {"order", &k.order},
            {"group", &k.group}, {"pos", &k.pos},       {"after", &k.after},       {"any", &k.any},
            {"draft", &k.draft}, {"hidden", &k.hidden}, {"optional", &k.optional}, {"heading", &k.heading}};
        for (const auto& [key, to] : all) {
            r.str(*t, key, to);
        }
        if (r.ok() && ((group ? s.groups : s.rows).empty() || k.title.empty() ||
                       (!group && (k.group.empty() || k.pos.empty() || k.after.empty())))) {
            return r.fail(*t, group ? "'folder' and 'title' are needed"
                                    : "'folder', 'title', 'group', 'pos' and 'after' are needed");
        }
    }
    if (const toml::node* n = root.get("field")) {
        const toml::array* a = n->as_array();
        if (!a || !a->is_array_of_tables() || a->size() > kMaxFields) {
            return r.fail(*n, std::format("fields are [[field]] tables, at most {}", kMaxFields));
        }
        for (const toml::node& one : *a) {
            const toml::table& t = *one.as_table();
            Field f;
            std::string kind = "text";
            i32 most = 1;
            r.keys(t, {"id", "title", "part", "kind", "to", "count", "most", "task", "among"});
            r.str(t, "id", &f.id);
            r.str(t, "title", &f.title);
            r.str(t, "part", &f.part);
            r.str(t, "kind", &kind);
            r.str(t, "to", &f.to);
            r.str(t, "count", &f.count);
            r.str(t, "among", &f.among);
            r.integer(t, "most", 1, 1000, &most);
            r.boolean(t, "task", &f.task);
            f.most = static_cast<u32>(most);
            f.title = f.title.empty() ? f.id : f.title;
            const auto k = std::find(std::begin(kKinds), std::end(kKinds), kind);
            if (r.ok() && k == std::end(kKinds)) {
                return r.fail(t, "'kind' is text, number, flag, link or value");
            }
            f.kind = static_cast<Kind>(k - std::begin(kKinds));
            if (r.ok() && (f.id.empty() || s.find(f.id))) {
                return r.fail(t, "a field needs an 'id' of its own");
            }
            if (r.ok() && f.to.empty() != (f.kind != Kind::Link && f.kind != Kind::Value)) {
                return r.fail(t, "'to' belongs to the kinds link (a section) and value (section/field)");
            }
            s.fields.push_back(std::move(f));
        }
    }
    if (!r.ok()) {
        return false;
    }
    *out = std::move(s);
    return true;
}

const std::vector<std::string>& Row::all(std::string_view key) const {
    static const std::vector<std::string> none;
    const auto it = values.find(key);
    return it == values.end() ? none : it->second;
}
const std::string& Row::get(std::string_view key) const {
    static const std::string none;
    const std::vector<std::string>& v = all(key);
    return v.empty() ? none : v.front();
}
bool Row::flag(std::string_view key) const {
    const std::string& v = get(key);
    return !v.empty() && v != "0" && v != "false";
}
f32 Row::number(std::string_view key, usize i) const {
    const std::vector<std::string>& v = all(key);
    f32 out = 0;
    if (i < v.size()) {
        (void)std::from_chars(v[i].data(), v[i].data() + v[i].size(), out);
    }
    return std::isfinite(out) ? out : 0;
}

const Row* Content::find(std::string_view id) const {
    return find_in(rows, id);
}
const Row* Content::find_group(std::string_view id) const {
    return find_in(groups, id);
}

bool read_content(std::vector<File> files, Content* out, std::string* error) {
    Content c;
    c.files = std::move(files);
    for (u32 i = 0; i < c.files.size(); ++i) {
        if (!read_file(c.files, i, c.files[i].groups ? &c.groups : &c.rows, error)) {
            return false;
        }
    }
    for (const std::vector<Row>* list : {&c.rows, &c.groups}) {
        std::map<std::string_view, const Row*> seen;
        for (const Row& r : *list) {
            if (const auto [it, fresh] = seen.emplace(r.id, &r); !fresh) {
                c.errors.push_back(std::format("'{}' is in {} and in {}", r.id,
                                               c.files[it->second->file].name, c.files[r.file].name));
            }
        }
    }
    if (c.rows.size() > kMaxRows) {
        *error = std::format("more than {} rows", kMaxRows);
        return false;
    }
    *out = std::move(c);
    return true;
}

std::string literal(const std::string& text) {
    std::string out = "\"";
    for (const char c : text) {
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
        case '\t':
            out += "\\t";
            break;
        default:
            if (static_cast<u8>(c) < 0x20 || c == 0x7F) {
                out += std::format("\\u{:04X}", static_cast<u32>(c));
            } else {
                out += c;
            }
        }
    }
    return out + "\"";
}

std::string literal(const std::vector<std::string>& list, bool quoted, bool array) {
    std::string out;
    for (const std::string& s : list) {
        out += out.empty() ? "" : ", ";
        out += quoted ? literal(s) : s;
    }
    return array ? "[" + out + "]" : out;
}

bool valid_id(std::string_view id) {
    return !id.empty() && id.size() <= 60 && std::all_of(id.begin(), id.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
    });
}

std::string free_id(const Content& c, bool group, std::string_view start) {
    for (u32 n = 1;; ++n) {
        std::string id = std::format("{}_{}", start, n);
        if (!(group ? c.find_group(id) : c.find(id))) {
            return id;
        }
    }
}

bool edit(Content* c, bool group, const std::string& id, const Changes& changes, const std::string& file,
          std::string* error) {
    const Row* row = group ? c->find_group(id) : c->find(id);
    if (!row) {
        if (!valid_id(id)) {
            *error = std::format("'{}': an id is made of a-z, 0-9 and _", id);
            return false;
        }
        auto at = std::find_if(c->files.begin(), c->files.end(),
                               [&](const File& f) { return f.groups == group && f.name == file; });
        if (at == c->files.end()) {
            at = c->files.insert(c->files.end(), {file, group, {}});
        }
        std::string text = at->text;
        const char* nl = line_end(text);
        if (!text.empty()) {
            text += text.ends_with('\n') ? nl : std::string(nl) + nl;
        }
        text += "[" + id + "]" + nl;
        for (const auto& [key, value] : changes) {
            if (value) {
                text += key + " = " + *value + nl;
            }
        }
        return take(c, static_cast<u32>(at - c->files.begin()), std::move(text), error);
    }
    const u32 at = row->file;
    const std::string& text = c->files[at].text;
    toml::parse_result parsed;
    if (!parse(c->files[at], &parsed, error)) {
        return false;
    }
    const toml::table& t = *parsed.table()[id].as_table();
    const Lines lines(text);
    std::vector<Splice> todo;
    std::string added;
    const char* nl = line_end(text);
    u32 last = row->line;
    for (const auto& [k, v] : t) {
        last = std::max(last, v.source().end.line);
    }
    for (const auto& [key, value] : changes) {
        const auto it = t.find(key);
        if (it == t.end()) {
            added += value ? key + " = " + *value + nl : std::string();
            continue;
        }
        if (it->second.is_table()) {
            *error = std::format("{}:{}: '{}' is a table: change it in the file", c->files[at].name,
                                 it->second.source().begin.line, key);
            return false;
        }
        const toml::source_region& at_value = it->second.source();
        if (value) {
            todo.push_back({lines.at(at_value.begin), lines.at(at_value.end), *value});
        } else {
            todo.push_back(
                {lines.start(it->first.source().begin.line), lines.start(at_value.end.line + 1), {}});
        }
    }
    if (!added.empty()) {
        const usize to = lines.start(last + 1);
        todo.push_back({to, to, (to > 0 && text[to - 1] != '\n' ? nl : "") + added});
    }
    std::stable_sort(todo.begin(), todo.end(),
                     [](const Splice& a, const Splice& b) { return a.from > b.from; });
    std::string next = text;
    for (const Splice& s : todo) {
        next.replace(s.from, s.to - s.from, s.text);
    }
    return take(c, at, std::move(next), error);
}

bool remove(Content* c, bool group, const std::string& id, std::string* error) {
    const Row* row = group ? c->find_group(id) : c->find(id);
    if (!row) {
        *error = std::format("there is no '{}'", id);
        return false;
    }
    const u32 at = row->file;
    toml::parse_result parsed;
    if (!parse(c->files[at], &parsed, error)) {
        return false;
    }
    u32 last = row->line;
    for (const auto& [k, v] : *parsed.table()[id].as_table()) {
        if (v.is_table()) {
            *error = std::format("{}:{}: '{}' has tables inside: remove it in the file", c->files[at].name,
                                 row->line, id);
            return false;
        }
        last = std::max(last, v.source().end.line);
    }
    std::string text = c->files[at].text;
    const Lines lines(text);
    usize end = lines.start(last + 1);
    for (u32 l = last + 1; end < text.size() && (text[end] == '\n' || text[end] == '\r'); ++l) {
        end = lines.start(l + 1); // the empty lines after it
    }
    const usize from = lines.start(row->line);
    text.erase(from, end - from);
    return take(c, at, std::move(text), error);
}

bool rename(const Setup& s, Content* c, bool group, const std::string& id, const std::string& to,
            std::string* error) {
    const Row* row = group ? c->find_group(id) : c->find(id);
    if (!row || !valid_id(to) || (group ? c->find_group(to) : c->find(to))) {
        *error = !row           ? std::format("there is no '{}'", id)
                 : valid_id(to) ? std::format("there is a '{}' already", to)
                                : std::format("'{}': an id is made of a-z, 0-9 and _", to);
        return false;
    }
    std::string text = c->files[row->file].text;
    const Lines lines(text);
    const usize from = lines.start(row->line), at = text.find(id, from);
    if (at >= lines.start(row->line + 1)) {
        *error = std::format("line {} does not name '{}' plainly: rename it in the file", row->line, id);
        return false;
    }
    text.replace(at, id.size(), to);
    if (!take(c, row->file, std::move(text), error)) {
        return false;
    }
    const std::string& key = group ? s.row.group : s.row.after;
    std::vector<std::pair<std::string, std::vector<std::string>>> all;
    for (const Row& r : c->rows) {
        std::vector<std::string> v = r.all(key);
        if (std::find(v.begin(), v.end(), id) != v.end()) {
            std::replace(v.begin(), v.end(), id, to);
            all.emplace_back(r.id, std::move(v));
        }
    }
    for (const auto& [r, v] : all) {
        if (!edit(c, false, r, {{key, literal(v, true, !group)}}, {}, error)) {
            return false;
        }
    }
    return true;
}

std::pair<f32, f32> free_place(const Setup& s, const Content& c, const std::string& group,
                               const std::vector<std::string>& after) {
    std::vector<std::pair<f32, f32>> taken;
    f32 x = 0, y = 0, bottom = -2;
    for (const Row& r : c.rows) {
        if (r.get(s.row.group) == group) {
            taken.emplace_back(r.number(s.row.pos), r.number(s.row.pos, 1));
            bottom = std::max(bottom, taken.back().second);
        }
    }
    bool linked = false;
    for (const std::string& a : after) {
        const Row* r = c.find(a);
        if (r && r->get(s.row.group) == group) {
            const f32 rx = r->number(s.row.pos) + 2, ry = r->number(s.row.pos, 1);
            y = linked && x >= rx ? y : ry;
            x = linked ? std::max(x, rx) : rx;
            linked = true;
        }
    }
    y = linked ? y : bottom + 2;
    const f32 middle = y;
    for (u32 n = 1; n < 2000; ++n) { // beside, then below and above in turn
        if (std::none_of(taken.begin(), taken.end(), [&](const auto& p) {
                return std::abs(p.first - x) < 1.5f && std::abs(p.second - y) < 1.5f;
            })) {
            break;
        }
        y = middle + static_cast<f32>((n + 1) / 2) * (n % 2 ? 2.0f : -2.0f);
    }
    return {x, y};
}

std::string Problem::text() const {
    std::string out = what;
    const usize at = out.find("{}");
    return at == std::string::npos ? out : out.replace(at, 2, about);
}

const wiki::Row* entry_of(const wiki::Index& x, std::string_view section, std::string_view value) {
    return x.find(std::string(section) + "/" + std::string(wiki::value_id(value)));
}

std::vector<std::string> values_of(const wiki::Index& x, std::string_view path) {
    const usize slash = path.find('/');
    std::set<std::string> out;
    for (const wiki::Row& r : x.rows) {
        if (slash != std::string_view::npos && r.section->id == path.substr(0, slash)) {
            if (const wiki::Field* f = r.section->find(path.substr(slash + 1))) {
                for (const std::string& v : r.values(*f)) {
                    out.insert(std::string(wiki::value_id(v)));
                }
            }
        }
    }
    return {out.begin(), out.end()};
}

std::vector<Problem> check(const Setup& s, const Content& c, const wiki::Wiki* w, const wiki::Index* x) {
    std::vector<Problem> out;
    for (const std::string& e : c.errors) {
        out.push_back({{}, "{}", e});
    }
    const Keys& k = s.row;
    std::map<std::string_view, const Row*> known;
    for (const Row& r : c.rows) {
        known.emplace(r.id, &r);
    }
    // What can be reached: again and again until nothing is added.
    std::set<std::string_view> reached;
    usize before = 0;
    do {
        before = reached.size();
        for (const Row& r : c.rows) {
            const std::vector<std::string>& a = r.all(k.after);
            const auto done = [&](const std::string& id) { return reached.contains(id); };
            if (!k.any.empty() && r.flag(k.any) && !a.empty() ? std::any_of(a.begin(), a.end(), done)
                                                              : std::all_of(a.begin(), a.end(), done)) {
                reached.insert(r.id);
            }
        }
    } while (reached.size() != before);
    std::map<std::string, std::vector<std::string>> lists; // of values that are allowed
    const auto among = [&](const std::string& path, const std::string& value) {
        auto it = lists.find(path);
        if (it == lists.end()) {
            it = lists.emplace(path, values_of(*x, path)).first;
        }
        return std::binary_search(it->second.begin(), it->second.end(), value);
    };
    std::map<std::string, const Row*> places;
    for (const Row& r : c.rows) {
        const auto say = [&](const char* what, std::string about = {}) {
            out.push_back({r.id, what, std::move(about)});
        };
        if (r.get(k.title).empty()) {
            say("has no title");
        }
        const std::string& group = r.get(k.group);
        if (group.empty()) {
            say("is in no group");
        } else if (!c.find_group(group)) {
            say("there is no group '{}'", group);
        }
        if (k.after_most != 0 && r.all(k.after).size() > k.after_most) {
            say("comes after more than {} others", std::format("{}", k.after_most));
        }
        const bool draft = !k.draft.empty() && r.flag(k.draft), any = !k.any.empty() && r.flag(k.any);
        const auto optional = [&](const Row& o) { return !k.optional.empty() && o.flag(k.optional); };
        bool missing = false;
        for (const std::string& a : r.all(k.after)) {
            const auto it = known.find(a);
            if (it == known.end()) {
                say("comes after '{}', which does not exist", a);
                missing = true;
            } else if (!draft && !k.draft.empty() && it->second->flag(k.draft)) {
                say("comes after '{}', which is a draft", a);
            } else if (optional(*it->second) && !optional(r) && !any) {
                say("must be done, but comes after '{}', which is optional", a);
            }
        }
        if (!missing && !reached.contains(r.id)) {
            say("can never open: what comes before it goes round in a circle or never opens");
        }
        bool tasks = false, wants = false;
        for (const Field& f : s.fields) {
            const std::vector<std::string>& v = r.all(f.id);
            wants = wants || f.task;
            tasks = tasks || (f.task && (f.kind == Kind::Flag ? r.flag(f.id) : !v.empty()));
            if (v.size() > f.most) {
                say("has too many values: {}", f.title);
            }
            for (const std::string& one : v) {
                if (!x || one.empty()) {
                    continue;
                }
                if (f.kind == Kind::Link && w->find_section(f.to)) {
                    const wiki::Row* e = entry_of(*x, f.to, one);
                    if (!e) {
                        say("there is no '{}'", one);
                        continue;
                    }
                    if (!e->data && !e->section->source.empty()) {
                        say("'{}' is not in the game yet", one);
                    }
                }
                if (f.kind == Kind::Value && !among(f.to, one)) {
                    say("nothing is '{}'", one);
                }
                if (!f.among.empty() && !among(f.among, std::string(wiki::value_id(one)))) {
                    say("nobody can make '{}'", one);
                }
            }
        }
        if (wants && !tasks) {
            say("has no tasks: it can never be done");
        }
        const std::string place = std::format("{} {} {}", group, r.number(k.pos), r.number(k.pos, 1));
        if (const auto [it, fresh] = places.emplace(place, &r); !fresh) {
            say("lies on '{}' on the map", it->second->id);
        }
    }
    return out;
}

} // namespace vf::board
