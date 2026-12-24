#pragma once

#include "app/creatures.h"
#include "core/noise.h"
#include "ecs/world.h"
#include "world/light_probe.h"

// What senses and appearing have in common; for app/creatures.cpp and app/creature_spawns.cpp only.
namespace vf::creature {

IVec3 cell_of(const VfDVec3& p);
f32 brightness(const VfEngine& e, world::LightProbe& probe, const VfDVec3& at); // 0..15, as it is now
bool hour_fits(const VfEngine& e, f32 from, f32 to);
bool light_fits(f32 bright, i32 light, i32 dark);
f32 roll(u64* dice); // 0..1
f32 roll(u64* dice, f32 lo, f32 hi);
// The floor closest to the height of `p` in its column.
bool floor_at(world::Cells& cells, const nav::Walker& w, VfDVec3* p, i32 reach);

using Components = std::vector<std::pair<const ecs::ComponentEntry*, std::vector<u8>>>;
bool components(const VfEngine& e, const CreatureKind& k, Components* out, std::string* why); // `with`

} // namespace vf::creature
