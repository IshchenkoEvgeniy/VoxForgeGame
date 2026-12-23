#include "model/history.h"

#include "core/assert.h"
#include "core/bytes.h"
#include "core/compress.h"
#include "model/session.h"
#include "voxel/brick_io.h"

#include <algorithm>

namespace vf::model {
namespace {

bool palette_equal(const PaletteEntry& a, const PaletteEntry& b) {
    return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a && a.material == b.material &&
           a.roughness == b.roughness && a.emission == b.emission && a.name == b.name;
}

usize meta_bytes(const ModelMeta& m) {
    usize n = sizeof(ModelMeta) + m.name.size();
    for (const PaletteEntry& e : m.palette) {
        n += sizeof(PaletteEntry) + e.name.size();
    }
    for (const PartMeta& p : m.parts) {
        n += sizeof(PartMeta) + p.name.size() + p.modifiers.size() * sizeof(Modifier);
    }
    return n + m.rig.bytes() + m.references.size() * sizeof(Reference) +
           m.pose.bones.size() * sizeof(BonePose);
}

} // namespace

bool meta_equal(const ModelMeta& a, const ModelMeta& b) {
    if (a.name != b.name || a.voxel_size != b.voxel_size || a.next_part_id != b.next_part_id ||
        a.active_part != b.active_part || a.parts != b.parts || !(a.rig == b.rig) ||
        a.references != b.references || a.next_reference_id != b.next_reference_id || !(a.pose == b.pose) ||
        a.palette.size() != b.palette.size()) {
        return false;
    }
    for (usize i = 0; i < a.palette.size(); ++i) {
        if (!palette_equal(a.palette[i], b.palette[i])) {
            return false;
        }
    }
    return true;
}

ModelMeta capture_meta(const Document& d) {
    ModelMeta m;
    m.name = d.model.name;
    m.voxel_size = d.model.voxel_size;
    m.palette = d.model.palette;
    m.next_part_id = d.model.next_part_id;
    m.active_part = d.active_part;
    m.parts.reserve(d.model.parts.size());
    for (const Part& p : d.model.parts) {
        m.parts.push_back({p.id, p.name, p.parent, p.offset, p.visible, p.locked, p.modifiers,
                           p.next_modifier_id, p.bone, p.has_pivot, p.pivot, p.option});
    }
    m.rig = d.model.rig;
    m.references = d.model.references;
    m.next_reference_id = d.model.next_reference_id;
    m.pose = d.pose;
    return m;
}

void restore_meta(Document& d, const ModelMeta& meta) {
    Model& m = d.model;
    m.name = meta.name;
    m.voxel_size = meta.voxel_size;
    m.palette = meta.palette;
    m.next_part_id = meta.next_part_id;
    d.active_part = meta.active_part;
    std::vector<Part> parts;
    parts.reserve(meta.parts.size());
    for (const PartMeta& pm : meta.parts) {
        Part p;
        if (Part* old = m.find_part(pm.id)) {
            p = std::move(*old);
        }
        p.id = pm.id;
        p.name = pm.name;
        p.parent = pm.parent;
        p.offset = pm.offset;
        p.visible = pm.visible;
        p.locked = pm.locked;
        p.modifiers = pm.modifiers;
        p.next_modifier_id = pm.next_modifier_id;
        p.bone = pm.bone;
        p.has_pivot = pm.has_pivot;
        p.pivot = pm.pivot;
        p.option = pm.option;
        parts.push_back(std::move(p));
    }
    m.parts = std::move(parts);
    m.rig = meta.rig;
    m.references = meta.references;
    m.next_reference_id = meta.next_reference_id;
}

void switch_meta(Document& d, const ModelMeta& from, const ModelMeta& to) {
    const bool clips = !(from.rig == to.rig);
    restore_meta(d, to);
    if (!(from.pose == to.pose)) {
        d.pose = to.pose;
    }
    std::erase_if(d.pose.bones, [&](const BonePose& p) { return !d.model.rig.find_bone(p.bone); });
    const Clip* c = d.model.rig.find_clip(d.clip);
    if (!c) {
        d.clip = 0;
        d.frame = 0;
    } else if (clips && from.pose == to.pose) {
        apply_clip(*c, d.frame, &d.pose); // the keys changed under the shown frame
    }
}

namespace {

// Unpacks a part delta and puts the "before" (undo) or "after" (redo) bricks back.
void apply_delta(Part& part, const PartDelta& pd, bool undo) {
    std::string raw, error;
    const bool ok = compress::zstd_decompress(pd.packed, usize{1} << 34, &raw, &error);
    VF_ASSERT(ok, "history delta does not decompress");
    if (!ok) {
        return;
    }
    std::vector<u16> scratch(voxel::kBrickVolume);
    ByteReader r(raw);
    for (u32 i = 0; i < pd.bricks; ++i) {
        const u64 key = r.get<u64>();
        const u8 flags = r.get<u8>();
        voxel::Brick before, after;
        if ((flags & 1) && !voxel::read_brick(r, &before, scratch.data(), &error)) {
            break;
        }
        if ((flags & 2) && !voxel::read_brick(r, &after, scratch.data(), &error)) {
            break;
        }
        // One entry per brick in a step (the journal keeps the first write), so order does not matter.
        part.volume.put_brick(voxel::brick_from_key(key), undo ? std::move(before) : std::move(after));
    }
    VF_ASSERT(r.ok() && r.remaining() == 0, "history delta is corrupt");
}
} // namespace

u64 HistoryStep::bricks() const {
    u64 n = 0;
    for (const PartDelta& p : parts) {
        n += p.bricks;
    }
    return n;
}

void History::begin_group(Document& d, std::string_view label, std::string_view source) {
    begin(d, label, source, "");
    m_grouping = true;
    m_group.clear();
}

void History::begin(Document& d, std::string_view label, std::string_view source, std::string_view args) {
    if (m_depth++ > 0) {
        if (m_grouping && m_depth == 2) { // a command of a group: kept for model.recipe.record
            m_group.push_back({std::string(label), std::string(args)});
        }
        return; // nested: part of the outer step
    }
    m_label = std::string(label);
    m_source = std::string(source);
    m_args = std::string(args);
    m_meta_before = capture_meta(d);
    m_journals.clear();
}

void History::track(Part& part) {
    VF_ASSERT(m_depth > 0, "History::track outside begin/end");
    if (m_depth == 0 || part.volume.journal()) {
        return;
    }
    part.volume.attach_journal(&m_journals[part.id]);
}

bool History::end(Document& d) {
    VF_ASSERT(m_depth > 0, "History::end without begin");
    if (m_depth == 0 || --m_depth > 0) {
        return false;
    }
    m_grouping = false; // a group ends with its outermost end()
    HistoryStep step;
    for (auto& [id, journal] : m_journals) {
        Part* part = d.model.find_part(id);
        if (part) {
            part->volume.attach_journal(nullptr);
        }
        PartDelta delta{id, 0, {}};
        ByteWriter w;
        for (voxel::BrickJournal::Entry& e : journal.entries) {
            const voxel::Brick* now = part ? part->volume.find_brick(voxel::brick_from_key(e.key)) : nullptr;
            if (!e.existed && !now) {
                continue; // created and erased again within the step
            }
            if (e.existed && now && e.before.same_content(*now)) {
                continue; // written but unchanged (e.g. a fill with the colour already there)
            }
            w.put<u64>(e.key);
            w.put<u8>(static_cast<u8>((e.existed ? 1 : 0) | (now ? 2 : 0)));
            if (e.existed) {
                voxel::write_brick(e.before, w);
            }
            if (now) {
                voxel::write_brick(*now, w);
            }
            ++delta.bricks;
        }
        if (delta.bricks > 0) {
            delta.packed = compress::zstd_compress(w.buffer(), compress::kLevelFast);
            step.bytes += sizeof(PartDelta) + delta.packed.size();
            step.parts.push_back(std::move(delta));
        }
    }
    m_journals.clear();
    ModelMeta after = capture_meta(d);
    if (!meta_equal(m_meta_before, after)) {
        step.has_meta = true;
        step.bytes += meta_bytes(m_meta_before) + meta_bytes(after);
        step.meta_before = std::move(m_meta_before);
        step.meta_after = std::move(after);
    }
    if (step.parts.empty() && !step.has_meta) {
        m_group.clear();
        return false;
    }
    // A new step drops the redo tail.
    for (usize i = m_pos; i < m_steps.size(); ++i) {
        m_bytes -= m_steps[i].bytes;
    }
    m_steps.resize(m_pos);
    step.seq = m_next_seq++;
    step.label = std::move(m_label);
    step.source = std::move(m_source);
    step.args = std::move(m_args);
    step.group = std::move(m_group);
    for (const HistoryStep::SubCommand& c : step.group) {
        step.bytes += c.cmd.size() + c.args.size();
    }
    step.bytes += step.args.size() + step.label.size();
    m_bytes += step.bytes;
    m_steps.push_back(std::move(step));
    m_pos = m_steps.size();
    evict();
    return true;
}

void History::evict() {
    // The newest step always stays, even if it alone exceeds the budget.
    usize drop = 0;
    while (m_bytes > m_budget && drop + 1 < m_steps.size() && drop < m_pos) {
        m_bytes -= m_steps[drop].bytes;
        ++drop;
    }
    if (drop > 0) {
        m_steps.erase(m_steps.begin(), m_steps.begin() + static_cast<std::ptrdiff_t>(drop));
        m_pos -= drop;
        m_evicted += drop;
    }
}

bool History::undo(Document& d) {
    if (m_depth > 0 || m_pos == 0) {
        return false;
    }
    const HistoryStep& s = m_steps[--m_pos];
    if (s.has_meta) {
        switch_meta(d, s.meta_after, s.meta_before);
    }
    for (const PartDelta& pd : s.parts) {
        if (Part* part = d.model.find_part(pd.part)) {
            apply_delta(*part, pd, true);
        }
    }
    return true;
}

bool History::redo(Document& d) {
    if (m_depth > 0 || m_pos >= m_steps.size()) {
        return false;
    }
    const HistoryStep& s = m_steps[m_pos++];
    if (s.has_meta) {
        switch_meta(d, s.meta_before, s.meta_after);
    }
    for (const PartDelta& pd : s.parts) {
        if (Part* part = d.model.find_part(pd.part)) {
            apply_delta(*part, pd, false);
        }
    }
    return true;
}

void History::clear() {
    m_steps.clear();
    m_pos = 0;
    m_bytes = 0;
}

} // namespace vf::model
