#pragma once

#include "core/types.h"
#include "model/model.h"

#include <string>
#include <string_view>

// MagicaVoxel .vox import and export (docs/architecture/11-voxel-editor.md, "Файл").
//
// Mapping: .vox is Z-up, the engine is Y-up: engine (x, y, z) = vox (x, z, -y), a rotation, so
// shapes are not mirrored. Every shape instance of the scene graph becomes a part (name from the
// transform node's _name, hidden from _hidden); node translations and rotations are applied voxel by
// voxel (pivot: size / 2, integer division). Palette indices 1..255 map one to one, MATL materials
// to diffuse / metal / glass / emissive with _rough and _emit.
//
// Export writes one shape per non-empty part at its place in the model. Lost on export: palette
// names, part parents and locks, colours beyond 255 (export fails), parts larger than 256 voxels
// along an axis (export fails). Import -> export -> import gives the same model.hash.
namespace vf::model {

bool vox_import(std::string_view data, std::string_view name, Model* out, std::string* error);
bool vox_export(const Model& m, std::string* out, std::string* error);

bool vox_import_file(std::string_view path, Model* out, std::string* error);
bool vox_export_file(const Model& m, std::string_view path, usize* bytes, std::string* error);

} // namespace vf::model
