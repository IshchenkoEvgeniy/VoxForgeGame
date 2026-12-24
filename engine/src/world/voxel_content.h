#pragma once

#include "core/types.h"
#include "world/voxel_registry.h"

#include <span>
#include <string>
#include <vector>

// Voxel types from content packs (docs/architecture/08-persistence-content.md, "Контент"):
//   <pack>/pack.toml       name, version, depends
//   <pack>/voxels/*.toml   one table per type: [granite] is "<pack>:granite"
//   <pack>/models/<type>.toml  the geometry of a type (chapter 08); without one it is a cube
//   <pack>/textures/*.png  pictures of the types: textures = "granite" or "<pack>:granite"
//   <pack>/resources/*.toml values of the game's resources: ["mygame:movement"] walk = 4.3
//   <pack>/worldgen/*.toml terrain recipes (worldgen/terrain.h)
//   <pack>/sounds/*.toml   sounds and their .wav files (app/sounds.h)
//   <pack>/structures/*.toml groups of voxels that terrains put on the ground: trees, boulders
// Loading is strict: unknown keys, missing references and wrong types are errors with file and line.
namespace vf::world {

struct ContentFile {
    std::string path; // for messages
    std::string text;
};

struct ContentPack {
    ContentFile manifest;
    std::vector<ContentFile> voxels;
    std::vector<ContentFile> models;   // block models of types by file name, parsed by blocks/world_blocks.h
    std::vector<ContentFile> worldgen; // parsed by worldgen/terrain.h
    std::vector<ContentFile> structures; // too
    std::vector<ContentFile> resources;  // applied by app/voxels.cpp once the game is there
    std::string dir;
    std::vector<std::string> textures; // names of textures/*.png without the extension, sorted
};

// The *.toml files of a folder in name order; `folder` ends with a slash. No folder: no files.
[[nodiscard]] bool read_content_folder(const std::string& folder, std::vector<ContentFile>* out,
                                       std::string* error);
// Reads a pack folder. Files are taken in name order.
[[nodiscard]] bool read_content_pack(std::string_view dir, ContentPack* out, std::string* error);

// Parses and validates all packs together and builds the registry. Collects every error it can
// find, not just the first one; on failure `out` is unchanged.
[[nodiscard]] bool load_voxel_types(std::span<const ContentPack> packs, VoxelRegistry* out,
                                    std::vector<std::string>* errors);

} // namespace vf::world
