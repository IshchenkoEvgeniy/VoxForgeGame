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

// 2: modifiers (ADR-046); 3: bones, clips, pivots, references (ADR-049). Older versions are read.
constexpr u32 kModelFormatVersion = 3;
constexpr std::string_view kModelExt = ".vfmodel.toml";
constexpr std::string_view kModelBinExt = ".vfmodel.bin";

bool is_model_path(std::string_view path); // ends with .vfmodel.toml
std::string bin_path_for(std::string_view toml_path);

// Incremental versions (Ctrl+Alt+S, model.save {incremental}): robot.vfmodel.toml -> robot_001.vfmodel.toml,
// robot_007.vfmodel.toml -> robot_008.vfmodel.toml; a trailing _NNN (3+ digits) is the version and
// keeps its width. Returns the first version for which `exists` is false for both files; empty if
// the path is not a model path.
using PathExistsFn = bool (*)(std::string_view path);
std::string next_version_path(std::string_view path, PathExistsFn exists);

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
