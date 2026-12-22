#include "model/evaluate.h"

#include "vf/vf_api.h"

#include "core/noise.h"
#include "jobs/pool.h"

#include <algorithm>
#include <atomic>

namespace vf::model {
namespace {

const Part* operand_of(const Model& m, const Modifier& mod) {
    const u32 id = modifier_operand(mod);
    return id != 0 ? m.find_part(id) : nullptr;
}

// What the results depend on: the part's voxels, its enabled modifiers and, for booleans, the other
// part's key and relative place. Each part is computed once per use of this object.
class Keys {
  public:
    explicit Keys(const Model& m) : m_model(m), m_keys(m.parts.size(), 0) {}

    u64 of(const Part& p) {
        const usize i = static_cast<usize>(&p - m_model.parts.data());
        if (m_keys[i] != 0) {
            return m_keys[i]; // 1 while it is being computed: a cycle ends here (the commands and the
        } // file reader refuse cycles)
        m_keys[i] = 1;
        u64 h = noise::mix(p.volume.revision());
        for (const Modifier& mod : p.modifiers) {
            if (!mod.enabled) {
                continue;
            }
            h = noise::mix(h ^ modifier_hash(mod));
            if (const Part* o = operand_of(m_model, mod)) {
                const IVec3 d = p.offset - o->offset;
                h = noise::hash3(h ^ of(*o), d.x, d.y, d.z);
            }
        }
        return m_keys[i] = std::max<u64>(h, 2);
    }

