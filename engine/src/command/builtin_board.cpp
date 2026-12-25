// Rows of the content on a map: board.* (ADR-095). docs/architecture/11-voxel-editor.md, "Доска".
#include "app/board_doc.h"
#include "app/engine.h"
#include "command/commands.h"
#include "command/params.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <yyjson.h>

namespace vf {
namespace {

using board::Changes;
using board::Content;
using board::Field;
using board::Keys;
using board::Kind;
using board::Row;
using board::Setup;
using params::check_keys;

bool get_open(VfEngine& e, std::string* error) {
    if (!e.board.open) {
        *error = "no board is open: call board.open first";
        return false;
    }
    if (!refresh_board(e, error)) {
        *error = std::format("a file was changed and is broken, correct it first: {}", *error);
        return false;
    }
    return true;
}

bool from_ai(const VfEngine& e) {
    return e.command_source.starts_with("ai:");
}

bool strings(yyjson_val* v, const char* what, std::vector<std::string>* out, std::string* error) {
    out->clear();
    usize i, n;
    yyjson_val* x;
    bool ok = !v || yyjson_is_arr(v);
    if (ok && v) {
        yyjson_arr_foreach(v, i, n, x) {
            ok = ok && yyjson_is_str(x);
            out->emplace_back(ok ? std::string(yyjson_get_str(x), yyjson_get_len(x)) : std::string());
        }
    }
    if (!ok) {
        *error = std::format("'{}' must be an array of strings", what);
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

void write_number(JsonWriter& out, const std::string& text) {
    f64 v = 0;
    if (std::from_chars(text.data(), text.data() + text.size(), v).ec != std::errc()) {
        out.string(text); // a word where a number should be
        return;
    }
    if (v == std::floor(v) && std::abs(v) < 1e15) {
        out.i64(static_cast<i64>(v));
    } else {
        out.f64(v);
    }
}

void write_field(const Field& f, const Row& r, JsonWriter& out) {
    const std::vector<std::string>& v = r.all(f.id);
    const auto one = [&](const std::string& s) {
        if (f.kind == Kind::Number) {
            write_number(out, s);
        } else {
            out.string(s);
        }
    };
    if (f.kind == Kind::Flag) {
        out.boolean(r.flag(f.id));
    } else if (!f.count.empty()) {
        const std::vector<std::string>& n = r.all(f.count);
        out.begin_object();
        for (usize i = 0; i < v.size(); ++i) {
            out.key(v[i]);
            write_number(out, i < n.size() && n[i] != "0" ? n[i] : "1");
        }
        out.end_object();
    } else if (f.most > 1) {
        out.begin_array();
        for (const std::string& s : v) {
            one(s);
        }
        out.end_array();
    } else {
        one(v.front());
    }
}

void write_flag(JsonWriter& out, const char* name, const std::string& key, const Row& r) {
    if (!key.empty() && r.flag(key)) {
        out.key(name);
        out.boolean(true);
    }
}

void write_row(const BoardRuntime& b, const Row& r, bool full, JsonWriter& out) {
    const Keys& k = b.setup.row;
    out.begin_object();
    out.key("id");
    out.string(r.id);
    out.key("title");
    out.string(r.get(k.title));
    out.key("group");
    out.string(r.get(k.group));
    if (!r.all(k.after).empty()) {
        out.key("after");
        write_strings(out, r.all(k.after));
    }
    write_flag(out, "any", k.any, r);
    write_flag(out, "optional", k.optional, r);
    write_flag(out, "hidden", k.hidden, r);
    write_flag(out, "draft", k.draft, r);
    if (full) {
        out.key("text");
        out.string(r.get(k.text));
        out.key("icon");
        out.string(r.get(k.icon));
        out.key("pos");
        out.begin_array();
        out.f64(static_cast<f64>(r.number(k.pos)));
        out.f64(static_cast<f64>(r.number(k.pos, 1)));
        out.end_array();
        out.key("fields");
        out.begin_object();
        for (const Field& f : b.setup.fields) {
            if (!r.all(f.id).empty()) {
                out.key(f.id);
                write_field(f, r, out);
            }
        }
        out.end_object();
        out.key("opens");
        out.begin_array();
        for (const Row& o : b.content.rows) {
            const std::vector<std::string>& a = o.all(k.after);
            if (std::find(a.begin(), a.end(), r.id) != a.end()) {
                out.string(o.id);
            }
        }
        out.end_array();
        out.key("file");
        out.string(std::format("{}:{}", b.content.files[r.file].name, r.line));
        out.key("problems");
        out.begin_array();
        for (const board::Problem& p : b.problems) {
            if (p.row == r.id) {
                out.string(p.text());
            }
        }
        out.end_array();
    }
    out.end_object();
}

void write_summary(const BoardRuntime& b, JsonWriter& out) {
    out.key("path");
    out.string(b.path);
    out.key("title");
    out.string(b.setup.title);
    out.key("rows");
    out.u64(b.content.rows.size());
    if (!b.setup.row.draft.empty()) {
        out.key("drafts");
        out.u64(static_cast<u64>(std::count_if(b.content.rows.begin(), b.content.rows.end(),
                                               [&](const Row& r) { return r.flag(b.setup.row.draft); })));
    }
    out.key("problems");
    out.u64(b.problems.size());
}

VfResult done(VfEngine& e, JsonWriter& out, const std::vector<std::string>* created = nullptr) {
    out.begin_object();
    write_summary(e.board, out);
    if (created) {
        out.key("created");
        write_strings(out, *created);
    }
    out.end_object();
    return VF_OK;
}

VfResult board_open(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view path;
    if (!check_keys(p, {"path"}, error) || !params::get_str(p, "path", &path, error, true))
        return VF_ERR_INVALID_ARG;
    return open_board(e, path, error) ? done(e, out) : VF_ERR_VALIDATION;
}

VfResult board_info(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view group;
    if (!check_keys(p, {"group"}, error) || !params::get_str(p, "group", &group, error, false))
        return VF_ERR_INVALID_ARG;
    if (!get_open(e, error))
        return VF_ERR_VALIDATION;
    const BoardRuntime& b = e.board;
    out.begin_object();
    write_summary(b, out);
    out.key("groups");
    out.begin_array();
    for (const Row& g : b.content.groups) {
        out.begin_object();
        out.key("id");
        out.string(g.id);
        out.key("title");
        out.string(g.get(b.setup.group.title));
        if (!g.get(b.setup.group.heading).empty()) {
            out.key("heading");
            out.string(g.get(b.setup.group.heading));
        }
        out.key("rows");
        out.u64(
            static_cast<u64>(std::count_if(b.content.rows.begin(), b.content.rows.end(),
                                           [&](const Row& r) { return r.get(b.setup.row.group) == g.id; })));
        out.end_object();
    }
    out.end_array();
    if (group.empty()) { // what a row may have
        out.key("fields");
        out.begin_array();
        for (const Field& f : b.setup.fields) {
            out.begin_object();
            out.key("id");
            out.string(f.id);
            out.key("title");
            out.string(f.part.empty() ? f.title : f.part + ": " + f.title);
            out.key("kind");
            out.string(kind_name(f.kind));
            if (!f.to.empty()) {
                out.key("to");
                out.string(f.to);
            }
            if (!f.count.empty()) {
                out.key("counted");
                out.boolean(true);
            }
            if (f.most > 1) {
                out.key("most");
                out.u64(f.most);
            }
            out.end_object();
        }
        out.end_array();
    }
    out.key("list");
    out.begin_array();
    for (const Row& r : b.content.rows) {
        if (group.empty() || r.get(b.setup.row.group) == group) {
            write_row(b, r, false, out);
        }
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

VfResult board_get(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::vector<std::string> ids;
    std::string_view group;
    if (!check_keys(p, {"rows", "group"}, error) || !params::get_str(p, "group", &group, error, false) ||
        !strings(params::get(p, "rows"), "rows", &ids, error))
        return VF_ERR_INVALID_ARG;
    if (!get_open(e, error))
        return VF_ERR_VALIDATION;
    const BoardRuntime& b = e.board;
    if (!group.empty() && !b.content.find_group(group)) {
        *error = std::format("there is no group '{}' (board.info lists them)", group);
        return VF_ERR_NOT_FOUND;
    }
    for (const std::string& id : ids) {
        if (!b.content.find(id)) {
            *error = std::format("there is no row '{}' (board.info lists them)", id);
            return VF_ERR_NOT_FOUND;
        }
    }
    out.begin_object();
    out.key("rows");
    out.begin_array();
    for (const Row& r : b.content.rows) {
        if ((!group.empty() && r.get(b.setup.row.group) == group) ||
            std::find(ids.begin(), ids.end(), r.id) != ids.end()) {
            write_row(b, r, true, out);
        }
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

// ---- editing ----

std::string number_text(yyjson_val* v) {
    const f64 d = yyjson_get_num(v);
    return yyjson_is_int(v) || (d == std::floor(d) && std::abs(d) < 1e15)
               ? std::format("{}", static_cast<i64>(d))
               : std::format("{}", d);
}

// The value of a field as TOML. {"stick": 4} for counted ones, also a list or one value.
bool field_change(const Field& f, yyjson_val* v, Changes* out, std::string* error) {
    const auto fail = [&](const char* what) {
        *error = std::format("fields.{}: {}", f.id, what);
        return false;
    };
    std::optional<std::string>& to = (*out)[f.id];
    if (!f.count.empty()) {
        (*out)[f.count] = std::nullopt;
    }
    if (yyjson_is_null(v) || (yyjson_is_ctn(v) && yyjson_get_len(v) == 0)) {
        return true;
    }
    if (f.kind == Kind::Flag) {
        if (!yyjson_is_bool(v)) {
            return fail("must be true or false");
        }
        to = yyjson_get_bool(v) ? std::optional<std::string>("1") : std::nullopt;
        return true;
    }
    std::vector<std::string> list, counts;
    const bool number = f.kind == Kind::Number;
    const auto one = [&](yyjson_val* x) {
        if (number ? !yyjson_is_num(x) : !yyjson_is_str(x)) {
            return fail(number ? "needs numbers" : "needs strings");
        }
        list.push_back(number ? number_text(x) : std::string(yyjson_get_str(x), yyjson_get_len(x)));
        counts.push_back("1");
        return true;
    };
    usize i, n;
    yyjson_val *key, *x;
    if (yyjson_is_obj(v)) {
        if (f.count.empty()) {
            return fail("is not counted: give a value or a list");
        }
        yyjson_obj_foreach(v, i, n, key, x) {
            if (!yyjson_is_num(x) || !(yyjson_get_num(x) >= 1) || !(yyjson_get_num(x) <= 1e6)) {
                return fail("a count is a number from 1");
            }
            list.emplace_back(yyjson_get_str(key), yyjson_get_len(key));
            counts.push_back(number_text(x));
        }
    } else if (yyjson_is_arr(v)) {
        yyjson_arr_foreach(v, i, n, x) {
            if (!one(x)) {
                return false;
            }
        }
    } else if (!one(v)) {
        return false;
    }
    if (list.size() > f.most) {
        return fail(std::format("at most {}", f.most).c_str());
    }
    if (list.size() == 1 && list.front().empty()) {
        return true; // "" clears it
    }
    to = board::literal(list, !number, f.most > 1);
    if (!f.count.empty() && std::any_of(counts.begin(), counts.end(), [](auto& c) { return c != "1"; })) {
        (*out)[f.count] = board::literal(counts, false, f.most > 1);
    }
    return true;
}

bool text_change(yyjson_val* v, const char* name, const std::string& key, Changes* out, std::string* error) {
    yyjson_val* x = params::get(v, name);
    if (!x) {
        return true;
    }
    if (key.empty()) {
        *error = std::format("this board has no '{}'", name);
        return false;
    }
    if (!yyjson_is_str(x) || yyjson_get_len(x) > board::kMaxText) {
        *error = std::format("'{}' must be a string", name);
        return false;
    }
    const std::string text(yyjson_get_str(x), yyjson_get_len(x));
    (*out)[key] = text.empty() ? std::nullopt : std::optional<std::string>(board::literal(text));
    return true;
}

bool flag_change(yyjson_val* v, const char* name, const std::string& key, Changes* out, std::string* error) {
    yyjson_val* x = params::get(v, name);
    if (x && (key.empty() || !yyjson_is_bool(x))) {
        *error = key.empty() ? std::format("this board has no '{}'", name)
                             : std::format("'{}' must be true or false", name);
        return false;
    }
    if (x) {
        (*out)[key] = yyjson_get_bool(x) ? std::optional<std::string>("1") : std::nullopt;
    }
    return true;
}

// One above the highest of the group.
std::string next_order(const std::vector<Row>& list, const std::string& order, const std::string& group_key,
                       const std::string& group) {
    f32 most = 0;
    for (const Row& r : list) {
        most = group_key.empty() || r.get(group_key) == group ? std::max(most, r.number(order)) : most;
    }
    return std::format("{}", static_cast<i64>(most) + 1);
}

bool get_id(yyjson_val* v, const Content& c, bool group, std::string* id, std::string* error) {
    std::string_view text;
    if (!params::get_str(v, "id", &text, error, false)) {
        return false;
    }
    *id = text.empty() ? board::free_id(c, group, group ? "group" : "row") : std::string(text);
    return true;
}

bool edit_group(const Setup& s, Content* c, yyjson_val* v, std::vector<std::string>* created,
                std::string* error) {
    std::string id;
    std::string_view rename;
    Changes to;
    if (!check_keys(v, {"id", "rename", "title", "text", "icon", "heading", "order"}, error) ||
        !get_id(v, *c, true, &id, error) || !params::get_str(v, "rename", &rename, error, false) ||
        !text_change(v, "title", s.group.title, &to, error) ||
        !text_change(v, "text", s.group.text, &to, error) ||
        !text_change(v, "icon", s.group.icon, &to, error) ||
        !text_change(v, "heading", s.group.heading, &to, error)) {
        return false;
    }
    if (yyjson_val* order = params::get(v, "order")) {
        if (s.group.order.empty() || !yyjson_is_num(order)) {
            *error = "'order' must be a number, if the groups of this board have an order";
            return false;
        }
        to[s.group.order] = number_text(order);
    }
    if (!c->find_group(id)) {
        if (!to.contains(s.group.title)) {
            *error = std::format("there is no group '{}'; a new one needs a title", id);
            return false;
        }
        if (!s.group.order.empty() && !to.contains(s.group.order)) {
            to[s.group.order] = next_order(c->groups, s.group.order, {}, {});
        }
        created->push_back(id);
    }
    const auto file = std::find_if(c->files.begin(), c->files.end(), [](auto& f) { return f.groups; });
    return board::edit(c, true, id, to, file == c->files.end() ? "main.toml" : std::string(file->name),
                       error) &&
           (rename.empty() || board::rename(s, c, true, id, std::string(rename), error));
}

bool edit_row(const Setup& s, Content* c, yyjson_val* v, bool ai, std::vector<std::string>* created,
              std::string* error) {
    const Keys& k = s.row;
    std::string id;
    std::string_view rename, group;
    Changes to;
    if (!check_keys(v,
                    {"id", "rename", "title", "text", "icon", "group", "pos", "after", "add_after",
                     "remove_after", "any", "optional", "hidden", "draft", "order", "fields"},
                    error) ||
        !get_id(v, *c, false, &id, error) || !params::get_str(v, "rename", &rename, error, false) ||
        !params::get_str(v, "group", &group, error, false) || !text_change(v, "title", k.title, &to, error) ||
        !text_change(v, "text", k.text, &to, error) || !text_change(v, "icon", k.icon, &to, error) ||
        !text_change(v, "group", k.group, &to, error) || !flag_change(v, "any", k.any, &to, error) ||
        !flag_change(v, "optional", k.optional, &to, error) ||
        !flag_change(v, "hidden", k.hidden, &to, error) || !flag_change(v, "draft", k.draft, &to, error)) {
        return false;
    }
    const Row* old = c->find(id);
    const bool fresh = old == nullptr;
    if (!group.empty() && !c->find_group(group)) {
        *error = std::format("there is no group '{}'", group);
        return false;
    }
    if (ai && old && !k.draft.empty() && old->flag(k.draft) && to.contains(k.draft) && !to[k.draft]) {
        *error = "a draft is accepted by a person (in the editor), not by an agent";
        return false;
    }
    std::vector<std::string> after = old ? old->all(k.after) : std::vector<std::string>(), list;
    if (yyjson_val* x = params::get(v, "after"); x && !strings(x, "after", &after, error)) {
        return false;
    }
    if (!strings(params::get(v, "add_after"), "add_after", &list, error)) {
        return false;
    }
    for (std::string& a : list) {
        if (std::find(after.begin(), after.end(), a) == after.end()) {
            after.push_back(std::move(a));
        }
    }
    if (!strings(params::get(v, "remove_after"), "remove_after", &list, error)) {
        return false;
    }
    for (const std::string& a : list) {
        std::erase(after, a);
    }
    if (!(old ? old->all(k.after) == after : after.empty())) {
        if (k.after_most != 0 && after.size() > k.after_most) {
            *error = std::format("comes after at most {} others", k.after_most);
            return false;
        }
        to[k.after] = after.empty() ? std::nullopt : std::optional(board::literal(after, true, true));
    }
    if (yyjson_val* fields = params::get(v, "fields")) {
        if (!yyjson_is_obj(fields)) {
            *error = "'fields' must be an object";
            return false;
        }
        usize i, n;
        yyjson_val *key, *x;
        yyjson_obj_foreach(fields, i, n, key, x) {
            const Field* f = s.find(yyjson_get_str(key));
            if (!f) {
                *error = std::format("there is no field '{}' (board.info lists them)", yyjson_get_str(key));
                return false;
            }
            if (!field_change(*f, x, &to, error)) {
                return false;
            }
        }
    }
    yyjson_val* order = params::get(v, "order");
    if (order && (k.order.empty() || !yyjson_is_num(order))) {
        *error = "'order' must be a number, if the rows of this board have an order";
        return false;
    }
    if (order) {
        to[k.order] = number_text(order);
    }
    std::optional<std::pair<f32, f32>> pos;
    if (yyjson_val* at = params::get(v, "pos")) {
        yyjson_val *x = yyjson_arr_get(at, 0), *y = yyjson_arr_get(at, 1);
        if (yyjson_arr_size(at) != 2 || !yyjson_is_num(x) || !yyjson_is_num(y) ||
            !(std::abs(yyjson_get_num(x)) <= 1e5) || !(std::abs(yyjson_get_num(y)) <= 1e5)) {
            *error = "'pos' must be [x, y] on the map, y grows downwards";
            return false;
        }
        pos.emplace(static_cast<f32>(yyjson_get_num(x)), static_cast<f32>(yyjson_get_num(y)));
    }
    std::string file;
    if (fresh) {
        if (!to.contains(k.title) || group.empty()) {
            *error = std::format("there is no row '{}'; a new one needs a title and a group", id);
            return false;
        }
        const std::string in(group);
        pos = pos ? pos : board::free_place(s, *c, in, after);
        if (!k.order.empty() && !order) {
            to[k.order] = next_order(c->rows, k.order, k.group, in);
        }
        if (ai && !k.draft.empty()) {
            to[k.draft] = "1";
        }
        file = in + ".toml"; // or where its neighbours are
        for (const Row& r : c->rows) {
            file = r.get(k.group) == in ? c->files[r.file].name : file;
        }
        created->push_back(id);
    }
    if (pos) { // half steps are enough, and the text stays short
        const auto one = [](f32 x) { return std::format("{:.2f}", std::round(x * 4) / 4 + 0.0f); };
        const auto trim = [](std::string t) { return t.ends_with('0') ? t.substr(0, t.size() - 1) : t; };
        to[k.pos] = "[" + trim(one(pos->first)) + ", " + trim(one(pos->second)) + "]";
    }
    return board::edit(c, false, id, to, file, error) &&
           (rename.empty() || board::rename(s, c, false, id, std::string(rename), error));
}

VfResult board_set(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"rows", "groups"}, error))
        return VF_ERR_INVALID_ARG;
    yyjson_val *rows = params::get(p, "rows"), *groups = params::get(p, "groups");
    if ((rows && !yyjson_is_arr(rows)) || (groups && !yyjson_is_arr(groups))) {
        *error = "'rows' and 'groups' are arrays of objects";
        return VF_ERR_INVALID_ARG;
    }
    if (!get_open(e, error))
        return VF_ERR_VALIDATION;
    Content next = e.board.content;
    const Setup& s = e.board.setup;
    std::vector<std::string> created;
    for (yyjson_val* list : {groups, rows}) {
        usize i, n;
        yyjson_val* v;
        yyjson_arr_foreach(list, i, n, v) {
            error->clear();
            if (!yyjson_is_obj(v) || !(list == groups ? edit_group(s, &next, v, &created, error)
                                                      : edit_row(s, &next, v, from_ai(e), &created, error))) {
                *error = std::format("{}[{}]: {}", list == groups ? "groups" : "rows", i,
                                     error->empty() ? "not an object" : *error);
                return VF_ERR_INVALID_ARG;
            }
        }
    }
    for (const Row& r : next.rows) { // rows of one call may name each other in any order
        for (const std::string& a : r.all(s.row.after)) {
            if (const Row* was = e.board.content.find(r.id);
                !next.find(a) && !(was && was->all(s.row.after) == r.all(s.row.after))) {
                *error = std::format("'{}' comes after '{}', which does not exist", r.id, a);
                return VF_ERR_INVALID_ARG;
            }
        }
    }
    return commit_board(e, std::move(next), error) ? done(e, out, &created) : VF_ERR_VALIDATION;
}

VfResult board_remove(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::vector<std::string> rows, groups;
    if (!check_keys(p, {"rows", "groups"}, error) || !strings(params::get(p, "rows"), "rows", &rows, error) ||
        !strings(params::get(p, "groups"), "groups", &groups, error))
        return VF_ERR_INVALID_ARG;
    if (!get_open(e, error))
        return VF_ERR_VALIDATION;
    Content next = e.board.content;
    const Keys& k = e.board.setup.row;
    for (const std::string& g : groups) {
        for (const Row& r : next.rows) {
            if (r.get(k.group) == g && std::find(rows.begin(), rows.end(), r.id) == rows.end()) {
                rows.push_back(r.id);
            }
        }
        if (!board::remove(&next, true, g, error))
            return VF_ERR_NOT_FOUND;
    }
    for (const std::string& id : rows) {
        if (!board::remove(&next, false, id, error))
            return VF_ERR_NOT_FOUND;
    }
    std::vector<std::pair<std::string, std::vector<std::string>>> links;
    for (const Row& r : next.rows) {
        std::vector<std::string> after = r.all(k.after);
        if (std::erase_if(after,
                          [&](auto& a) { return std::find(rows.begin(), rows.end(), a) != rows.end(); })) {
            links.emplace_back(r.id, std::move(after));
        }
    }
    for (const auto& [id, after] : links) {
        const std::optional<std::string> to =
            after.empty() ? std::nullopt : std::optional(board::literal(after, true, true));
        if (!board::edit(&next, false, id, {{k.after, to}}, {}, error))
            return VF_ERR_VALIDATION;
    }
    return commit_board(e, std::move(next), error) ? done(e, out) : VF_ERR_VALIDATION;
}

VfResult board_accept(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::vector<std::string> rows;
    std::string_view group;
    if (!check_keys(p, {"rows", "group"}, error) || !params::get_str(p, "group", &group, error, false) ||
        !strings(params::get(p, "rows"), "rows", &rows, error))
        return VF_ERR_INVALID_ARG;
    if (!get_open(e, error))
        return VF_ERR_VALIDATION;
    const Keys& k = e.board.setup.row;
    if (from_ai(e) || k.draft.empty()) {
        *error =
            k.draft.empty() ? "this board has no drafts" : "drafts are accepted by a person, not by an agent";
        return VF_ERR_VALIDATION;
    }
    Content next = e.board.content;
    for (const Row& r : e.board.content.rows) {
        if (r.flag(k.draft) &&
            ((!group.empty() && r.get(k.group) == group) ||
             std::find(rows.begin(), rows.end(), r.id) != rows.end()) &&
            !board::edit(&next, false, r.id, {{k.draft, std::nullopt}}, {}, error))
            return VF_ERR_VALIDATION;
    }
    return commit_board(e, std::move(next), error) ? done(e, out) : VF_ERR_VALIDATION;
}

VfResult board_check(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error))
        return VF_ERR_INVALID_ARG;
    if (!get_open(e, error))
        return VF_ERR_VALIDATION;
    out.begin_object();
    out.key("count");
    out.u64(e.board.problems.size());
    out.key("problems");
    out.begin_array();
    for (const board::Problem& one : e.board.problems) {
        out.begin_object();
        out.key("row");
        out.string(one.row);
        out.key("problem");
        out.string(one.text());
        out.end_object();
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

VfResult history(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error, bool forward) {
    if (!check_keys(p, {}, error))
        return VF_ERR_INVALID_ARG;
    return get_open(e, error) && undo_board(e, forward, error) ? done(e, out) : VF_ERR_VALIDATION;
}
VfResult board_undo(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    return history(e, p, out, error, false);
}
VfResult board_redo(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    return history(e, p, out, error, true);
}

VfResult board_show(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    bool show = true;
    std::string_view row, group;
    if (!check_keys(p, {"show", "row", "group"}, error) || !params::get_bool(p, "show", true, &show, error) ||
        !params::get_str(p, "row", &row, error, false) || !params::get_str(p, "group", &group, error, false))
        return VF_ERR_INVALID_ARG;
    if (!row.empty() || !group.empty()) {
        if (!get_open(e, error))
            return VF_ERR_VALIDATION;
        if (row.empty() ? !e.board.content.find_group(group) : !e.board.content.find(row)) {
            *error = std::format("there is no '{}' (board.info lists them)", row.empty() ? group : row);
            return VF_ERR_NOT_FOUND;
        }
        e.board.focus = row.empty() ? "group/" + std::string(group) : "row/" + std::string(row);
    }
    e.board.shown = show;
    if (show) { // one page at a time
        e.plan.shown = e.wiki.shown = e.stages.shown = false;
    }
    out.begin_object();
    out.key("shown");
    out.boolean(show);
    out.key("path");
    out.string(e.board.path);
    out.end_object();
    return VF_OK;
}

} // namespace

#define VF_B_STRINGS R"({"type":"array","items":{"type":"string"}})"

void register_board_commands(VfEngine& e) {
    constexpr u32 kAi = VF_CMD_FLAG_AI_EXPOSED;
    constexpr const char* kNone = R"({"type":"object","properties":{},"additionalProperties":false})";
    const NativeCommandDesc list[] = {
        {"board.open", CmdKind::Command, kAi,
         "Opens a board (*.vfboard.toml): rows of the game's content, such as quests, as cards on a map per "
         "group with arrows to what they open. The file says where the content is; edits go into the files "
         "the "
         "game reads.",
         R"({"type":"object","properties":{"path":{"type":"string"}},"required":["path"],"additionalProperties":false})",
         board_open},
        {"board.info", CmdKind::Query, kAi,
         "The board in short: groups, the fields a row may have and a line per row (of one group). board.get "
         "tells everything about some of them.",
         R"({"type":"object","properties":{"group":{"type":"string"}},"additionalProperties":false})",
         board_info},
        {"board.get", CmdKind::Query, kAi,
         "Everything about some rows or a whole group: text, place, fields, what they open, what is wrong.",
         R"({"type":"object","properties":{"rows":)" VF_B_STRINGS
         R"(,"group":{"type":"string"}},"additionalProperties":false})",
         board_get},
        {"board.set", CmdKind::Command, kAi,
         "Adds and changes groups and rows, all as one undo step; an error changes nothing. Only given "
         "values "
         "change. A new row needs a title and a group; without pos it is placed right of what it comes "
         "after. "
         "fields: {field: value, list, {id: count} for counted ones, or null}. A new row of an agent is a "
         "draft until a person accepts it. rename: another id, links follow (a game may keep progress by "
         "id).",
         R"({"type":"object","properties":{"groups":{"type":"array","items":{"type":"object","properties":{"id":{"type":"string"},"rename":{"type":"string"},"title":{"type":"string"},"text":{"type":"string"},"icon":{"type":"string"},"heading":{"type":"string","description":"the groups stand under it"},"order":{"type":"number"}},"additionalProperties":false}},"rows":{"type":"array","items":{"type":"object","properties":{"id":{"type":"string","description":"a-z, 0-9, _"},"rename":{"type":"string"},"title":{"type":"string"},"text":{"type":"string"},"icon":{"type":"string"},"group":{"type":"string"},"pos":{"type":"array","items":{"type":"number"},"description":"[x, y], cards are 1 wide, y grows downwards"},"after":)" VF_B_STRINGS
         R"(,"add_after":)" VF_B_STRINGS R"(,"remove_after":)" VF_B_STRINGS
         R"(,"any":{"type":"boolean","description":"one of after is enough"},"optional":{"type":"boolean"},"hidden":{"type":"boolean"},"draft":{"type":"boolean"},"order":{"type":"number"},"fields":{"type":"object"}},"additionalProperties":false}}},"additionalProperties":false})",
         board_set},
        {"board.remove", CmdKind::Command, kAi,
         "Removes rows with the arrows to them, and groups with their rows. One undo step.",
         R"({"type":"object","properties":{"rows":)" VF_B_STRINGS R"(,"groups":)" VF_B_STRINGS
         R"(},"additionalProperties":false})",
         board_remove},
        {"board.accept", CmdKind::Command, kAi,
         "Takes drafts, rows or all of a group, into the game. Only a person may: refused for agents.",
         R"({"type":"object","properties":{"rows":)" VF_B_STRINGS
         R"(,"group":{"type":"string"}},"additionalProperties":false})",
         board_accept},
        {"board.check", CmdKind::Query, kAi,
         "What is wrong: rows that never open, without tasks, with things the game does not have or nobody "
         "can make, two in one place.",
         kNone, board_check},
        {"board.undo", CmdKind::Command, kAi, "Undoes the last change of the board.", kNone, board_undo},
        {"board.redo", CmdKind::Command, kAi, "Repeats what board.undo took back.", kNone, board_redo},
        {"board.show", CmdKind::Control, kAi,
         "Shows the page of the board in the editor window, or with show = false the viewport again. row or "
         "group: what to go to.",
         R"({"type":"object","properties":{"show":{"type":"boolean","default":true},"row":{"type":"string"},"group":{"type":"string"}},"additionalProperties":false})",
         board_show},
    };
    for (const NativeCommandDesc& d : list) {
        e.commands.add_native(d);
    }
}

} // namespace vf
