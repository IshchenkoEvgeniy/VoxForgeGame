#include "model/history.h"

#include "core/assert.h"
#include "model/session.h"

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
        n += sizeof(PartMeta) + p.name.size();
    }
    return n;
}

} // namespace

bool meta_equal(const ModelMeta& a, const ModelMeta& b) {
    if (a.name != b.name || a.voxel_size != b.voxel_size || a.next_part_id != b.next_part_id ||
        a.active_part != b.active_part || a.parts != b.parts || a.palette.size() != b.palette.size()) {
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
        m.parts.push_back({p.id, p.name, p.parent, p.offset, p.visible, p.locked});
    }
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
        parts.push_back(std::move(p));
    }
    m.parts = std::move(parts);
}

u64 HistoryStep::bricks() const {
    u64 n = 0;
    for (const PartDelta& p : parts) {
        n += p.bricks.size();
    }
    return n;
}

void History::begin(Document& d, std::string_view label, std::string_view source) {
    if (m_depth++ > 0) {
        return; // nested: part of the outer step
    }
    m_label = std::string(label);
    m_source = std::string(source);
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
    HistoryStep step;
    for (auto& [id, journal] : m_journals) {
        Part* part = d.model.find_part(id);
        if (part) {
            part->volume.attach_journal(nullptr);
        }
        PartDelta delta{id, {}};
        for (voxel::BrickJournal::Entry& e : journal.entries) {
            const voxel::Brick* now = part ? part->volume.find_brick(voxel::brick_from_key(e.key)) : nullptr;
            if (!e.existed && !now) {
                continue; // created and erased again within the step
            }
            if (e.existed && now && e.before.same_content(*now)) {
                continue; // written but unchanged (e.g. a fill with the colour already there)
            }
            BrickDelta bd{e.key, e.existed, now != nullptr, std::move(e.before), now ? *now : voxel::Brick{}};
            step.bytes += sizeof(BrickDelta) + bd.before.memory_bytes() + bd.after.memory_bytes();
            delta.bricks.push_back(std::move(bd));
        }
        if (!delta.bricks.empty()) {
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
        restore_meta(d, s.meta_before);
    }
    for (const PartDelta& pd : s.parts) {
        if (Part* part = d.model.find_part(pd.part)) {
            for (auto it = pd.bricks.rbegin(); it != pd.bricks.rend(); ++it) {
                part->volume.put_brick(voxel::brick_from_key(it->key), it->before_exists ? it->before : voxel::Brick{});
            }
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
        restore_meta(d, s.meta_after);
    }
    for (const PartDelta& pd : s.parts) {
        if (Part* part = d.model.find_part(pd.part)) {
            for (const BrickDelta& b : pd.bricks) {
                part->volume.put_brick(voxel::brick_from_key(b.key), b.after_exists ? b.after : voxel::Brick{});
            }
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
