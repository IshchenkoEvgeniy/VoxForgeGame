#include "stages/stages.h"

#include "blocks/toml_read.h"
#include "board/board.h"
#include "wiki/wiki.h"

#include <algorithm>
#include <charconv>
#include <set>

namespace vf::stages {
namespace {

f64 number(const std::vector<std::string>& v, f64 none) {
    f64 out = none;
    if (!v.empty()) {
        (void)std::from_chars(v[0].data(), v[0].data() + v[0].size(), out);
    }
    return out;
}

// Of the content, or what people wrote.
std::vector<std::string> values(const wiki::Row& r, const std::string& key) {
    if (key.empty()) {
        return {};
    }
    std::vector<std::string> out = r.data ? r.data->get_all(key) : std::vector<std::string>();
    if (out.empty() && r.entry) {
        const auto it = r.entry->fields.find(key);
        out = it == r.entry->fields.end() ? out : it->second;
    }
    for (std::string& v : out) {
        v = std::string(wiki::value_id(v));
    }
    return out;
}

void write_list(std::string& out, const char* key, const std::vector<std::string>& list) {
    if (!list.empty()) {
        out += std::format("{} = {}\n", key, board::literal(list, true, true));
    }
}
void write_text(std::string& out, const char* key, const std::string& text) {
    if (!text.empty()) {
        out += std::format("{} = {}\n", key, board::literal(text));
    }
}

// One way to one thing: every group of `needs` has to have one that can be got.
struct Rule {
    std::string gives, how;
    std::vector<std::vector<std::string>> needs; // things
    std::vector<std::string> quests;             // any of these opens the recipe
    u32 from = 0;                                // not before this stage
};

} // namespace

const Stage* Stages::find(std::string_view id) const {
    const auto it = std::find_if(list.begin(), list.end(), [&](const Stage& s) { return s.id == id; });
    return it == list.end() ? nullptr : &*it;
}

std::string Problem::text() const {
    std::string out = what;
    for (const std::string* s : {&about, &where}) {
        const usize at = out.find("{}");
        if (at != std::string::npos) {
            out.replace(at, 2, *s);
        }
    }
    return out;
}

bool validate(const Stages& s, std::string* error) {
    std::set<std::string_view> ids;
    for (const Stage& g : s.list) {
        if (!board::valid_id(g.id) || !ids.insert(g.id).second) {
            *error = std::format("stage '{}': an id is made of a-z, 0-9 and _ and is used once", g.id);
            return false;
        }
        if (g.title.empty() || g.title.size() > 400 || g.goal.size() > 4000 ||
            g.start.size() + g.things.size() + g.enemies.size() > kMaxList) {
            *error =
                std::format("stage '{}': needs a title of up to 400 bytes, a goal of up to 4000, at most {} "
                            "things",
                            g.id, kMaxList);
            return false;
        }
    }
    if (s.list.size() > kMaxStages) {
        *error = std::format("at most {} stages", kMaxStages);
        return false;
    }
    return true;
}

bool parse_stages(std::string_view text, std::string_view path, Stages* out, std::string* error) {
    const toml::parse_result parsed = toml::parse(text, path);
    if (!parsed) {
        *error = std::format("{}:{}: TOML syntax error: {}", path, parsed.error().source().begin.line,
                             parsed.error().description());
        return false;
    }
    blocks::TomlReader r(path, error);
    const toml::table& root = parsed.table();
    Stages s;
    i32 format = 0;
    r.keys(root, {"format", "title", "wiki", "board", "things", "enemies", "way", "stage"});
    r.integer(root, "format", 1, 1, &format);
    r.str(root, "title", &s.title);
    r.str(root, "wiki", &s.setup.wiki);
    r.str(root, "board", &s.setup.board);
    const toml::table* things = root["things"].as_table();
    if (r.ok() && (format != 1 || s.setup.wiki.empty() || !things)) {
        return r.fail(root, "'format = 1', 'wiki' and the table [things] are needed");
    }
    if (!r.ok()) {
        return false;
    }
    r.keys(*things, {"section", "tool", "level", "tags", "places"});
    r.str(*things, "section", &s.setup.things);
    r.str(*things, "tool", &s.setup.tool);
    r.str(*things, "level", &s.setup.level);
    r.str(*things, "tags", &s.setup.tags);
    r.str(*things, "places", &s.setup.places);
    if (const toml::table* t = root["enemies"].as_table()) {
        r.keys(*t, {"section", "gives"});
        r.str(*t, "section", &s.setup.enemies);
        r.str(*t, "gives", &s.setup.enemy_gives);
    }
    for (const char* name : {"way", "stage"}) {
        const toml::node* n = root.get(name);
        const toml::array* a = n ? n->as_array() : nullptr;
        if (n && (!a || !a->is_array_of_tables())) {
            return r.fail(*n, std::format("[[{}]] tables are needed", name));
        }
        for (usize i = 0; a && i < a->size(); ++i) {
            const toml::table& t = *a->get(i)->as_table();
            if (name[0] == 'w') {
                Way w;
                r.keys(t, {"section", "gives", "amount", "needs", "any", "at", "tool", "level", "groups"});
                r.str(t, "section", &w.section);
                r.str(t, "gives", &w.gives);
                r.str(t, "amount", &w.amount);
                r.str(t, "needs", &w.needs);
                r.str(t, "any", &w.any);
                r.str(t, "at", &w.at);
                r.str(t, "tool", &w.tool);
                r.str(t, "level", &w.level);
                r.strings(t, "groups", &w.groups);
                s.setup.ways.push_back(std::move(w));
            } else {
                Stage g;
                r.keys(t, {"id", "title", "goal", "start", "things", "enemies"});
                r.str(t, "id", &g.id);
                r.str(t, "title", &g.title);
                r.str(t, "goal", &g.goal);
                r.strings(t, "start", &g.start);
                r.strings(t, "things", &g.things);
                r.strings(t, "enemies", &g.enemies);
                s.list.push_back(std::move(g));
            }
        }
    }
    std::string why;
    if (r.ok() && !validate(s, &why)) {
        return r.fail(root, why);
    }
    if (!r.ok()) {
        return false;
    }
    *out = std::move(s);
    return true;
}

std::string stages_to_toml(const Stages& s) {
    std::string out =
        "# The stages of the game: open with `vfhost --editor <this file>` or stages.open\nformat = 1\n";
    write_text(out, "title", s.title);
    write_text(out, "wiki", s.setup.wiki);
    write_text(out, "board", s.setup.board);
    out += "\n[things]\n";
    write_text(out, "section", s.setup.things);
    write_text(out, "tool", s.setup.tool);
    write_text(out, "level", s.setup.level);
    write_text(out, "tags", s.setup.tags);
    write_text(out, "places", s.setup.places);
    if (!s.setup.enemies.empty()) {
        out += "\n[enemies]\n";
        write_text(out, "section", s.setup.enemies);
        write_text(out, "gives", s.setup.enemy_gives);
    }
    for (const Way& w : s.setup.ways) {
        out += "\n[[way]]\n";
        write_text(out, "section", w.section);
        write_text(out, "gives", w.gives);
        write_text(out, "amount", w.amount);
        write_text(out, "needs", w.needs);
        write_text(out, "any", w.any);
        write_text(out, "at", w.at);
        write_text(out, "tool", w.tool);
        write_text(out, "level", w.level);
        write_list(out, "groups", w.groups);
    }
    for (const Stage& g : s.list) {
        out += "\n[[stage]]\n";
        write_text(out, "id", g.id);
        write_text(out, "title", g.title);
        write_text(out, "goal", g.goal);
        write_list(out, "start", g.start);
        write_list(out, "things", g.things);
        write_list(out, "enemies", g.enemies);
    }
    return out;
}

Result compute(const Stages& s, const wiki::Wiki& w, const wiki::Index& x, const board::Setup* bs,
               const board::Content* bc) {
    const Setup& set = s.setup;
    Result out;
    std::map<std::string, std::vector<std::string>, std::less<>> tagged, placed_by;
    std::vector<std::pair<std::string, f64>> tools; // tool + "/" + thing, level
    for (const wiki::Row& r : x.rows) {
        if (r.section->id != set.things || !r.data) {
            continue;
        }
        const std::string id(r.id);
        out.things.emplace(id, Thing{});
        for (const std::string& v : values(r, set.tags)) {
            tagged[v].push_back(id);
        }
        for (const std::string& v : values(r, set.places)) {
            placed_by[v].push_back(id);
        }
        for (const std::string& v : values(r, set.tool)) {
            tools.emplace_back(v + "/" + id, number(values(r, set.level), 0));
        }
    }
    // The things a value means: itself, or what places the block of that name.
    const auto things_of = [&](const std::string& id) {
        const auto it = placed_by.find(id);
        return out.things.contains(id) ? std::vector<std::string>{id}
               : it != placed_by.end() ? it->second
                                       : std::vector<std::string>();
    };

    std::map<std::string, std::vector<std::string>> locked; // "section/row" -> quests that open it
    if (bs && bc) {
        for (const board::Field& f : bs->fields) {
            const bool way = std::any_of(set.ways.begin(), set.ways.end(), [&](const Way& y) {
                return y.section == f.to && f.to != set.things;
            });
            for (const board::Row& q : bc->rows) {
                for (const std::string& v : way && !f.task ? q.all(f.id) : std::vector<std::string>()) {
                    if (f.kind == board::Kind::Link && !(!bs->row.draft.empty() && q.flag(bs->row.draft))) {
                        locked[f.to + "/" + std::string(wiki::value_id(v))].push_back(q.id);
                    }
                }
            }
        }
    }

    std::vector<Rule> rules;
    for (const Way& y : set.ways) {
        for (const wiki::Row& r : x.rows) {
            if (r.section->id != y.section || !r.data ||
                (!y.amount.empty() && number(values(r, y.amount), 1) == 0) ||
                (!y.groups.empty() &&
                 (r.group < 0 ||
                  std::find(y.groups.begin(), y.groups.end(),
                            r.section->groups[static_cast<usize>(r.group)].id) == y.groups.end()))) {
                continue;
            }
            Rule one;
            one.how = r.key();
            for (const std::string& n : values(r, y.needs)) {
                one.needs.push_back(things_of(n));
            }
            for (const std::string& t : values(r, y.any)) {
                one.needs.push_back(tagged[t]);
            }
            for (const std::string& t : values(r, y.at)) {
                one.needs.push_back(things_of(t));
            }
            const f64 level = number(values(r, y.level), 0);
            if (level > 0) {
                std::vector<std::string> fit;
                for (const std::string& kind : values(r, y.tool)) {
                    for (const auto& [name, l] : tools) {
                        if (l >= level && name.starts_with(kind + "/")) {
                            fit.push_back(name.substr(kind.size() + 1));
                        }
                    }
                }
                one.needs.push_back(std::move(fit));
            }
            const auto lock = locked.find(one.how);
            one.quests = lock == locked.end() ? std::vector<std::string>() : lock->second;
            std::vector<std::string> gives = values(r, y.gives);
            if (gives.empty()) {
                gives = things_of(std::string(r.id));
            }
            for (const std::string& g : gives) {
                for (const std::string& t : things_of(g)) {
                    one.gives = t;
                    rules.push_back(one);
                }
            }
        }
    }
    std::map<std::string, u32, std::less<>> begins; // a thing -> the stage that begins with it
    for (u32 i = 0; i < s.list.size(); ++i) {
        for (const std::string& t : s.list[i].start) {
            begins.emplace(t, i);
        }
        for (const std::string& e : s.list[i].enemies) {
            const wiki::Row* r = x.find(set.enemies + "/" + e);
            for (const std::string& v : r ? values(*r, set.enemy_gives) : std::vector<std::string>()) {
                for (const std::string& t : things_of(v)) {
                    rules.push_back({t, r->key(), {}, {}, i});
                }
            }
        }
    }

    // From "never" down until nothing gets earlier.
    const auto quest_at = [&](const std::string& id) {
        const auto it = out.quests.find(id);
        return it == out.quests.end() ? kNever : it->second;
    };
    const auto task_at = [&](const board::Row& q) { // what its tasks ask for
        u32 at = 0;
        for (const board::Field& f : bs->fields) {
            for (const std::string& v : f.task ? q.all(f.id) : std::vector<std::string>()) {
                std::vector<std::string> any;
                if (f.kind == board::Kind::Link && f.to == set.things) {
                    any = things_of(std::string(wiki::value_id(v)));
                } else if (f.kind == board::Kind::Value && f.to == set.things + "/" + set.tags) {
                    any = tagged[v];
                } else {
                    continue;
                }
                u32 best = kNever;
                for (const std::string& t : any) {
                    best = std::min(best, out.things[t].stage);
                }
                at = std::max(at, best);
            }
        }
        return at;
    };
    for (bool again = true; again;) {
        again = false;
        for (const Rule& r : rules) {
            u32 at = r.from;
            std::vector<std::string> used;
            for (const std::vector<std::string>& any : r.needs) {
                u32 best = kNever;
                const std::string* chosen = nullptr;
                for (const std::string& t : any) {
                    const u32 one = out.things.find(t)->second.stage;
                    chosen = one < best ? &t : chosen;
                    best = std::min(best, one);
                }
                at = std::max(at, best);
                if (chosen && std::find(used.begin(), used.end(), *chosen) == used.end()) {
                    used.push_back(*chosen);
                }
            }
            if (!r.quests.empty()) {
                const auto first = std::min_element(
                    r.quests.begin(), r.quests.end(),
                    [&](const std::string& a, const std::string& b) { return quest_at(a) < quest_at(b); });
                at = std::max(at, quest_at(*first));
                used.push_back("quest " + *first);
            }
            Thing& t = out.things.find(r.gives)->second;
            if (at < t.natural) {
                const auto key = begins.find(r.gives);
                t.natural = at;
                t.stage = key == begins.end() ? at : std::max(at, key->second);
                t.how = r.how;
                t.needs = std::move(used);
                again = true;
            }
        }
        for (usize i = 0; bs && bc && i < bc->rows.size(); ++i) {
            const board::Row& q = bc->rows[i];
            if (!bs->row.draft.empty() && q.flag(bs->row.draft)) {
                continue;
            }
            const std::vector<std::string>& after = q.all(bs->row.after);
            const bool any = !bs->row.any.empty() && q.flag(bs->row.any) && !after.empty();
            u32 at = any ? kNever : 0;
            for (const std::string& a : after) {
                at = any ? std::min(at, quest_at(a)) : std::max(at, quest_at(a));
            }
            at = std::max(at, task_at(q));
            if (at < quest_at(q.id)) {
                out.quests[q.id] = at;
                again = true;
            }
        }
    }

    // ---- what is wrong ----
    const auto title = [&](const std::string& id) {
        const wiki::Row* r = x.find(set.things + "/" + id);
        return r ? r->title : id;
    };
    const auto say = [&](u32 stage, bool hole, const char* what, std::string about = {},
                         std::string where = {}, std::string entry = {}) {
        out.problems.push_back({stage, hole, what, std::move(about), std::move(where), std::move(entry)});
    };
    for (u32 i = 0; i < s.list.size(); ++i) {
        const Stage& g = s.list[i];
        for (const bool start : {true, false}) {
            for (const std::string& id : start ? g.start : g.things) {
                const std::string key = set.things + "/" + id;
                const auto it = out.things.find(id);
                if (it == out.things.end()) {
                    if (x.find(key)) {
                        say(i, true, "'{}' is not in the game yet", title(id), {}, key);
                    } else {
                        say(i, false, "there is no '{}'", id);
                    }
                    continue;
                }
                const Thing& t = it->second;
                // What a stage begins with is made on the stage before it.
                const u32 at = start || begins.contains(id) ? t.natural : t.stage;
                const u32 low = start && i > 0 ? i - 1 : i;
                if (at == kNever) {
                    say(i, false, "'{}' cannot be got at all", title(id), {}, key);
                } else if (at < low) {
                    say(i, false, "'{}' can be got too early: on the stage '{}'", title(id), s.list[at].title,
                        key);
                } else if (at > i) {
                    say(i, false, "'{}' can be got only later: on the stage '{}'", title(id),
                        s.list[at].title, key);
                }
            }
        }
        for (const std::string& e : g.enemies) {
            const wiki::Row* r = x.find(set.enemies + "/" + e);
            if (!r) {
                say(i, false, "there is no '{}'", e);
            } else if (r->status != wiki::Status::InGame) {
                say(i, true, "'{}' is not in the game yet", r->title, {}, r->key());
            }
        }
        if (g.goal.empty()) {
            say(i, true, "has no goal");
        }
        if (std::none_of(out.things.begin(), out.things.end(),
                         [&](auto& t) { return t.second.stage == i; })) {
            say(i, true, "nothing new can be got on it");
        }
        if (g.enemies.empty() && !set.enemies.empty()) {
            say(i, true, "has no new enemies");
        }
        if (bs &&
            std::none_of(out.quests.begin(), out.quests.end(), [&](auto& q) { return q.second == i; })) {
            say(i, true, "has no quests");
        }
    }
    for (usize i = 0; bs && bc && i < bc->rows.size(); ++i) {
        const board::Row& q = bc->rows[i];
        const std::string name = q.get(bs->row.title), key = "quest/" + q.id;
        const auto it = out.quests.find(q.id);
        if (it == out.quests.end()) {
            if (bs->row.draft.empty() || !q.flag(bs->row.draft)) {
                say(kNever, false, "the quest '{}' cannot be done: it needs what cannot be got", name, {},
                    key);
            }
            continue;
        }
        const u32 at = it->second;
        for (const board::Field& f : bs->fields) {
            if (f.task || f.kind != board::Kind::Link || f.to != set.things) {
                continue;
            }
            for (const std::string& v : q.all(f.id)) {
                const auto t = out.things.find(wiki::value_id(v));
                if (t != out.things.end() && t->second.stage != kNever && t->second.stage > at) {
                    say(at, false, "the quest '{}' gives too early: {}", name, title(t->first), key);
                }
            }
        }
    }
    (void)w;
    return out;
}

} // namespace vf::stages