  private:
    const Model& m_model;
    std::vector<u64> m_keys;
};

// Replaces the content of a result brick by brick, so that a renderer sees only what changed.
void install(PartResult& r, voxel::Volume&& now, std::vector<std::pair<u32, std::string>>&& errors, u64 key) {
    for (const IVec3 b : r.volume.sorted_bricks()) {
        if (!now.find_brick(b)) {
            r.volume.put_brick(b, voxel::Brick{});
        }
    }
    for (const IVec3 b : now.sorted_bricks()) {
        const voxel::Brick* old = r.volume.find_brick(b);
        const voxel::Brick* fresh = now.find_brick(b);
        if (!old || !old->same_storage(*fresh)) {
            r.volume.put_brick(b, *fresh);
        }
    }
    r.errors = std::move(errors);
    r.key = key;
}

void evaluate_part(Model& m, Part& p, Keys& keys, jobs::Pool* pool, usize depth) {
    if (!p.modified()) {
        if (p.result.key != 0) {
            p.result = PartResult{}; // no modifiers left: free the memory
        }
        return;
    }
    const u64 key = keys.of(p);
    if (p.result.key == key) {
        return;
    }
    for (const Modifier& mod : p.modifiers) {
        const Part* o = mod.enabled ? operand_of(m, mod) : nullptr;
        if (o && depth < m.parts.size()) {
            evaluate_part(m, *m.find_part(o->id), keys, pool, depth + 1);
        }
    }
    voxel::Volume now;
    std::vector<std::pair<u32, std::string>> errors;
    evaluate_stack(m, p, p.modifiers.size(), pool, &now, &errors);
    install(p.result, std::move(now), std::move(errors), key);
}

// Part `part` takes voxels from `on`, directly or through other parts. Disabled modifiers count:
// they can be enabled again.
bool depends_on(const Model& m, u32 part, u32 on) {
    std::vector<u32> seen{part};
    for (usize i = 0; i < seen.size(); ++i) {
        const Part* p = m.find_part(seen[i]);
        for (usize k = 0; p && k < p->modifiers.size(); ++k) {
            const u32 o = modifier_operand(p->modifiers[k]);
            if (o == on && o != 0) {
                return true;
            }
            if (o != 0 && std::find(seen.begin(), seen.end(), o) == seen.end()) {
                seen.push_back(o);
            }
        }
    }
    return false;
}

} // namespace

void evaluate(Model& m, jobs::Pool* pool) {
    Keys keys(m);
    for (Part& p : m.parts) {
        evaluate_part(m, p, keys, pool, 0);
    }
}

void evaluate_stack(const Model& m, const Part& part, usize count, jobs::Pool* pool, voxel::Volume* out,
                    std::vector<std::pair<u32, std::string>>* errors) {
    voxel::Volume current;
    const voxel::Volume* from = &part.volume;
    for (usize i = 0; i < std::min(count, part.modifiers.size()); ++i) {
        const Modifier& mod = part.modifiers[i];
        if (!mod.enabled) {
            continue;
        }
        const Part* o = operand_of(m, mod);
        voxel::Volume next;
        std::string error;
        if (!apply_modifier(*from, mod, o ? &o->shown() : nullptr, o ? part.offset - o->offset : IVec3{},
                            pool, &next, &error)) {
            errors->push_back({mod.id, std::move(error)});
            continue; // skipped: the next modifier takes what this one was given
        }
        current = std::move(next);
        from = &current;
    }
    if (from == &part.volume) {
        for (const IVec3 b : part.volume.sorted_bricks()) {
            out->put_brick(b, *part.volume.find_brick(b));
        }
    } else {
        *out = std::move(current);
    }
}

const std::string* modifier_error(const Part& p, u32 id) {
    for (const auto& [mod, text] : p.result.errors) {
        if (mod == id) {
            return &text;
        }
    }
    return nullptr;
}

bool operand_allowed(const Model& m, u32 part, u32 operand) {
    return part != operand && !depends_on(m, operand, part);
}

void replace_operand(Model& m, u32 gone, u32 successor) {
    for (Part& p : m.parts) {
        for (Modifier& mod : p.modifiers) {
            if (modifier_operand(mod) == gone && gone != 0) {
                set_modifier_operand(mod, 0);
                if (successor != 0 && operand_allowed(m, p.id, successor)) {
                    set_modifier_operand(mod, successor);
                }
            }
        }
    }
}

// ---- background ----

struct BackgroundEvaluator::Job {
    u32 doc = 0;
    Model model; // a copy of the parts that are evaluated and of their operands
    std::vector<u32> parts;
    jobs::Pool* pool = nullptr;
    std::atomic<bool> done{false};
};

void BackgroundEvaluator::update(Model* m, u32 doc, jobs::Pool& pool) {
    if (m_job) {
        if (!m_job->done.load(std::memory_order_acquire)) {
            return;
        }
        const std::shared_ptr<Job> job = std::move(m_job);
        m_job.reset();
        if (m && job->doc == doc) {
            for (const u32 id : job->parts) {
                Part* p = m->find_part(id);
                Part* r = job->model.find_part(id);
                // An older result is shown too: while a brush moves, the view follows with a delay.
                if (p && r && p->modified() && p->result.key != Keys(*m).of(*p)) {
                    install(p->result, std::move(r->result.volume), std::move(r->result.errors),
                            r->result.key);
                }
            }
        }
    }
    if (!m) {
        return;
    }
    std::vector<u32> stale;
    Keys keys(*m);
    for (Part& p : m->parts) {
        if (!p.modified()) {
            evaluate_part(*m, p, keys, nullptr, 0); // frees the result
        } else if (p.result.key != keys.of(p)) {
            stale.push_back(p.id);
        }
    }
    if (stale.empty()) {
        return;
    }
    // The parts to compute and everything they take voxels from.
    std::vector<u32> wanted = stale;
    for (usize i = 0; i < wanted.size(); ++i) {
        for (const Modifier& mod : m->find_part(wanted[i])->modifiers) {
            const u32 o = modifier_operand(mod);
            if (o != 0 && m->find_part(o) && std::find(wanted.begin(), wanted.end(), o) == wanted.end()) {
                wanted.push_back(o);
            }
        }
    }
    auto job = std::make_shared<Job>();
    job->doc = doc;
    job->parts = std::move(stale);
    job->pool = &pool;
    for (const u32 id : wanted) {
        const Part& p = *m->find_part(id);
        Part c;
        c.id = p.id;
        c.offset = p.offset;
        c.modifiers = p.modifiers;
        // The revision goes along with the voxels, so the job computes the same keys.
        (void)p.volume.revision();
        c.volume = p.volume;
        c.volume.attach_journal(nullptr);
        job->model.parts.push_back(std::move(c));
    }
    m_job = job;
    pool.spawn(
        VF_PRIORITY_HIGH,
        [](void* user) {
            const std::unique_ptr<std::shared_ptr<Job>> own(static_cast<std::shared_ptr<Job>*>(user));
            evaluate((*own)->model, (*own)->pool);
            (*own)->done.store(true, std::memory_order_release);
        },
        new std::shared_ptr<Job>(job));
}

} // namespace vf::model
