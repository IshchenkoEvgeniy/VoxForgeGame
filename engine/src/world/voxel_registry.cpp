#include "world/voxel_registry.h"

#include <algorithm>
#include <format>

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

} // namespace

bool is_voxel_identifier(std::string_view s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
    });
}

VoxelRegistry::VoxelRegistry() {
    std::string error;
    (void)build({}, &error); // cannot fail without types
}

bool VoxelRegistry::build(std::vector<VoxelType> types, std::string* error) {
    std::sort(types.begin(), types.end(),
              [](const VoxelType& a, const VoxelType& b) { return a.name < b.name; });
    types.insert(types.begin(), air_type());

    u32 next = 0;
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
        if (count > kMaxVoxelStates - next) {
            *error = std::format("too many voxel states: '{}' does not fit into the limit of {}", t.name,
                                 kMaxVoxelStates);
            return false;
        }
        t.first_state = static_cast<VoxelState>(next);
        t.state_count = count;
        t.default_state = static_cast<VoxelState>(next + def);
        t.flags = static_cast<u8>(t.flags & ~kVoxelOccludes);
        if ((t.flags & kVoxelOpaque) && (t.flags & kVoxelFullCube)) {
            t.flags |= kVoxelOccludes;
        }
        next += count;
    }

    m_types = std::move(types);
    m_type_of.clear();
    m_flags.clear();
    m_light_filter.clear();
    for (usize i = 0; i < m_types.size(); ++i) {
        const VoxelType& t = m_types[i];
        m_type_of.insert(m_type_of.end(), t.state_count, static_cast<u16>(i));
        m_flags.insert(m_flags.end(), t.state_count, t.flags);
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
        m_light_filter.insert(m_light_filter.end(), t.state_count, t.light_filter);
    }
    return true;
}

const VoxelType* VoxelRegistry::find_type(std::string_view name) const {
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
        *error = std::format("unknown voxel type '{}'", type_name);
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
