#pragma once

#include "core/types.h"
#include "model/model.h"

#include <string>
#include <string_view>

// Model files (docs/architecture/11-voxel-editor.md, "Файл"):
//   <name>.vfmodel.toml  text: format version, name, voxel size, palette, parts (people and AI edit it,
//                        git shows a readable diff)
//   <name>.vfmodel.bin   voxels of all parts: bricks in canonical form, one zstd frame
// Saving compacts the volumes first, so equal models give byte-identical files.
namespace vf::model {

constexpr u32 kModelFormatVersion = 1;
constexpr std::string_view kModelExt = ".vfmodel.toml";
constexpr std::string_view kModelBinExt = ".vfmodel.bin";

bool is_model_path(std::string_view path); // ends with .vfmodel.toml
std::string bin_path_for(std::string_view toml_path);

// In-memory forms (tests, recipes).
std::string model_to_toml(const Model& m, u32 active_part, std::string_view bin_file_name);
std::string model_to_bin(const Model& m);
// Parses and validates both files; errors name the file, line and what to fix.
bool model_from_files(std::string_view toml_text, std::string_view toml_path, std::string_view bin_data,
                      Model* out, u32* active_part, std::string* error);

bool save_model(Model& m, u32 active_part, std::string_view path, usize* toml_bytes, usize* bin_bytes,
                std::string* error);
bool load_model(std::string_view path, Model* out, u32* active_part, std::string* error);

} // namespace vf::model
