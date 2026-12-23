#include "entity/models.h"

#include "core/strings.h"
#include "model/evaluate.h"
#include "model/file.h"
#include "platform/platform.h"
#include "world/voxel_content.h"
#include "world/voxel_registry.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <toml++/toml.hpp>

namespace vf::entity {
namespace {

constexpr std::string_view kExt = ".vfmodel.toml";

ClipInfo clip_info(const model::Clip& c) {
    ClipInfo out;
    out.name = strings::intern(c.name);
    out.clip = &c;
    out.repeats = c.loop != model::Loop::Once;
    const i32 length = std::max(1, c.length);
    const i32 frames = c.loop == model::Loop::PingPong ? 2 * length : length;
    const f32 fps = std::max(0.01f, c.fps);
    out.period = static_cast<f32>(frames) / fps;
    const auto add = [&](i32 frame, const std::string& name) {
        const f32 at = static_cast<f32>(frame) / fps;
        out.events.push_back({out.repeats ? at : std::min(at, out.period), strings::intern(name)});
    };
    for (const model::ClipEvent& e : c.events) {
        const i32 f = std::clamp(e.frame, 0, length);
        if (c.loop == model::Loop::Loop) {
            add(f % length, e.name); // the last frame of a loop is its first one
        } else {
            add(f, e.name);
            if (c.loop == model::Loop::PingPong && f != 0 && f != length) {
                add(2 * length - f, e.name);
            }
        }
    }
    std::stable_sort(out.events.begin(), out.events.end(),
                     [](const ClipInfo::Event& a, const ClipInfo::Event& b) { return a.at < b.at; });
    return out;
}

} // namespace

const ClipInfo* EntityModel::clip(VfStringId clip_name) const {
    for (const ClipInfo& c : clips) {
        if (c.name == clip_name) {
            return &c;
        }
    }
    return nullptr;
}

u32 EntityModel::bone(VfStringId bone_name) const {
    const auto it = std::find(bones.begin(), bones.end(), bone_name);
    return it == bones.end() || bone_name == 0 ? ~0u : static_cast<u32>(it - bones.begin());
}

const ColorSlot* EntityModel::slot(VfStringId slot_name) const {
    const auto it =
        std::find_if(slots.begin(), slots.end(), [&](const ColorSlot& s) { return s.name == slot_name; });
    return it == slots.end() || slot_name == 0 ? nullptr : &*it;
}

u32 tinted(const model::PaletteEntry& color, const model::PaletteEntry& shade, u32 rgb) {
    const u32 was[3] = {color.r, color.g, color.b}, of[3] = {shade.r, shade.g, shade.b};
    u32 out = 0;
    for (u32 i = 0; i < 3; ++i) {
        const u32 to = rgb >> (16 - 8 * i) & 255;
        const u32 v = was[i] == 0 ? to + of[i] : (to * of[i] + was[i] / 2) / was[i];
        out |= std::min(v, 255u) << (16 - 8 * i);
    }
    return out;
}

bool ModelLibrary::add(std::string name, model::Model m, jobs::Pool* pool, std::string* error) {
    const VfStringId id = strings::intern(name);
    if (m_by_id.contains(id)) {
        *error = std::format("entity model '{}' exists twice", name);
        return false;
    }
    EntityModel& e = m_models.emplace_back();
    e.name = std::move(name);
    e.id = id;
    e.model = std::move(m);
    model::evaluate(e.model, pool);
    for (const model::Clip& c : e.model.rig.clips) {
        e.clips.push_back(clip_info(c));
    }
    for (const model::Bone& b : e.model.rig.bones) {
        e.bones.push_back(strings::intern(b.name));
    }
    e.metres = e.model.voxel_size;
    for (u32 i = 1; i < e.model.palette.size(); ++i) { // [0] is the empty voxel
        std::string_view color = e.model.palette[i].name;
        const usize dot = color.rfind('.');
        const bool shade = dot != std::string_view::npos && dot + 1 < color.size() &&
                           color.find_first_not_of("0123456789", dot + 1) == std::string_view::npos;
        color = shade ? color.substr(0, dot) : color;
        const u32 base = color.empty() ? 0 : e.model.find_color(color);
        if (base == 0) {
            continue;
        }
        const VfStringId slot_name = strings::intern(color);
        auto it = std::find_if(e.slots.begin(), e.slots.end(),
                               [&](const ColorSlot& s) { return s.name == slot_name; });
        if (it == e.slots.end()) {
            it = e.slots.insert(it, {slot_name, {base}});
        }
        if (i != base) {
            it->entries.push_back(i);
        }
    }
    f32 far = 0;
    for (const model::Part& p : e.model.parts) {
        e.options.push_back(p.option.empty() ? 0 : strings::intern(p.option));
        const u32 bone = model::part_bone(e.model, p);
        u32 index = ~0u;
        for (u32 i = 0; bone != 0 && i < e.model.rig.bones.size(); ++i) {
            index = e.model.rig.bones[i].id == bone ? i : index;
        }
        e.part_bone.push_back(index);
        const IBox b = p.shown().bounds();
        if (b.empty() || (!p.visible && p.option.empty())) {
            continue;
        }
        const IVec3 lo = b.min + p.offset, hi = b.max + p.offset + IVec3{1, 1, 1};
        const auto most = [](i32 u, i32 v) { return static_cast<f32>(std::max(std::abs(u), std::abs(v))); };
        const f32 x = most(lo.x, hi.x), y = most(lo.y, hi.y), z = most(lo.z, hi.z);
        far = std::max(far, std::sqrt(x * x + y * y + z * z));
    }
    const IBox all = e.model.bounds();
    if (!all.empty()) {
        const IVec3 s = all.size();
        e.footprint = std::clamp(static_cast<f32>(std::max(s.x, s.z)) * 0.55f * e.metres, 0.15f, 2.0f);
    }
    e.radius = far * e.metres * 1.5f; // poses reach further than the model at rest
    e.first_part = m_parts;
    m_parts += static_cast<u32>(e.model.parts.size());
    m_by_id.emplace(id, &e);
    ++m_revision;
    return true;
}

bool ModelLibrary::load(std::span<const world::ContentPack> packs, jobs::Pool* pool,
                        std::vector<std::string>* errors) {
    const usize before = errors->size();
    for (const world::ContentPack& p : packs) {
        const toml::parse_result manifest = toml::parse(p.manifest.text); // checked with the voxel types
        const std::string pack = manifest ? manifest.table()["name"].value_or(std::string()) : std::string();
        const std::string dir = p.dir + "/entities";
        std::vector<std::string> files = platform::dir_list(dir);
        std::erase_if(files, [](const std::string& f) { return !f.ends_with(kExt); });
        std::sort(files.begin(), files.end());
        for (const std::string& file : files) {
            const std::string name = file.substr(0, file.size() - kExt.size()), path = dir + "/" + file;
            std::string error;
            model::Model m;
            u32 active = 0;
            if (!world::is_voxel_identifier(name)) {
                errors->push_back(path + ": the name may hold only a-z, 0-9 and _");
            } else if (!model::load_model(path, &m, &active, &error)) {
                errors->push_back(error);
            } else if (!add(pack + ":" + name, std::move(m), pool, &error)) {
                errors->push_back(path + ": " + error);
            } else {
                m_models.back().path = path;
            }
        }
    }
    return errors->size() == before;
}

} // namespace vf::entity
