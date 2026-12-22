#include "plan/plan.h"

#include "blocks/toml_read.h"
#include "core/json.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <optional>
#include <set>

namespace vf::plan {
namespace {

constexpr const char* kStatus[kStatusCount] = {"idea", "planned", "ready", "doing", "done"};
constexpr f32 kMaxCoord = 1e6f;
constexpr i32 kRow = 4; // cards of one level side by side

std::string quoted(std::string_view s) { // a JSON string is a TOML string
    std::string out;
    json_append_escaped(out, s);
    return out;
}

std::string number(f32 v) {
    return std::format("{}", static_cast<i64>(std::lround(v)));
}

bool read_pos(blocks::TomlReader& r, const toml::table& t, Card* c) {
    const toml::node* n = t.get("pos");
    if (!n) {
        return false;
    }
    const toml::array* a = n->as_array();
    f64 v[2] = {};
    for (usize i = 0; i < 2; ++i) {
        const toml::node* x = a && a->size() == 2 ? a->get(i) : nullptr;
        const auto f = x ? x->value<f64>() : std::optional<f64>();
        if (!f || !(std::abs(*f) <= static_cast<f64>(kMaxCoord))) {
            return r.fail(*n, "'pos' must be [x, y]");
        }
        v[i] = *f;
    }
    c->x = static_cast<f32>(v[0]);
    c->y = static_cast<f32>(v[1]);
    return true;
}

// How many cards of `members` have to be passed to get to each of them.
std::vector<i32> levels(const Plan& p, const std::vector<usize>& members) {
    std::map<std::string_view, usize> index;
    for (usize i = 0; i < members.size(); ++i) {
        index.emplace(p.cards[members[i]].id, i);
    }
    std::vector<i32> level(members.size(), 0);
    for (usize round = 0; round < members.size(); ++round) { // there are no cycles
        bool changed = false;
        for (usize i = 0; i < members.size(); ++i) {
            for (const std::string& a : p.cards[members[i]].after) {
                const auto it = index.find(a);
                if (it != index.end() && level[i] <= level[it->second]) {
                    level[i] = level[it->second] + 1;
                    changed = true;
                }
            }
        }
        if (!changed) {
            break;
        }
    }
    return level;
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

const Card* Plan::find(std::string_view id) const {
    const auto it = std::find_if(cards.begin(), cards.end(), [&](const Card& c) { return c.id == id; });
    return it == cards.end() ? nullptr : &*it;
}

const Group* Plan::find_group(std::string_view id) const {
    const auto it = std::find_if(groups.begin(), groups.end(), [&](const Group& g) { return g.id == id; });
    return it == groups.end() ? nullptr : &*it;
}

bool valid_id(std::string_view id) {
    return !id.empty() && id.size() <= 64 && std::all_of(id.begin(), id.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
               c == '_' || c == '.';
    });
}

bool validate(const Plan& p, std::string* error) {
    if (p.cards.size() > kMaxCards || p.groups.size() > kMaxCards) {
        *error = std::format("a plan has at most {} cards", kMaxCards);
        return false;
    }
    std::map<std::string_view, usize> index;
    for (const Group& g : p.groups) {
        if (!valid_id(g.id) || !index.emplace(g.id, 0).second) {
            *error =
                std::format("group '{}': an id is 1..64 of a-z, 0-9, '-', '_', '.', and used once", g.id);
            return false;
        }
    }
    index.clear();
    for (usize i = 0; i < p.cards.size(); ++i) {
        const Card& c = p.cards[i];
        if (!valid_id(c.id) || !index.emplace(c.id, i).second) {
            *error = std::format("card '{}': an id is 1..64 of a-z, 0-9, '-', '_', '.', and used once", c.id);
            return false;
        }
        if (c.title.empty() || c.title.size() > kMaxTitle * 2 || c.tasks.size() > kMaxTasks ||
            c.notes.size() > kMaxNotes) {
            *error = std::format("card '{}': needs a title of up to {} bytes, at most {} tasks and {} bytes "
                                 "of notes",
                                 c.id, kMaxTitle * 2, kMaxTasks, kMaxNotes);
            return false;
        }
        if (!c.group.empty() && !p.find_group(c.group)) {
            *error = std::format("card '{}': there is no group '{}'", c.id, c.group);
            return false;
        }
        std::set<std::string_view> texts;
        for (const Task& t : c.tasks) { // edits name a task by its text
            if (t.text.empty() || t.text.size() > 2000 || !texts.insert(t.text).second) {
                *error = std::format("card '{}': a task is 1..2000 bytes of text, not twice the same", c.id);
                return false;
            }
        }
    }
    // Kahn's algorithm: what is left over waits for itself.
    std::vector<u32> waits(p.cards.size(), 0);
    std::vector<std::vector<usize>> opens(p.cards.size());
    for (usize i = 0; i < p.cards.size(); ++i) {
        for (const std::string& a : p.cards[i].after) {
            const auto it = index.find(a);
            if (it == index.end()) {
                *error = std::format("card '{}': comes after '{}', which does not exist", p.cards[i].id, a);
                return false;
            }
            ++waits[i];
            opens[it->second].push_back(i);
        }
    }
    std::vector<usize> free;
    for (usize i = 0; i < waits.size(); ++i) {
        if (waits[i] == 0) {
            free.push_back(i);
        }
    }
    for (usize k = 0; k < free.size(); ++k) {
        for (const usize i : opens[free[k]]) {
            if (--waits[i] == 0) {
                free.push_back(i);
            }
        }
    }
    for (usize i = 0; i < waits.size() && free.size() < waits.size(); ++i) {
        if (waits[i] != 0) {
            *error = std::format("card '{}' would have to wait for itself: its arrows make a circle",
                                 p.cards[i].id);
            return false;
        }
    }
    return true;
}

bool parse_plan(std::string_view text, std::string_view path, Plan* out, std::string* error) {
    const toml::parse_result parsed = toml::parse(text, path);
    if (!parsed) {
        *error = std::format("{}:{}: TOML syntax error: {}", path, parsed.error().source().begin.line,
                             parsed.error().description());
        return false;
    }
    const toml::table& t = parsed.table();
    blocks::TomlReader r(path, error);
    i32 format = 1;
    Plan p;
    r.keys(t, {"format", "title", "group", "card"});
    r.integer(t, "format", 1, 1, &format);
    r.str(t, "title", &p.title);
    bool unplaced = false;
    for (const char* kind : {"group", "card"}) {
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
                p.groups.push_back(std::move(g));
                continue;
            }
            Card x;
            std::string status = "planned";
            std::vector<std::string> tasks;
            r.keys(*c, {"id", "title", "status", "foundation", "group", "pos", "after", "tasks", "notes"});
            r.str(*c, "id", &x.id);
            r.str(*c, "title", &x.title);
            r.str(*c, "status", &status);
            r.boolean(*c, "foundation", &x.foundation);
            r.str(*c, "group", &x.group);
            r.strings(*c, "after", &x.after);
            r.strings(*c, "tasks", &tasks);
            r.str(*c, "notes", &x.notes);
            unplaced = !read_pos(r, *c, &x) || unplaced;
            if (!parse_status(status, &x.status)) {
                return r.fail(*c->get("status"), "'status' is idea, planned, ready, doing or done");
            }
            for (const std::string& s : tasks) { // "[x] text", "[ ] text" or only the text
                const bool box = s.size() > 4 && s[0] == '[' && s[2] == ']' && s[3] == ' ' &&
                                 (s[1] == ' ' || s[1] == 'x' || s[1] == 'X');
                x.tasks.push_back({box ? s.substr(4) : s, box && s[1] != ' '});
            }
            p.cards.push_back(std::move(x));
        }
    }
    if (!r.ok()) {
        return false;
    }
    if (!validate(p, error)) {
        *error = std::format("{}: {}", path, *error);
        return false;
    }
    if (unplaced) { // written by hand without places
        layout(&p);
    }
    *out = std::move(p);
    return true;
}

