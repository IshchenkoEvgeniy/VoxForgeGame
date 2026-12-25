#pragma once

#include "worldgen/terrain.h"

#include <memory>
#include <span>
#include <string>
#include <vector>

// Buildings and dungeons that a terrain puts into the world (docs/architecture/06-world-systems.md,
// "Места"; ADR-093). A site lies inside one cell of its grid, so a chunk asks only the cells that it
// touches; where it stands and what it is made of follows from the seed and the cell alone.
namespace vf::worldgen {

struct SitePiece {
    std::shared_ptr<const world::Blueprint> what;
    u32 turns = 0;
    IBox box = IBox::none(); // in the world; its corner is where the blueprint starts
};

struct SiteLayout {
    u32 kind = 0; // index into Terrain::sites
    IBox box = IBox::none();
    std::vector<SitePiece> pieces; // the entrance first, every other one joined to one before it
    std::vector<IBox> open;        // where joined pieces pass into each other
};
using SitePtr = std::shared_ptr<const SiteLayout>;

struct SiteMarker {
    const std::string* name; // of the marker; both live as long as the terrain
    const std::string* site;
    IVec3 pos;
    world::Side facing;
};

// All thread-safe. Layouts are worked out once and kept for a while.
// The site of a kind in a cell of its grid, or null.
SitePtr site_in_cell(const Terrain& t, u64 seed, u32 kind, i32 cell_x, i32 cell_z);
// Sites whose cells reach into the columns of the box (inclusive), y does not count.
void sites_near(const Terrain& t, u64 seed, const IBox& columns, std::vector<SitePtr>* out);
// Draws the part of the sites that lies in a chunk; true if there was any.
bool draw_sites(const Terrain& t, u64 seed, std::span<const SitePtr> sites, IVec3 origin, u32* values);
// No tree starts where a building stands.
bool site_covers(const Terrain& t, std::span<const SitePtr> sites, i32 x, i32 z);
// The markers of all sites inside a box, in an order that depends only on the world.
void site_markers(const Terrain& t, u64 seed, const IBox& box, std::vector<SiteMarker>* out);

} // namespace vf::worldgen
