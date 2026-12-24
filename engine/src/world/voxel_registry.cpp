#include "world/voxel_registry.h"

#include <algorithm>
#include <format>
#include <map>

namespace vf::world {
namespace {

VoxelType air_type() {
    VoxelType t;
    t.name = "core:air";
    t.flags = 0;
    t.hardness = 0;
    t.light_filter = 0;
    t.ascii = '.';
    return t;
}

std::string joined(const std::vector<std::string>& values) {
    std::string out;
    for (const std::string& v : values) {
        out += out.empty() ? "" : ", ";
        out += v;
    }
    return out;
}

// What is left of a type that the content does not have any more.
VoxelType lost_type(std::string name, std::vector<VoxelProperty> properties) {
    VoxelType t;
    t.name = std::move(name);
    t.properties = std::move(properties);
    t.ascii = '?';
    t.look.has_color = true;
    t.look.color[0] = 200;
    t.look.color[1] = 40;
    t.look.color[2] = 200;
    t.lost = true;
    return t;
}

bool same_properties(const VoxelType& a, const VoxelType& b) { // the numbering; defaults may differ
    return std::ranges::equal(a.properties, b.properties, [](const VoxelProperty& x, const VoxelProperty& y) {
        return x.name == y.name && x.values == y.values;
    });
}

// Calls fn(key, value) for the properties of "core:log[axis=y,lit=true]".
template <class F> void each_property(std::string_view name, F&& fn) {
    const usize open = name.find('[');
    if (open == std::string_view::npos || name.back() != ']') {
        return;
    }
    std::string_view rest = name.substr(open + 1, name.size() - open - 2);
    while (!rest.empty()) {
        const usize comma = std::min(rest.find(','), rest.size());
        const std::string_view item = rest.substr(0, comma);
        rest = rest.substr(std::min(comma + 1, rest.size()));
        if (const usize eq = item.find('='); eq != std::string_view::npos) {
            fn(item.substr(0, eq), item.substr(eq + 1));
        }
    }
}

} // namespace

std::vector<VoxelType> lost_types(const VoxelRegistry& registry, std::span<const std::string> states) {
    std::map<std::string, std::map<std::string, std::vector<std::string>>, std::less<>> found;
    for (const VoxelType& t : registry.types()) {
        for (const VoxelProperty& p : t.properties) {
            if (t.lost) {
                found[t.name][p.name] = p.values;
            }
        }
        if (t.lost) {
            (void)found[t.name];
        }
    }
    for (const std::string& s : states) {
        const std::string type = s.substr(0, s.find('['));
        if (registry.find_type(type)) {
            continue;
        }
        auto& properties = found[type];
        each_property(s, [&](std::string_view key, std::string_view value) {
            std::vector<std::string>& values = properties[std::string(key)];
            if (std::ranges::find(values, value) == values.end()) {
                values.emplace_back(value);
            }
        });
    }
    std::vector<VoxelType> out;
    for (auto& [name, properties] : found) {
        std::vector<VoxelProperty> list;
        for (auto& [key, values] : properties) {
            list.push_back({key, std::move(values), 0});
        }
        out.push_back(lost_type(name, std::move(list)));
    }
    return out;
}

bool is_voxel_identifier(std::string_view s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
    });
}

VoxelRegistry::VoxelRegistry() {
    std::string error;
    (void)build({}, &error); // cannot fail without types
}

