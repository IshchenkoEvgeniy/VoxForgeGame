#include "blocks/bench.h"

#include "blocks/toml_read.h"
#include "platform/platform.h"

#include <algorithm>
#include <map>
#include <set>

namespace vf::blocks {
namespace {

constexpr u32 kMaxSettleRounds = 64;
constexpr usize kMaxBoxesPerState = 64;

u64 mix(u64 h, u64 v) {
    return (h ^ v) * 0x100000001b3ull;
}

// ---- layouts ----

struct Piece {
    IVec3 at;
    const LoadedFamily* family;
    Cell cell;
};
struct Group {
    std::string name;
    std::vector<Piece> pieces;
    IVec3 size{1, 1, 1};
    void add(IVec3 at, const LoadedFamily* f, const BlockType* t, u32 state) {
        pieces.push_back({at, f, {t, state}});
        size = max3(size, at + IVec3{1, t->tall >= 0 ? 2 : 1, 1});
    }
};

const BlockType* full_block(const LoadedFamily& f) {
    for (const auto& t : f.blocks.types) {
        if (t->count() == 1 && t->states[0].full_faces == 0x3F) {
            return t.get();
        }
    }
    return nullptr;
}

bool has_rule(const BlockType& t, Rule::Kind k) {
    return std::any_of(t.rules.begin(), t.rules.end(), [&](const auto& r) { return r.kind == k; });
}

// States that no rule computes: every combination of the free properties.
Group free_states(const LoadedFamily* f, const BlockType* t) {
    Group g;
    const std::span<const Property> props = t->props();
    std::vector<bool> ruled(props.size(), false);
    for (const auto& r : t->rules) {
        for (const i32 p : {r.sides[0], r.sides[1], r.sides[2], r.sides[3], r.up}) {
            if (r.kind == Rule::Kind::ConnectSides && p >= 0) {
                ruled[static_cast<usize>(p)] = true;
            }
        }
        if (r.kind == Rule::Kind::InLine || r.kind == Rule::Kind::Pair) {
            ruled[static_cast<usize>(r.property)] = true;
        }
        if (r.kind == Rule::Kind::StairCorner) {
            ruled[static_cast<usize>(t->corner)] = true;
        }
    }
    std::vector<u32> states;
    const u32 def = default_state(props);
    for (u32 s = 0; s < t->count(); ++s) {
        bool keep = true;
        for (u32 p = 0; p < props.size(); ++p) {
            keep = keep && (!ruled[p] || state_value(props, s, p) == state_value(props, def, p));
        }
        if (keep) {
            states.push_back(s);
        }
    }
    const i32 cols = states.size() <= 4 ? 4 : 8;
    for (usize i = 0; i < states.size(); ++i) {
        const i32 n = static_cast<i32>(i);
        g.add({n % cols * 2, 0, n / cols * 2}, f, t, states[i]);
    }
    g.name = std::format("{}: {} state{}", t->name, states.size(), states.size() == 1 ? "" : "s");
    return g;
}

void connection_groups(const LoadedFamily* f, const BlockType* t, std::vector<Group>* out) {
    const u32 s = default_state(t->props());
    const std::pair<const char*, std::vector<IVec3>> plans[] = {
        {"line", {{0, 0, 0}, {1, 0, 0}, {2, 0, 0}}},
        {"corner", {{0, 0, 0}, {1, 0, 0}, {0, 0, 1}}},
        {"T", {{0, 0, 0}, {1, 0, 0}, {2, 0, 0}, {1, 0, 1}}},
        {"cross", {{1, 0, 0}, {0, 0, 1}, {1, 0, 1}, {2, 0, 1}, {1, 0, 2}}},
    };
    for (const auto& [name, cells] : plans) {
        Group g;
        g.name = std::format("{}: {}", t->name, name);
        for (const IVec3 c : cells) {
            g.add(c, f, t, s);
        }
        out->push_back(std::move(g));
    }
    if (const BlockType* block = full_block(*f)) {
        Group g;
        g.name = std::format("{}: at a full block", t->name);
        g.add({0, 0, 0}, f, block, 0);
        g.add({1, 0, 0}, f, t, s);
        g.add({2, 0, 0}, f, t, s);
        out->push_back(std::move(g));
        const bool wall =
            std::any_of(t->rules.begin(), t->rules.end(), [](const auto& r) { return r.up >= 0; });
        if (wall) { // sides rise to the block above
            Group u;
            u.name = std::format("{}: under blocks", t->name);
            for (i32 x = 0; x < 3; ++x) {
                u.add({x, 0, 0}, f, t, s);
                if (x < 2) {
                    u.add({x, 1, 0}, f, block, 0);
                }
            }
            out->push_back(std::move(u));
            Group two;
            two.name = std::format("{}: two high", t->name);
            for (i32 x = 0; x < 3; ++x) {
                two.add({x, 0, 0}, f, t, s);
                two.add({x, 1, 0}, f, t, s);
            }
            out->push_back(std::move(two));
        }
    }
    // Gates and other blocks that offer a tag this one connects to.
    for (const auto& o : f->blocks.types) {
        if (o.get() == t || o->facing < 0 || o->tags.empty()) {
            continue;
        }
        const bool wanted = std::any_of(t->rules.begin(), t->rules.end(), [&](const auto& r) {
            return r.kind == Rule::Kind::ConnectSides &&
                   std::any_of(o->tags.begin(), o->tags.end(), [&](u64 tag) {
                       return std::find(r.tags.begin(), r.tags.end(), tag) != r.tags.end();
                   });
        });
        if (!wanted) {
            continue;
        }
        Group g;
        g.name = std::format("{}: with {}", t->name, o->name);
        g.add({0, 0, 0}, f, t, s);
        g.add({1, 0, 0}, f, o.get(), default_state(o->props())); // facing north: its posts are east and west
        g.add({2, 0, 0}, f, t, s);
        out->push_back(std::move(g));
    }
}

// Two square rings of stairs: rising inwards (outer corners) and outwards (inner corners).
void stair_groups(const LoadedFamily* f, const BlockType* t, std::vector<Group>* out) {
    for (const char* half : {"bottom", "top"}) {
        for (const u32 kind : {0u, 1u, 2u, 3u}) {
            const bool inwards = kind < 2, by_z = kind % 2 == 0; // which sides own the corners
            Group g;
            g.name = std::format("{}: {} corners, {}", t->name, inwards ? "outer" : "inner", half);
            for (i32 z = 0; z < 4; ++z) {
                for (i32 x = 0; x < 4; ++x) {
                    if (x > 0 && x < 3 && z > 0 && z < 3) {
                        continue;
                    }
                    const u8 side_z = z == 0 ? u8{North} : u8{South}, side_x = x == 0 ? u8{West} : u8{East};
                    const bool on_z = z == 0 || z == 3, on_x = x == 0 || x == 3;
                    const u8 side = on_z && (by_z || !on_x) ? side_z : side_x;
                    u32 s = default_state(t->props());
                    if (!t->set(&s, t->half, half)) {
                        continue;
                    }
                    t->set(&s, t->facing, kDirName[inwards ? opposite(side) : side]);
                    g.add({x, 0, z}, f, t, s);
                }
            }
            if (!g.pieces.empty()) {
                out->push_back(std::move(g));
            }
        }
    }
}

} // namespace

// ---- library ----

bool Library::init(std::string* error) {
    return preset_shapes(&m_shapes, error);
}

const Shape* Library::find_shape(std::string_view name) const {
    const auto it =
        std::find_if(m_shapes.begin(), m_shapes.end(), [&](const Shape& s) { return s.name == name; });
    return it == m_shapes.end() ? nullptr : &*it;
}

LoadedFamily* Library::find_family(std::string_view name) const {
    for (const auto& f : m_families) {
        if (f->source.name == name) {
            return f.get();
        }
    }
    return nullptr;
}

bool Library::add_shape(Shape s, std::string* error) {
    std::vector<Shape> shapes = m_shapes;
    const auto it = std::lower_bound(shapes.begin(), shapes.end(), s.name,
                                     [](const Shape& a, const std::string& n) { return a.name < n; });
    const std::string name = s.name;
    if (it != shapes.end() && it->name == s.name) {
        *it = std::move(s);
    } else {
        shapes.insert(it, std::move(s));
    }
    std::vector<std::pair<LoadedFamily*, BlockSet>> rebuilt;
    for (const auto& f : m_families) {
        if (std::any_of(f->source.members.begin(), f->source.members.end(),
                        [&](const Member& m) { return m.shape == name; })) {
            rebuilt.emplace_back(f.get(), BlockSet{});
            if (!build_family(f->source, shapes, &rebuilt.back().second, error)) {
                return false;
            }
        }
    }
    m_shapes = std::move(shapes);
    for (auto& [f, set] : rebuilt) {
        f->blocks = std::move(set);
    }
    ++m_revision;
    return true;
}

bool Library::put_family(Family f, bool dirty, std::string* error) {
    BlockSet set;
    if (!build_family(f, m_shapes, &set, error)) {
        return false;
    }
    LoadedFamily* slot = find_family(f.name);
    if (!slot) {
        const auto it =
            std::lower_bound(m_families.begin(), m_families.end(), f.name,
                             [](const auto& a, const std::string& n) { return a->source.name < n; });
        slot = m_families.insert(it, std::make_unique<LoadedFamily>())->get();
    }
    slot->source = std::move(f);
    slot->blocks = std::move(set);
    slot->dirty = dirty;
    ++m_revision;
    return true;
}

bool Library::remove_family(std::string_view name) {
    ++m_revision;
    return std::erase_if(m_families, [&](const auto& f) { return f->source.name == name; }) > 0;
}

bool Library::resolve(std::string_view name, const LoadedFamily** family, Cell* cell,
                      std::string* error) const {
    std::string_view state;
    std::string_view block = name;
    if (const usize open = name.find('['); open != std::string_view::npos) {
        if (!name.ends_with(']')) {
            *error = std::format("bad block '{}': expected family:block[property=value,...]", name);
            return false;
        }
        block = name.substr(0, open);
        state = name.substr(open + 1, name.size() - open - 2);
    }
    std::string_view pack;
    if (const usize colon = block.find(':'); colon != std::string_view::npos) {
        pack = block.substr(0, colon);
        block.remove_prefix(colon + 1);
    }
    for (const auto& f : m_families) {
        if (!pack.empty() && f->source.name != pack) {
            continue;
        }
        if (const BlockType* t = f->blocks.find(block)) {
            *family = f.get();
            cell->type = t;
            return t->parse_state(state, &cell->state, error);
        }
    }
    *error = std::format("unknown block '{}' (family.list shows the open families and their blocks)", name);
    return false;
}

// ---- bench ----

void Bench::reset(IVec3 size) {
    m_size = size;
    m_cells.assign(static_cast<usize>(size.x) * static_cast<usize>(size.y) * static_cast<usize>(size.z), 0);
    m_names.assign(1, {});
    m_ids.clear();
    m_resolved.clear();
    m_edit.clear();
    m_undo.clear();
    m_redo.clear();
    m_models.clear();
    labels.clear();
    path.clear();
    dirty = false;
}

const Bench::Resolved& Bench::resolved(u16 id) const {
    if (m_resolved_rev != m_lib->revision()) { // the families were rebuilt
        m_resolved.clear();
        m_resolved_rev = m_lib->revision();
    }
    if (m_resolved.size() < m_names.size()) {
        m_resolved.resize(m_names.size());
    }
    Resolved& r = m_resolved[id];
    if (!r.done) {
        r.done = true;
        r.hash = tag_hash(m_names[id]);
        std::string ignored;
        if (id == 0 || !m_lib->resolve(m_names[id], &r.family, &r.cell, &ignored)) {
            r.family = nullptr;
            r.cell = {};
        } else {
            for (const u16 v : r.cell.type->states[r.cell.state].voxels) {
                const model::PaletteEntry& e = r.family->blocks.palette[v];
                r.hash =
                    mix(r.hash, v == 0 ? 0
                                       : u64{1} << 32 | static_cast<u64>(e.r) << 24 |
                                             static_cast<u64>(e.g) << 16 | static_cast<u64>(e.b) << 8 | e.a);
            }
        }
    }
    return r;
}

void Bench::neighbours(IVec3 p, Cell (&near)[6]) const {
    for (u8 d = 0; d < 6; ++d) {
        near[d] = at(p + kDirVec[d]);
    }
}

bool Bench::intern(const LoadedFamily& f, const Cell& c, u16* id, std::string* error) {
    std::string name = f.source.name + ":" + c.type->state_name(c.state);
    const auto it = m_ids.find(name);
    if (it != m_ids.end()) {
        *id = it->second;
        return true;
    }
    if (m_names.size() > 0xFFFF) {
        *error = "too many different block states on the stand: save it and open it again";
        return false;
    }
    *id = static_cast<u16>(m_names.size());
    m_ids.emplace(name, *id);
    m_names.push_back(std::move(name));
    return true;
}

void Bench::begin() {
    m_edit.clear();
}

void Bench::set(IVec3 p, u16 id) {
    const usize i = index(p);
    m_edit.try_emplace(static_cast<u32>(i), m_cells[i]);
    m_cells[i] = id;
}

bool Bench::place(IVec3 p, const LoadedFamily& f, const Cell& c, std::string* error) {
    if (!inside(p)) {
        *error = std::format("[{}, {}, {}] is outside the stand ({} x {} x {} blocks)", p.x, p.y, p.z,
                             m_size.x, m_size.y, m_size.z);
        return false;
    }
    if (!has_rule(*c.type, Rule::Kind::Pair)) {
        u16 id = 0;
        if (!intern(f, c, &id, error)) {
            return false;
        }
        erase(p);
        set(p, id);
        return true;
    }
    // A block of two halves: `p` is where the named half goes.
    const std::span<const Property> props = c.type->props();
    const u32 half =
        static_cast<u32>(std::find_if(c.type->rules.begin(), c.type->rules.end(), [](const auto& r) {
                             return r.kind == Rule::Kind::Pair;
                         })->property);
    const IVec3 low = state_value(props, c.state, half) == 1 ? p + kDirVec[Down] : p;
    const IVec3 high = low + kDirVec[Up];
    const IVec3 other = low == p ? high : low;
    if (!inside(other)) {
        *error = std::format("no room for the other half of '{}' at [{}, {}, {}]", c.type->name, other.x,
                             other.y, other.z);
        return false;
    }
    const Cell there = at(other);
    if (id(other) != 0 && there.type != c.type) {
        *error = std::format("the other half of '{}' does not fit: [{}, {}, {}] is taken by {}", c.type->name,
                             other.x, other.y, other.z, name(id(other)));
        return false;
    }
    u16 a = 0, b = 0;
    if (!intern(f, {c.type, with_value(props, c.state, half, 0)}, &a, error) ||
        !intern(f, {c.type, with_value(props, c.state, half, 1)}, &b, error)) {
        return false;
    }
    erase(low);
    erase(high);
    set(low, a);
    set(high, b);
    return true;
}

void Bench::erase(IVec3 p) {
    if (!inside(p) || id(p) == 0) {
        return;
    }
    const Cell c = at(p);
    if (c.type) {
        for (const auto& r : c.type->rules) {
            if (r.kind != Rule::Kind::Pair) {
                continue;
            }
            const u32 half = static_cast<u32>(r.property);
            const bool upper = state_value(c.type->props(), c.state, half) == 1;
            const IVec3 other = p + kDirVec[upper ? Down : Up];
            const Cell o = at(other);
            if (o.type == c.type && (state_value(o.type->props(), o.state, half) == 1) != upper) {
                set(other, 0);
            }
        }
    }
    set(p, 0);
}

bool Bench::interact(IVec3 p, std::string* error) {
    Cell c = at(p);
    if (!c.type || c.type->interact < 0) {
        *error = !inside(p) || id(p) == 0 ? std::format("no block at [{}, {}, {}]", p.x, p.y, p.z)
                                          : std::format("'{}' has nothing to switch", name(id(p)));
        return false;
    }
    for (const auto& r : c.type->rules) { // the lower half leads
        if (r.kind == Rule::Kind::Pair &&
            state_value(c.type->props(), c.state, static_cast<u32>(r.property)) == 1 &&
            at(p + kDirVec[Down]).type == c.type) {
            p = p + kDirVec[Down];
            c = at(p);
        }
    }
    const u32 prop = static_cast<u32>(c.type->interact);
    c.state = with_value(c.type->props(), c.state, prop, 1 - state_value(c.type->props(), c.state, prop));
    u16 to = 0;
    if (!intern(*family(id(p)), c, &to, error)) {
        return false;
    }
    set(p, to);
    return true;
}

// Runs the rules on the touched cells and their neighbours until nothing changes. In cell order,
// so equal edits give equal stands.
void Bench::settle() {
    std::set<u32> todo;
    const auto touch = [&](usize i) {
        todo.insert(static_cast<u32>(i));
        for (const IVec3 d : kDirVec) {
            if (inside(pos(i) + d)) {
                todo.insert(static_cast<u32>(index(pos(i) + d)));
            }
        }
    };
    for (const auto& [i, before] : m_edit) {
        touch(i);
    }
    for (u32 round = 0; round < kMaxSettleRounds && !todo.empty(); ++round) {
        std::set<u32> now;
        now.swap(todo);
        for (const u32 i : now) {
            const IVec3 p = pos(i);
            Cell c = at(p);
            if (!c.type) {
                continue;
            }
            Cell near[6];
            neighbours(p, near);
            const LoadedFamily* f = family(m_cells[i]);
            u32 next = 0;
            const Outcome o = apply_rules(c, near, &next);
            c.state = next;
            u16 to = 0;
            std::string ignored; // out of names: the state stays as it is
            if (o == Outcome::Same || (o == Outcome::Changed && !intern(*f, c, &to, &ignored))) {
                continue;
            }
            set(p, to);
            touch(i);
        }
    }
}

u32 Bench::commit(bool raw) {
    if (!raw) {
        settle();
    }
    Step s;
    for (const auto& [i, before] : m_edit) {
        if (m_cells[i] != before) {
            s.changes.push_back({i, before, m_cells[i]});
        }
    }
    m_edit.clear();
    const u32 n = static_cast<u32>(s.changes.size());
    if (n > 0) {
        push(std::move(s));
    }
    return n;
}

void Bench::rollback() {
    for (const auto& [i, before] : m_edit) {
        m_cells[i] = before;
    }
    m_edit.clear();
}

void Bench::push(Step s) {
    m_redo.clear();
    m_undo.push_back(std::move(s));
    if (m_undo.size() > kMaxBenchUndo) {
        m_undo.pop_front();
    }
    dirty = true;
}

void Bench::swap_step(Step& s, bool forward) {
    if (s.all) {
        std::swap(m_size, s.all->size);
        std::swap(m_cells, s.all->cells);
        std::swap(labels, s.all->labels);
        std::swap(m_models, s.all->models);
    }
    if (s.models) {
        std::swap(m_models, *s.models);
    }
    for (const Change& c : s.changes) {
        m_cells[c.cell] = forward ? c.after : c.before;
    }
    dirty = true;
}

bool Bench::add_model(StandModel m, std::string* error) {
    if (!inside(m.pos)) {
        *error = "'pos' is outside the stand";
        return false;
    }
    if (m_models.size() >= kMaxStandModels) {
        *error = std::format("the stand holds at most {} models", kMaxStandModels);
        return false;
    }
    Step s;
    s.models = m_models;
    m_models.push_back(std::move(m));
    push(std::move(s));
    return true;
}

bool Bench::remove_model(usize index, std::string* error) {
    if (index >= m_models.size()) {
        *error = std::format("no model {}: the stand has {}", index, m_models.size());
        return false;
    }
    Step s;
    s.models = m_models;
    m_models.erase(m_models.begin() + static_cast<std::ptrdiff_t>(index));
    push(std::move(s));
    return true;
}

void Bench::resolve_models(const std::function<std::string(const std::string&)>& f) {
    for (StandModel& m : m_models) {
        m.path = f(m.path);
    }
}

bool Bench::undo() {
    if (m_undo.empty()) {
        return false;
    }
    swap_step(m_undo.back(), false);
    m_redo.push_back(std::move(m_undo.back()));
    m_undo.pop_back();
    return true;
}

bool Bench::redo() {
    if (m_redo.empty()) {
        return false;
    }
    swap_step(m_redo.back(), true);
    m_undo.push_back(std::move(m_redo.back()));
    m_redo.pop_back();
    return true;
}

bool Bench::layout(std::span<const LoadedFamily* const> families, std::string* error) {
    std::vector<Group> groups;
    for (const LoadedFamily* f : families) {
        for (const auto& t : f->blocks.types) {
            groups.push_back(free_states(f, t.get()));
            if (has_rule(*t, Rule::Kind::ConnectSides)) {
                connection_groups(f, t.get(), &groups);
            }
            if (has_rule(*t, Rule::Kind::StairCorner)) {
                stair_groups(f, t.get(), &groups);
            }
        }
    }
    // Rows from the back to the front, a free block between groups; the stand grows if it must.
    std::vector<IVec3> at(groups.size());
    IVec3 size = kBenchSize;
    for (;;) {
        i32 x = 1, z = 1, depth = 0;
        for (usize i = 0; i < groups.size(); ++i) {
            const IVec3 s = groups[i].size;
            if (x > 1 && x + s.x > size.x - 1) {
                x = 1;
                z += depth + 1;
                depth = 0;
            }
            at[i] = {x, 0, z};
            x += s.x + 1;
            depth = std::max(depth, s.z);
        }
        const i32 needed = z + depth + 1;
        if (needed <= size.z) {
            break;
        }
        if (size.x >= kMaxBenchSize.x) {
            if (needed > kMaxBenchSize.z) {
                *error = std::format(
                    "the layout needs {} x {} blocks, the stand holds {} x {}: lay out one family", size.x,
                    needed, kMaxBenchSize.x, kMaxBenchSize.z);
                return false;
            }
            size.z = needed;
            break;
        }
        size.x = std::min(size.x + 8, kMaxBenchSize.x);
        size.z = std::min(size.z + 8, kMaxBenchSize.z);
    }
    Step step;
    step.all = std::make_unique<Snapshot>(Snapshot{m_size, m_cells, labels, m_models});
    m_size = size;
    m_cells.assign(static_cast<usize>(size.x) * static_cast<usize>(size.y) * static_cast<usize>(size.z), 0);
    labels.clear();
    m_models.clear();
    begin();
    for (usize i = 0; i < groups.size(); ++i) {
        labels.push_back({at[i], groups[i].name});
        for (const Piece& p : groups[i].pieces) {
            if (!place(at[i] + p.at, *p.family, p.cell, error)) {
                m_edit.clear();
                swap_step(step, false);
                return false;
            }
        }
    }
    settle();
    m_edit.clear();
    push(std::move(step));
    return true;
}

u64 Bench::hash() const {
    u64 h = 0xcbf29ce484222325ull;
    h = mix(mix(mix(h, static_cast<u64>(m_size.x)), static_cast<u64>(m_size.y)), static_cast<u64>(m_size.z));
    for (usize i = 0; i < m_cells.size(); ++i) {
        if (m_cells[i] != 0) {
            h = mix(mix(h, i), resolved(m_cells[i]).hash);
        }
    }
    for (const StandModel& m : m_models) { // by file name: equal on every machine
        const std::string file = m.path.substr(m.path.find_last_of("/\\") + 1);
        h = mix(mix(h, tag_hash(file)), index(m.pos));
        h = mix(mix(mix(h, m.facing), tag_hash(m.clip)), static_cast<u64>(m.frame));
    }
    return h;
}

// ---- checks ----

namespace {

void check_type(const LoadedFamily& f, const BlockType& t, CheckReport* out) {
    const std::span<const Property> props = t.props();
    const auto issue = [&](bool error, const char* code, u32 state, std::string message) {
        for (const Issue& i : out->issues) { // one of a kind per block
            if (i.code == code && i.block.starts_with(f.source.name + ":" + t.name)) {
                return;
            }
        }
        out->issues.push_back(
            {error, code, f.source.name + ":" + t.state_name(state), std::move(message), false, {}});
    };
    const i32 rotate = t.shape.rotate.empty() ? -1 : find_property(props, t.shape.rotate);
    for (u32 s = 0; s < t.count(); ++s) {
        const StateGeometry& g = t.states[s];
        if (g.height == 0) {
            issue(true, "no_geometry", s, "this state shows nothing");
            continue;
        }
        if (g.boxes.size() > kMaxBoxesPerState) {
            issue(false, "too_many_boxes", s,
                  std::format("{} boxes in one state (budget {})", g.boxes.size(), kMaxBoxesPerState));
        }
        for (usize a = 0; a < g.boxes.size(); ++a) {
            for (usize b = a + 1; b < g.boxes.size(); ++b) {
                const IVec3 lo = max3(g.boxes[a].from, g.boxes[b].from),
                            hi = min3(g.boxes[a].to, g.boxes[b].to);
                const Element& ea = t.shape.elements[g.boxes[a].element];
                const Element& eb = t.shape.elements[g.boxes[b].element];
                if (lo.x < hi.x && lo.y < hi.y && lo.z < hi.z && ea.slot != eb.slot) {
                    issue(true, "slot_overlap", s,
                          std::format("elements '{}' and '{}' of different slots share voxels: their faces "
                                      "will flicker",
                                      ea.name, eb.name));
                }
            }
        }
        if (t.shape.collision_height > 0 && t.shape.collision_height < g.height) {
            issue(true, "low_collision", s,
                  std::format("collision_height {} is below the geometry ({})", t.shape.collision_height,
                              g.height));
        }
        if (rotate >= 0 && state_value(props, s, static_cast<u32>(rotate)) != 0) {
            u32 north = s;
            t.set(&north, rotate, "north");
            u8 d = 0;
            while (d < 4 && t.value(s, rotate) != kDirName[d]) {
                ++d;
            }
            if (t.value(north, rotate) == "north") {
                Orientation o;
                o.quarters = d;
                for (i32 i = 0; i < static_cast<i32>(kCellVoxels); ++i) {
                    const IVec3 p{i & 15, i >> 8, (i >> 4) & 15};
                    if ((t.states[north].voxels[static_cast<usize>(i)] != 0) !=
                        (g.voxels[cell_index(o.apply(p))] != 0)) {
                        issue(true, "bad_rotation", s, "the turned state differs from the one facing north");
                        break;
                    }
                }
            }
        }
        if (t.corner >= 0 && has_rule(t, Rule::Kind::StairCorner)) {
            std::set<i32> tops{0};
            for (const Box& b : g.boxes) {
                tops.insert(b.to.y);
            }
            i32 last = 0;
            for (const i32 y : tops) {
                if (y - last > kCell / 2 && (t.half < 0 || t.value(s, t.half) != t.shape.flip_value)) {
                    issue(false, "high_step", s,
                          std::format("a step of {} voxels: more than half a block cannot be walked up",
                                      y - last));
                }
                last = y;
            }
        }
    }
    ++out->blocks;
    out->states += t.count();
}

} // namespace

CheckReport Bench::check(const LoadedFamily* only) const {
    CheckReport out;
    for (const StandModel& m : only ? std::vector<StandModel>{} : m_models) {
        if (!platform::file_exists(m.path)) {
            out.issues.push_back(
                {true, "missing_model", m.path, "the file of the model is gone", true, m.pos});
        }
    }
    std::map<std::string, const LoadedFamily*> families; // on the stand, or the asked one
    if (only) {
        families[only->source.name] = only;
    }
    std::map<const BlockType*, std::set<u32>> shown;
    for (usize i = 0; i < m_cells.size(); ++i) {
        const u16 id = m_cells[i];
        if (id == 0) {
            continue;
        }
        const Cell c = cell(id);
        const IVec3 p = pos(i);
        const auto issue = [&](bool error, const char* code, std::string message) {
            out.issues.push_back({error, code, name(id), std::move(message), true, p});
        };
        if (!c.type) {
            if (!only) {
                ++out.cells;
                issue(true, "unknown_block", "no open family has this block or state");
            }
            continue;
        }
        if (only && family(id) != only) {
            continue;
        }
        ++out.cells;
        families[family(id)->source.name] = family(id);
        shown[c.type].insert(c.state);
        Cell near[6];
        neighbours(p, near);
        u32 next = 0;
        const Outcome o = apply_rules(c, near, &next);
        if (o == Outcome::Remove) {
            issue(true, "lost_half", "the other half of the block is missing");
        } else if (o == Outcome::Changed) {
            issue(false, "raw_state",
                  std::format("the rules would make it [{}]", state_text(c.type->props(), next)));
        }
        for (const auto& r : c.type->rules) {
            if (r.kind != Rule::Kind::ConnectSides) {
                continue;
            }
            const auto joined = [](const Cell& x, i32 prop) {
                const std::string& v = x.type->value(x.state, prop);
                return v != "false" && v != "none";
            };
            for (u8 d = 0; d < 4; ++d) {
                const Cell& nb = near[d];
                if (!nb.type || !joined(c, r.sides[d])) {
                    continue;
                }
                for (const auto& nr : nb.type->rules) {
                    if (nr.kind == Rule::Kind::ConnectSides && !joined(nb, nr.sides[opposite(d)])) {
                        issue(true, "one_sided",
                              std::format("joined to {} in the {}, which is not joined back", nb.type->name,
                                          kDirName[d]));
                    }
                }
            }
        }
    }
    std::vector<Issue> cells = std::move(out.issues);
    out.issues.clear();
    for (const auto& [name, f] : families) {
        for (const std::string& w : f->blocks.warnings) {
            out.issues.push_back({false, "no_material", name, w, false, {}});
        }
        for (const auto& t : f->blocks.types) {
            check_type(*f, *t, &out);
            const auto it = shown.find(t.get());
            out.coverage.push_back({name + ":" + t->name,
                                    it == shown.end() ? 0 : static_cast<u32>(it->second.size()), t->count()});
        }
    }
    out.issues.insert(out.issues.end(), std::make_move_iterator(cells.begin()),
                      std::make_move_iterator(cells.end()));
    std::stable_partition(out.issues.begin(), out.issues.end(), [](const Issue& i) { return i.error; });
    return out;
}

// ---- file ----

namespace {
std::string quote(std::string_view s) {
    std::string out = "\"";
    for (const char c : s) {
        if (c == '"' || c == '\\') {
            out += '\\';
        }
        out += c;
    }
    return out + "\"";
}
std::string folder(std::string_view path) { // with the trailing slash
    const usize slash = path.find_last_of("/\\");
    return slash == std::string_view::npos ? std::string() : std::string(path.substr(0, slash + 1));
}
} // namespace

std::string Bench::to_toml() const {
    std::string out = std::format("# Test stand for block families "
                                  "(docs/architecture/11-voxel-editor.md)\nformat = 1\nsize = [{}, {}, {}]\n",
                                  m_size.x, m_size.y, m_size.z);
    std::vector<u16> used(m_cells);
    std::sort(used.begin(), used.end());
    used.erase(std::unique(used.begin(), used.end()), used.end());
    std::erase(used, u16{0});
    std::sort(used.begin(), used.end(), [&](u16 a, u16 b) { return m_names[a] < m_names[b]; });
    const auto relative = [&](std::string file) {
        std::replace(file.begin(), file.end(), '\\', '/');
        std::string dir = folder(path);
        std::replace(dir.begin(), dir.end(), '\\', '/');
        return !dir.empty() && file.starts_with(dir) ? file.substr(dir.size()) : file;
    };
    std::set<std::string> files;
    for (const u16 id : used) {
        if (const LoadedFamily* f = family(id); f && !f->source.path.empty()) {
            files.insert(relative(f->source.path));
        }
    }
    out += "families = [";
    for (const std::string& f : files) {
        out += (f == *files.begin() ? "" : ", ") + quote(f);
    }
    out += "]\nblocks = [\n";
    std::vector<u32> number(m_names.size(), 0);
    for (usize i = 0; i < used.size(); ++i) {
        number[used[i]] = static_cast<u32>(i);
        out += "    " + quote(m_names[used[i]]) + ",\n";
    }
    out += "]\n# x, y, z, index in `blocks`\ncells = [\n";
    for (usize i = 0; i < m_cells.size(); ++i) {
        if (m_cells[i] != 0) {
            const IVec3 p = pos(i);
            out += std::format("    [{}, {}, {}, {}],\n", p.x, p.y, p.z, number[m_cells[i]]);
        }
    }
    out += "]\n";
    for (const Label& l : labels) {
        out += std::format("\n[[label]]\npos = [{}, {}, {}]\ntext = {}\n", l.pos.x, l.pos.y, l.pos.z,
                           quote(l.text));
    }
    for (const StandModel& m : m_models) {
        out += std::format("\n[[model]]\npath = {}\npos = [{}, {}, {}]\nfacing = \"{}\"\n",
                           quote(relative(m.path)), m.pos.x, m.pos.y, m.pos.z, kDirName[m.facing]);
        if (!m.clip.empty()) {
            out += std::format("clip = {}\nframe = {}\n", quote(m.clip), m.frame);
        }
    }
    return out;
}

bool Bench::read_families(std::string_view text, std::string_view path, std::vector<std::string>* families,
                          std::string* error) {
    const toml::parse_result parsed = toml::parse(text, path);
    if (!parsed) {
        *error = std::format("{}:{}: TOML syntax error: {}", path, parsed.error().source().begin.line,
                             parsed.error().description());
        return false;
    }
    TomlReader r(path, error);
    r.strings(parsed.table(), "families", families);
    return r.ok();
}

bool Bench::from_toml(std::string_view text, std::string_view file, std::string* error) {
    const toml::parse_result parsed = toml::parse(text, file);
    if (!parsed) {
        *error = std::format("{}:{}: TOML syntax error: {}", file, parsed.error().source().begin.line,
                             parsed.error().description());
        return false;
    }
    const toml::table& t = parsed.table();
    TomlReader r(file, error);
    r.keys(t, {"format", "size", "families", "blocks", "cells", "label", "model"});
    i32 format = 0;
    r.integer(t, "format", 1, 1, &format);
    if (!r.ok() || format == 0) {
        return r.ok() ? r.fail(t, "missing 'format = 1'") : false;
    }
    const auto ints = [&](const toml::node* n, usize count, i32* out) {
        const toml::array* a = n ? n->as_array() : nullptr;
        if (!a || a->size() != count) {
            return r.fail(n ? *n : static_cast<const toml::node&>(t),
                          std::format("expected {} integers", count));
        }
        for (usize i = 0; i < count; ++i) {
            const auto v = a->get(i)->value_exact<i64>();
            if (!v || *v < 0 || *v > 0xFFFF) {
                return r.fail(*a, "expected integers 0..65535");
            }
            out[i] = static_cast<i32>(*v);
        }
        return true;
    };
    i32 size[3];
    if (!ints(t.get("size"), 3, size)) {
        return false;
    }
    if (std::min({size[0], size[1], size[2]}) < 1 || size[0] > kMaxBenchSize.x || size[1] > kMaxBenchSize.y ||
        size[2] > kMaxBenchSize.z) {
        return r.fail(*t.get("size"), std::format("the stand holds 1..{} x 1..{} x 1..{} blocks",
                                                  kMaxBenchSize.x, kMaxBenchSize.y, kMaxBenchSize.z));
    }
    std::vector<std::string> names;
    r.strings(t, "blocks", &names);
    Bench b(m_lib);
    b.reset({size[0], size[1], size[2]});
    for (const std::string& n : names) {
        if (n.empty() || b.m_names.size() > 0xFFFF ||
            !b.m_ids.emplace(n, static_cast<u16>(b.m_names.size())).second) {
            return r.fail(*t.get("blocks"), std::format("block '{}' is empty or repeated", n));
        }
        b.m_names.push_back(n);
    }
    if (const toml::node* n = t.get("cells")) {
        const toml::array* a = n->as_array();
        if (!a) {
            return r.fail(*n, "'cells' must be an array of [x, y, z, block]");
        }
        for (const toml::node& e : *a) {
            i32 v[4];
            if (!ints(&e, 4, v)) {
                return false;
            }
            if (!b.inside({v[0], v[1], v[2]}) || v[3] >= static_cast<i32>(names.size())) {
                return r.fail(e, "a cell outside the stand, or a block that is not in `blocks`");
            }
            b.m_cells[b.index({v[0], v[1], v[2]})] = static_cast<u16>(v[3] + 1);
        }
    }
    if (const toml::node* n = t.get("label")) {
        const toml::array* a = n->as_array();
        for (usize i = 0; a && i < a->size(); ++i) {
            const toml::table* l = a->get(i)->as_table();
            i32 v[3];
            if (!l || !r.keys(*l, {"pos", "text"}) || !ints(l->get("pos"), 3, v)) {
                return r.ok() ? r.fail(*n, "labels are [[label]] tables with pos and text") : false;
            }
            Label label{{v[0], v[1], v[2]}, {}};
            r.str(*l, "text", &label.text);
            b.labels.push_back(std::move(label));
        }
    }
    if (const toml::node* n = t.get("model")) {
        const toml::array* a = n->as_array();
        for (usize i = 0; !a || i < a->size(); ++i) {
            const toml::table* l = a ? a->get(i)->as_table() : nullptr;
            i32 v[3];
            if (!l || !r.keys(*l, {"path", "pos", "facing", "clip", "frame"}) || !ints(l->get("pos"), 3, v)) {
                return r.ok() ? r.fail(*n, "models are [[model]] tables with path and pos") : false;
            }
            StandModel m;
            std::string facing = "south";
            m.pos = {v[0], v[1], v[2]};
            r.str(*l, "path", &m.path);
            r.str(*l, "facing", &facing);
            r.str(*l, "clip", &m.clip);
            r.integer(*l, "frame", 0, 1'000'000, &m.frame);
            const auto dir = std::find(std::begin(kDirName), std::begin(kDirName) + 4, facing);
            if (!r.ok() || m.path.empty() || dir == std::begin(kDirName) + 4 || !b.inside(m.pos) ||
                b.m_models.size() >= kMaxStandModels) {
                return r.ok() ? r.fail(*l, "a model needs a path, a pos on the stand and a facing: north, "
                                           "east, south or west")
                              : false;
            }
            m.facing = static_cast<u8>(dir - std::begin(kDirName));
            b.m_models.push_back(std::move(m));
        }
    }
    if (!r.ok()) {
        return false;
    }
    b.path = file;
    *this = std::move(b);
    return true;
}

} // namespace vf::blocks
