// The stand as the game would show it (chapter 11, B3; ADR-054): the open families are baked in memory
// into content packs, loaded by the code that loads the packs of a game, and the blocks of the stand put
// into a small voxel world of its own. Nothing is written to disk.
#include "app/stand_game.h"

#include "app/engine.h"
#include "core/log.h"
#include "render/renderer.h"

#include <format>

namespace vf {

namespace {

// Pack "f<i>" for the i-th family: names of types in different families may be equal.
bool load_game(const blocks::Library& library, StandGame* g, std::string* error) {
    std::vector<world::ContentPack> packs(1);
    packs[0].manifest = {"stand/pack.toml", "name = \"stand\"\n"};
    packs[0].voxels.push_back({"stand/voxels/missing.toml", "[missing]\ncolor = \"#ff00c8\"\n"});
    for (usize i = 0; i < library.families().size(); ++i) {
        const blocks::LoadedFamily& f = *library.families()[i];
        world::ContentPack p;
        p.manifest = {f.source.name + "/pack.toml", std::format("name = \"f{}\"\n", i)};
        p.dir = f.source.name;
        for (blocks::BakedFile& b : blocks::bake_family(f.source, f.blocks)) {
            const usize slash = b.path.find('/') + 1;
            if (b.path.starts_with("textures/")) {
                auto image = std::make_shared<model::Image>();
                if (!model::decode_image(b.text, image.get(), error)) {
                    return false;
                }
                p.textures.push_back(b.path.substr(slash, b.path.size() - slash - 4));
                g->images.insert_or_assign(b.path.substr(slash), std::move(image));
            } else {
                auto& to = b.path.starts_with("models/") ? p.models : p.voxels;
                to.push_back({f.source.name + "/" + b.path, std::move(b.text)});
            }
        }
        packs.push_back(std::move(p));
    }
    std::vector<std::string> errors;
    if (!world::load_voxel_types(packs, &g->registry, &errors) ||
        !g->blocks.load(packs, g->registry, &errors, &g->images)) {
        *error = errors.empty() ? "the baked families do not load" : errors[0];
        return false;
    }
    return g->registry.find_state("stand:missing", &g->missing, error);
}

// The state of the registry that a block id of the stand stands for.
u32 state_of(const BlocksRuntime& b, const StandGame& g, u16 id) {
    const blocks::Cell c = b.bench.cell(id);
    const blocks::LoadedFamily* family = b.bench.family(id);
    for (usize i = 0; id != 0 && c.type && i < b.library.families().size(); ++i) {
        if (b.library.families()[i].get() == family) {
            const world::VoxelType* t = g.registry.find_type(std::format("f{}:{}", i, c.type->name));
            return t && c.state < t->state_count ? t->first_state + c.state : g.missing;
        }
    }
    return id == 0 ? 0u : u32{g.missing};
}

} // namespace

StandGame* sync_stand_game(VfEngine& e) {
    BlocksRuntime& b = e.blocks;
    if (!b.game || b.game->revision != b.library.revision() || !(b.game->size == b.bench.size())) {
        const u32 epoch = b.game ? b.game->epoch + 1 : 1; // 0 is the world of the engine
        b.game = std::make_shared<StandGame>();
        StandGame& g = *b.game;
        g.revision = b.library.revision();
        g.epoch = epoch;
        g.size = b.bench.size();
        std::string error;
        g.ok = load_game(b.library, &g, &error);
        if (!g.ok) {
            VF_WARN("blocks", "the stand as in the game: {}", error);
        }
        g.shown.assign(b.bench.cells().size(), 0);
        for (i32 i = 0; g.ok && i < (g.size.x + 31) / 32 * ((g.size.z + 31) / 32); ++i) {
            const i32 across = (g.size.x + 31) / 32;
            (void)g.world.create_chunk({i % across, 0, i / across}); // a stand is at most 16 high
        }
    }
    StandGame& g = *b.game;
    if (!g.ok) {
        return nullptr;
    }
    const std::vector<u16>& cells = b.bench.cells();
    u16 last = 0;
    u32 state = 0;
    for (usize i = 0; i < cells.size(); ++i) {
        if (cells[i] == g.shown[i]) {
            continue;
        }
        if (cells[i] != last) {
            last = cells[i];
            state = state_of(b, g, last);
        }
        (void)g.world.set(b.bench.pos(i), world::kBlocks, last == 0 ? 0 : state);
        g.shown[i] = cells[i];
    }
    return &g;
}

void apply_game_look(VfEngine& e, render::Scene* s) {
    if (s->light.shading != render::Shading::Game || s->xray || s->clip || !s->model || !e.blocks.open ||
        s->doc != e.blocks.doc) {
        return; // other models: only the light of the game
    }
    StandGame* g = sync_stand_game(e);
    if (!g) {
        return; // the voxels stay
    }
    const IVec3 o = stand_origin(e);
    s->world.world = &g->world;
    s->world.registry = &g->registry;
    s->world.blocks = &g->blocks;
    s->world.images = &g->images;
    s->world.epoch = g->epoch;
    s->world.scale = static_cast<f32>(blocks::kCell);
    s->world.origin = {static_cast<f32>(o.x), static_cast<f32>(o.y), static_cast<f32>(o.z)};
    const u32 part = s->model->parts[0].id; // the blocks as voxels; models and the figure stay
    std::erase_if(s->instances, [&](const render::PartInstance& in) { return in.part == part; });
}

} // namespace vf