bool VoxelRegistry::rebuild(std::vector<VoxelType> types, const VoxelRegistry* before,
                            std::vector<Moved>* moved, std::string* error) {
    if (before) {
        const usize given = types.size();
        for (const VoxelType& old : before->m_types) {
            if (old.first_state != kAir &&
                std::none_of(types.begin(), types.begin() + static_cast<std::ptrdiff_t>(given),
                             [&](const VoxelType& t) { return t.name == old.name; })) {
                types.push_back(lost_type(old.name, old.properties));
            }
        }
    }
    std::sort(types.begin(), types.end(),
              [](const VoxelType& a, const VoxelType& b) { return a.name < b.name; });
    types.insert(types.begin(), air_type());

    u32 next = before ? before->state_count() : 0;
    std::vector<const VoxelType*> changed; // of `before`
    for (usize i = 0; i < types.size(); ++i) {
        VoxelType& t = types[i];
        if (i > 0 && (t.name == types[i - 1].name || t.name == types[0].name)) {
            *error = std::format("voxel type '{}' is defined twice", t.name);
            return false;
        }
        std::sort(t.properties.begin(), t.properties.end(),
                  [](const VoxelProperty& a, const VoxelProperty& b) { return a.name < b.name; });
        u32 count = 1, def = 0;
        for (const VoxelProperty& p : t.properties) {
            const u32 n = static_cast<u32>(p.values.size());
            if (n == 0 || p.default_index >= n) {
                *error = std::format("voxel type '{}': property '{}' has no valid default", t.name, p.name);
                return false;
            }
            if (n > kMaxVoxelStates / count) { // checked per property: the product cannot overflow
                *error = std::format("voxel type '{}' has more than {} states", t.name, kMaxVoxelStates);
                return false;
            }
            count *= n;
            def = def * n + p.default_index; // the last property changes fastest
        }
        const VoxelType* old = before ? before->find_any_type(t.name) : nullptr;
        const bool stays = old && same_properties(*old, t);
        if (old && !stays) {
            changed.push_back(old);
        }
        if (!stays && count > kMaxVoxelStates - next) {
            *error = std::format("too many voxel states: '{}' does not fit into the limit of {}", t.name,
                                 kMaxVoxelStates);
            return false;
        }
        t.first_state = stays ? old->first_state : static_cast<VoxelState>(next);
        t.state_count = count;
        t.default_state = static_cast<VoxelState>(t.first_state + def);
        t.flags = static_cast<u8>(t.flags & ~kVoxelOccludes);
        if ((t.flags & kVoxelOpaque) && (t.flags & kVoxelFullCube)) {
            t.flags |= kVoxelOccludes;
        }
        next += stays ? 0 : count;
    }

    VoxelRegistry built(std::move(types), next);
    if (moved) {
        moved->clear();
        for (const VoxelType* t : changed) {
            for (u32 i = 0; i < t->state_count; ++i) {
                const auto from = static_cast<VoxelState>(t->first_state + i);
                VoxelState to = kAir;
                bool exact = false;
                (void)built.find_saved_state(before->state_name(from), &to, &exact); // the type is there
                moved->push_back({from, to});
            }
        }
        std::ranges::sort(*moved, {}, &Moved::from);
    }
    *this = std::move(built);
    return true;
}

VoxelRegistry::VoxelRegistry(std::vector<VoxelType> types, u32 states)
    : m_types(std::move(types)), m_type_of(states), m_flags(states), m_light_filter(states) {
    for (usize i = 0; i < m_types.size(); ++i) {
        const VoxelType& t = m_types[i];
        std::fill_n(m_type_of.begin() + t.first_state, t.state_count, static_cast<u16>(i));
        std::fill_n(m_flags.begin() + t.first_state, t.state_count, t.flags);
        if ((t.flags & kVoxelClimbable) != 0 && !t.behavior.interact.empty()) { // a closed hatch is a floor
            u32 step = 1; // states between two values of the property
            for (usize p = t.properties.size(); p-- > 0;) {
                const u32 n = static_cast<u32>(t.properties[p].values.size());
                for (u32 k = 0; k < t.state_count && t.properties[p].name == t.behavior.interact; ++k) {
                    if (k / step % n == 0) {
                        m_flags[t.first_state + k] &= static_cast<u8>(~kVoxelClimbable);
                    }
                }
                step *= n;
            }
        }
        std::fill_n(m_light_filter.begin() + t.first_state, t.state_count, t.light_filter);
    }
}

const VoxelType* VoxelRegistry::find_type(std::string_view name) const {
    const VoxelType* t = find_any_type(name);
    return t && !t->lost ? t : nullptr;
}

bool VoxelRegistry::find_saved_state(std::string_view name, VoxelState* out, bool* exact) const {
    const VoxelType* t = find_any_type(name.substr(0, name.find('[')));
    if (!t) {
        return false;
    }
    *exact = true;
    u32 offset = 0;
    usize known = 0, given = 0;
    each_property(name, [&](std::string_view, std::string_view) { ++given; });
    for (const VoxelProperty& p : t->properties) {
        u32 chosen = p.default_index;
        each_property(name, [&](std::string_view key, std::string_view value) {
            if (const auto it = std::ranges::find(p.values, value); key == p.name && it != p.values.end()) {
                chosen = static_cast<u32>(it - p.values.begin());
                ++known;
            }
        });
        offset = offset * static_cast<u32>(p.values.size()) + chosen;
    }
    *exact = known == given;
    *out = static_cast<VoxelState>(t->first_state + offset);
    return true;
}

