#include "blocks/rules.h"

#include <algorithm>
#include <format>

namespace vf::blocks {
namespace {

bool shares_tag(const std::vector<u64>& a, const std::vector<u64>& b) {
    for (const u64 x : a) {
        if (std::find(b.begin(), b.end(), x) != b.end()) {
            return true;
        }
    }
    return false;
}

// Does `nb` offer one of `tags` at its side `d`? Sides are drawn facing north.
bool offers(const Cell& nb, const std::vector<u64>& tags, u8 d) {
    const u8 drawn = turned(d, 4u - nb.type->dir(nb.state));
    return ((nb.type->shape.tag_sides >> drawn) & 1) != 0 && shares_tag(tags, nb.type->tags);
}

bool full_face(const Cell& c, u8 d) {
    return ((c.type->states[c.state].full_faces >> d) & 1) != 0;
}

const BlockType::BoundRule* find_rule(const BlockType& t, Rule::Kind k) {
    for (const BlockType::BoundRule& r : t.rules) {
        if (r.kind == k) {
            return &r;
        }
    }
    return nullptr;
}

void note(std::vector<std::string>* trace, std::string_view rule, std::string text) {
    if (trace) {
        trace->push_back(std::format("{}: {}", rule, text));
    }
}

void connect_sides(const BlockType& t, const BlockType::BoundRule& r, const Cell (&near)[6], u32* state,
                   std::vector<std::string>* trace) {
    const Cell& above = near[Up];
    const BlockType::BoundRule* above_rule =
        above.type ? find_rule(*above.type, Rule::Kind::ConnectSides) : nullptr;
    bool on[4], tall[4];
    for (u8 d = 0; d < 4; ++d) {
        const Cell& nb = near[d];
        const u8 back = opposite(d);
        const bool tag = nb.type && offers(nb, r.tags, back);
        on[d] = tag || (nb.type && r.full_face && full_face(nb, back));
        // Under a block that covers the side, or under the same side of a wall: no gap above it.
        const bool above_side = above_rule && above_rule->sides[d] >= 0 &&
                                above.type->value(above.state, above_rule->sides[d]) != "none" &&
                                above.type->value(above.state, above_rule->sides[d]) != "false";
        tall[d] = above.type && (above_side || full_face(above, Down));
        if (!t.set(state, r.sides[d], !on[d] ? "none" : tall[d] ? "tall" : "low")) {
            t.set(state, r.sides[d], on[d] ? "true" : "false");
        }
        if (on[d]) {
            note(trace, "connect_sides",
                 trace ? std::format("{} <- {} ({})", kDirName[d], nb.type->name, tag ? "tag" : "full face")
                       : "");
        }
    }
    if (r.up >= 0) { // a post, unless the wall goes straight through and nothing stands on it
        const bool line_x = on[East] && on[West] && !on[North] && !on[South] && tall[East] == tall[West];
        const bool line_z = on[North] && on[South] && !on[East] && !on[West] && tall[North] == tall[South];
        const bool above_post = above.type && (!above_rule || above_rule->up < 0 ||
                                               above.type->value(above.state, above_rule->up) == "true");
        const bool up = !(line_x || line_z) || (above_post && !(above.type && full_face(above, Down)));
        t.set(state, r.up, up ? "true" : "false");
        note(trace, "connect_sides",
             up ? "up: the wall ends, turns or carries a post" : "no post: a straight wall");
    }
}

void stair_corner(const BlockType& t, const Cell& self, const Cell (&near)[6], u32* state,
                  std::vector<std::string>* trace) {
    const u8 facing = t.dir(self.state);
    const auto stairs = [&](u8 d) { // neighbour stairs of the same half
        const Cell& nb = near[d];
        return nb.type && find_rule(*nb.type, Rule::Kind::StairCorner) && nb.type->half >= 0 && t.half >= 0 &&
               nb.type->value(nb.state, nb.type->half) == t.value(self.state, t.half);
    };
    // The corner is free if no stairs in that direction continue ours.
    const auto free_side = [&](u8 d) { return !stairs(d) || near[d].type->dir(near[d].state) != facing; };
    const auto across = [&](u8 d) { return (d ^ facing) & 1; };
    const char* shape = "straight";
    if (stairs(facing)) {
        const u8 other = near[facing].type->dir(near[facing].state);
        if (across(other) && free_side(opposite(other))) {
            shape = other == turned(facing, 3) ? "outer_l" : "outer_r";
        }
    }
    if (std::string_view(shape) == "straight" && stairs(opposite(facing))) {
        const u8 back = opposite(facing);
        const u8 other = near[back].type->dir(near[back].state);
        if (across(other) && free_side(other)) {
            shape = other == turned(facing, 3) ? "inner_l" : "inner_r";
        }
    }
    t.set(state, t.corner, shape);
    note(trace, "stair_corner", shape);
}

} // namespace

Outcome apply_rules(const Cell& self, const Cell (&near)[6], u32* state, std::vector<std::string>* trace) {
    const BlockType& t = *self.type;
    *state = self.state;
    for (const BlockType::BoundRule& r : t.rules) {
        switch (r.kind) {
        case Rule::Kind::ConnectSides:
            connect_sides(t, r, near, state, trace);
            break;
        case Rule::Kind::StairCorner:
            stair_corner(t, self, near, state, trace);
            break;
        case Rule::Kind::InLine: { // between two of them, across `facing`
            const u8 a = turned(t.dir(self.state), 1), b = opposite(a);
            const bool on =
                (near[a].type && offers(near[a], r.tags, b)) || (near[b].type && offers(near[b], r.tags, a));
            t.set(state, r.property, on ? "true" : "false");
            note(trace, "in_line",
                 on ? "a neighbour across `facing` has the tag" : "no neighbour with the tag");
            break;
        }
        case Rule::Kind::Pair: { // the lower half leads, the upper one repeats it
            const std::span<const Property> props = t.props();
            const u32 p = static_cast<u32>(r.property);
            const bool upper = state_value(props, self.state, p) == 1;
            const Cell& other = near[upper ? Down : Up];
            if (other.type != self.type || (state_value(props, other.state, p) == 1) == upper) {
                note(trace, "pair", "the other half is missing");
                return Outcome::Remove;
            }
            if (upper) {
                *state = with_value(props, other.state, p, 1);
            }
            note(trace, "pair", upper ? "repeats the lower half" : "leads the upper half");
            break;
        }
        case Rule::Kind::Orient:
            break; // only when placed
        }
    }
    return *state == self.state ? Outcome::Same : Outcome::Changed;
}

void orient(const BlockType& t, const Placement& p, std::span<const std::string> fixed, u32* state) {
    const auto set = [&](i32 prop, std::string_view value) {
        if (prop >= 0 &&
            std::find(fixed.begin(), fixed.end(), t.props()[static_cast<usize>(prop)].name) == fixed.end()) {
            t.set(state, prop, value);
        }
    };
    for (const BlockType::BoundRule& b : t.rules) {
        if (b.kind != Rule::Kind::Orient) {
            continue;
        }
        const Rule& r = *b.rule;
        if (!r.facing.empty()) {
            u8 d = r.facing == "look" ? p.look : opposite(p.look);
            if (r.facing == "face" && p.face < 4) {
                d = p.face;
            }
            set(t.facing, kDirName[d]);
        }
        if (!r.half.empty()) {
            const bool top = p.face == Down || (p.face < 4 && p.hit_y > 0.5f);
            set(t.half, top ? "top" : "bottom");
        }
        if (!r.axis.empty()) {
            set(t.axis, p.face >= 4 ? "y" : p.face == East || p.face == West ? "x" : "z");
        }
    }
}

} // namespace vf::blocks
