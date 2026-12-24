// Particles of the packs (engine/src/app/particles).
#include "app/engine.h"
#include "core/strings.h"
#include "test.h"

#include <algorithm>
#include <memory>
#include <string>

namespace {

using namespace vf;
using vf::test::Runner;

struct World {
    std::unique_ptr<VfEngine> holder = std::make_unique<VfEngine>();
    VfEngine& e = *holder;
    std::string error;
    bool ok = false;

    World() {
        e.jobs.start(1);
        e.command_buffer.reset(&e.world, 0, true);
        register_entity_types(e);
        e.args.content = {"examples/content/nature"};
        ok = load_voxel_content(e, e.args.content) && load_particles(e, &error);
        world::VoxelState stone = 0;
        ok = ok && e.voxels.registry.find_state("nature:stone", &stone, &error);
        e.voxels.world.create_chunk({0, 0, 0});
        e.voxels.world.fill_box({{0, 0, 0}, {31, 3, 31}}, world::kBlocks, stone);
    }
    void tick(u32 n = 1) {
        for (u32 i = 0; i < n; ++i) {
            e.events.begin_tick(++e.tick);
            run_particles(e);
        }
    }
    bool burst(const char* name, f32 amount = 1) {
        VfBurst b{{16, 6, 16}, 0, {0, 1, 0}, strings::intern(name), 0, amount};
        return throw_burst(e, b, &error);
    }
};

} // namespace

void run_particle_tests(Runner& t) {
    t.begin("particles: a burst flies, falls on the ground and is gone");
    {
        World w;
        VF_CHECK(t, w.ok);
        VF_CHECK(t, w.burst("nature:sparks"));
        const usize n = w.e.particles.live.size();
        VF_CHECK(t, n >= 12 && n <= 18);
        VF_CHECK(t, w.e.particles.log.back().count == n);
        bool above = true;
        for (u32 i = 0; i < 40; ++i) {
            w.tick();
            above = above &&
                    std::ranges::all_of(w.e.particles.live, [](const Particle& p) { return p.pos.y >= 4; });
        }
        VF_CHECK(t, above); // the ground lies at 4
        VF_CHECK(t, w.e.particles.live.empty());
        VF_CHECK(t, !w.burst("nature:nothing"));
        VF_CHECK(t, w.error.find("particles.list") != std::string::npos);
    }
    t.begin("particles: events and entities throw them, their number is bounded");
    {
        World w;
        const VfBurst b{{16, 6, 16}, 0, {0, 1, 0}, strings::intern("nature:splash"), 0, 1};
        w.e.events.begin_tick(++w.e.tick);
        w.e.events.begin_merge(w.e.tick);
        (void)w.e.events.append(*w.e.events.get(w.e.entities.burst), &b, 1);
        w.e.events.end_merge();
        run_particles(w.e);
        const usize splash = w.e.particles.live.size();
        VF_CHECK(t, splash >= 20 && splash <= 30);
        w.tick(); // events live two ticks, but count once
        VF_CHECK(t, w.e.particles.live.size() == splash);
        w.tick(40);
        VF_CHECK(t, w.e.particles.live.empty());
        VfEntity id = 0;
        w.e.world.create(1, &id);
        const VfTransform at{{10, 8, 10}, {}, 1};
        const VfParticles smoke{strings::intern("nature:smoke"), 1, {}, 0};
        w.e.world.set(id, *w.e.world.component(w.e.entities.transform), &at);
        w.e.world.set(id, *w.e.world.component(w.e.entities.particles), &smoke);
        w.tick(30);
        const usize smoking = w.e.particles.live.size();
        VF_CHECK(t, smoking >= 10 && smoking <= 14); // 12 a second, none is older than its life
        w.e.world.destroy(id);
        w.tick(100);
        VF_CHECK(t, w.e.particles.live.empty());
        for (u32 i = 0; i < 400; ++i) {
            (void)w.burst("nature:shards", 10);
        }
        VF_CHECK(t, w.e.particles.live.size() == ParticleRuntime::kMost);
        VF_CHECK(t, w.e.particles.dropped > 0);
        VF_CHECK(t, w.e.particles.log.size() == 401); // the splash too
    }
}