const VoxelType* VoxelRegistry::find_any_type(std::string_view name) const {
    if (name == m_types[0].name) {
        return &m_types[0];
    }
    const auto it = std::lower_bound(m_types.begin() + 1, m_types.end(), name,
                                     [](const VoxelType& t, std::string_view n) { return t.name < n; });
    return it != m_types.end() && it->name == name ? &*it : nullptr;
}

bool VoxelRegistry::find_state(std::string_view name, VoxelState* out, std::string* error) const {
    const usize open = name.find('[');
    const std::string_view type_name = name.substr(0, open);
    const VoxelType* t = find_type(type_name);
    if (!t) {
        *error = find_any_type(type_name)
                     ? std::format("voxel type '{}' is not in the content any more", type_name)
                     : std::format("unknown voxel type '{}'", type_name);
        return false;
    }
    if (open == std::string_view::npos) {
        *out = t->default_state;
        return true;
    }
    if (name.back() != ']') {
        *error = std::format("voxel state '{}': expected type[property=value,...]", name);
        return false;
    }
    std::vector<u32> chosen(t->properties.size());
    std::vector<bool> given(t->properties.size(), false);
    for (usize i = 0; i < chosen.size(); ++i) {
        chosen[i] = t->properties[i].default_index;
    }
    std::string_view rest = name.substr(open + 1, name.size() - open - 2);
    for (bool more = true; more;) {
        const usize comma = rest.find(',');
        const std::string_view item = rest.substr(0, comma);
        more = comma != std::string_view::npos;
        rest = more ? rest.substr(comma + 1) : std::string_view{};
        const usize eq = item.find('=');
        if (eq == std::string_view::npos) {
            *error = std::format("voxel state '{}': expected property=value, got '{}'", name, item);
            return false;
        }
        const std::string_view key = item.substr(0, eq), value = item.substr(eq + 1);
        usize pi = 0;
        while (pi < t->properties.size() && t->properties[pi].name != key) {
            ++pi;
        }
        if (pi == t->properties.size()) {
            *error = std::format("voxel type '{}' has no property '{}'", t->name, key);
            return false;
        }
        if (given[pi]) {
            *error = std::format("voxel state '{}': property '{}' is given twice", name, key);
            return false;
        }
        const std::vector<std::string>& values = t->properties[pi].values;
        const auto it = std::find(values.begin(), values.end(), value);
        if (it == values.end()) {
            *error = std::format("voxel type '{}': property '{}' has no value '{}' (allowed: {})", t->name,
                                 key, value, joined(values));
            return false;
        }
        given[pi] = true;
        chosen[pi] = static_cast<u32>(it - values.begin());
    }
    u32 offset = 0;
    for (usize i = 0; i < chosen.size(); ++i) {
        offset = offset * static_cast<u32>(t->properties[i].values.size()) + chosen[i];
    }
    *out = static_cast<VoxelState>(t->first_state + offset);
    return true;
}

std::string VoxelRegistry::state_name(u32 state) const {
    if (state >= state_count()) {
        return {};
    }
    const VoxelType& t = type_of(static_cast<VoxelState>(state));
    std::string props;
    u32 offset = state - t.first_state;
    for (usize i = t.properties.size(); i-- > 0;) {
        const VoxelProperty& p = t.properties[i];
        const u32 n = static_cast<u32>(p.values.size());
        props = std::format("{}={}{}{}", p.name, p.values[offset % n], props.empty() ? "" : ",", props);
        offset /= n;
    }
    return props.empty() ? t.name : std::format("{}[{}]", t.name, props);
}

f32 fluid_height(const VoxelRegistry& registry, u32 state, bool covered) {
    const VoxelType& t = registry.type_of(static_cast<VoxelState>(state));
    if ((t.flags & kVoxelFluid) == 0) {
        return 0;
    }
    const u32 level = state - t.first_state;
    if (covered || (t.flow.reach != 0 && level > t.flow.reach)) {
        return 1;
    }
    return t.flow.reach == 0 || level == 0 ? 0.875f
                                           : static_cast<f32>(1 + 13 * level / (t.flow.reach + 1)) / 16.0f;
}

} // namespace vf::world