std::string plan_to_toml(const Plan& p) {
    std::string s = "# Project plan: open with `vfhost --editor <this file>` or plan.open\nformat = 1\n";
    s += "title = " + quoted(p.title) + "\n";
    for (const Group& g : p.groups) {
        s += "\n[[group]]\nid = " + quoted(g.id) + "\ntitle = " + quoted(g.title) + "\n";
    }
    for (const Card& c : p.cards) {
        s += "\n[[card]]\nid = " + quoted(c.id) + "\ntitle = " + quoted(c.title) + "\n";
        s += std::format("status = \"{}\"\n", status_name(c.status));
        if (c.foundation) {
            s += "foundation = true\n";
        }
        if (!c.group.empty()) {
            s += "group = " + quoted(c.group) + "\n";
        }
        s += "pos = [" + number(c.x) + ", " + number(c.y) + "]\n";
        if (!c.after.empty()) {
            s += "after = [";
            for (usize i = 0; i < c.after.size(); ++i) {
                s += (i != 0 ? ", " : "") + quoted(c.after[i]);
            }
            s += "]\n";
        }
        if (!c.tasks.empty()) {
            s += "tasks = [\n";
            for (const Task& t : c.tasks) {
                s += "    " + quoted((t.done ? "[x] " : "[ ] ") + t.text) + ",\n";
            }
            s += "]\n";
        }
        if (!c.notes.empty()) {
            s += "notes = " + quoted(c.notes) + "\n";
        }
    }
    return s;
}

std::vector<const Card*> blockers(const Plan& p, const Card& c) {
    std::vector<const Card*> out;
    for (const std::string& a : c.after) {
        const Card* first = p.find(a);
        if (first && first->status != Status::Done) {
            out.push_back(first);
        }
    }
    return out;
}

void layout(Plan* p) {
    struct Block {
        std::string group;
        std::vector<usize> cards;
        i32 level = 0;
        f32 w = 0, h = 0;
    };
    std::vector<Block> blocks;
    for (const Group& g : p->groups) {
        blocks.push_back({g.id, {}, 0, 0, 0});
    }
    blocks.push_back({});
    std::map<std::string_view, usize> block_of; // by card
    for (usize i = 0; i < p->cards.size(); ++i) {
        const auto it = std::find_if(blocks.begin(), blocks.end(),
                                     [&](const Block& b) { return b.group == p->cards[i].group; });
        it->cards.push_back(i);
        block_of.emplace(p->cards[i].id, static_cast<usize>(it - blocks.begin()));
    }
    for (Block& b : blocks) {
        const std::vector<i32> level = levels(*p, b.cards);
        const i32 top = level.empty() ? -1 : *std::max_element(level.begin(), level.end());
        i32 row = 0;
        for (i32 l = 0; l <= top; ++l) {
            std::vector<usize> line;
            for (usize i = 0; i < b.cards.size(); ++i) {
                if (level[i] == l) {
                    line.push_back(b.cards[i]);
                }
            }
            // Under what they come after, as far as that is in the same block and already placed.
            std::map<usize, f32> want;
            for (usize i = 0; i < line.size(); ++i) {
                f32 sum = 0, n = 0;
                for (const std::string& a : p->cards[line[i]].after) {
                    if (block_of.at(a) == static_cast<usize>(&b - blocks.data())) {
                        sum += p->find(a)->x;
                        ++n;
                    }
                }
                want[line[i]] = n > 0 ? sum / n : static_cast<f32>(i) * kStepX;
            }
            std::stable_sort(line.begin(), line.end(), [&](usize x, usize y) { return want[x] < want[y]; });
            for (usize i = 0; i < line.size(); i += kRow, ++row) {
                const usize n = std::min<usize>(kRow, line.size() - i);
                for (usize k = 0; k < n; ++k) {
                    Card& c = p->cards[line[i + k]];
                    c.x = (static_cast<f32>(k) - static_cast<f32>(n - 1) / 2) * kStepX; // about 0
                    c.y = static_cast<f32>(-row) * kStepY;
                }
                b.w = std::max(b.w, static_cast<f32>(n - 1) * kStepX + kCardW);
            }
        }
        b.h = static_cast<f32>(std::max(row - 1, 0)) * kStepY + kCardH;
    }
    // A block stands above the earlier blocks that its cards wait for.
    i32 top = 0;
    for (usize i = 0; i < blocks.size(); ++i) {
        for (const usize c : blocks[i].cards) {
            for (const std::string& a : p->cards[c].after) {
                const usize other = block_of.at(a);
                if (other < i) {
                    blocks[i].level = std::max(blocks[i].level, blocks[other].level + 1);
                }
            }
        }
        top = std::max(top, blocks[i].level);
    }
    constexpr f32 kGap = 120;
    f32 bottom = 0;
    for (i32 l = 0; l <= top; ++l) {
        f32 width = -kGap, height = 0;
        for (const Block& b : blocks) {
            if (b.level == l && !b.cards.empty()) {
                width += b.w + kGap;
                height = std::max(height, b.h);
            }
        }
        f32 x = -width / 2;
        for (const Block& b : blocks) {
            if (b.level != l || b.cards.empty()) {
                continue;
            }
            for (const usize i : b.cards) {
                p->cards[i].x = std::round((p->cards[i].x + x + b.w / 2 - kCardW / 2) / 10) * 10;
                p->cards[i].y = std::round((p->cards[i].y + bottom) / 10) * 10;
            }
            x += b.w + kGap;
        }
        if (height > 0) {
            bottom -= height + kGap;
        }
    }
}

void place_new(const Plan& p, Card* c) {
    f32 x = 0, y = 0, n = 0;
    for (const std::string& a : c->after) {
        if (const Card* first = p.find(a)) {
            x += first->x;
            y = n > 0 ? std::min(y, first->y - kStepY) : first->y - kStepY;
            ++n;
        }
    }
    const auto near = [&](bool group) { // the lowest right corner of the cards there are
        f32 right = -1e9f, low = 0;
        for (const Card& o : p.cards) {
            if (!group || o.group == c->group) {
                right = std::max(right, o.x + kStepX);
                low = std::max(low, o.y);
            }
        }
        x = right < -1e8f ? 0 : right;
        y = low;
    };
    if (n > 0) {
        x = std::round(x / n / 10) * 10;
    } else if (!p.cards.empty()) {
        near(!c->group.empty() &&
             std::any_of(p.cards.begin(), p.cards.end(), [&](const Card& o) { return o.group == c->group; }));
    }
    const auto taken = [&] {
        return std::any_of(p.cards.begin(), p.cards.end(), [&](const Card& o) {
            return o.id != c->id && std::abs(o.x - x) < kCardW + 10 && std::abs(o.y - y) < kCardH + 10;
        });
    };
    for (usize i = 0; i < p.cards.size() && taken(); ++i) {
        x += kStepX;
    }
    c->x = x;
    c->y = y;
}

} // namespace vf::plan
