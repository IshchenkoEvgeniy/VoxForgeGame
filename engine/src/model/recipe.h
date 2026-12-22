#pragma once

#include "core/types.h"

#include <map>
#include <string>
#include <string_view>
#include <vector>

struct yyjson_val;

// Model recipes (docs/architecture/11-voxel-editor.md, "Процедурное моделирование", ADR-032): a
// TOML list of model.* commands with parameters. The model is rebuilt from it as a whole.
//
//   description = "a chair"                  # optional
//   [model]                                  # optional: name, voxel_size, palette (default|empty)
//   name = "chair"
//   [params]                                 # defaults; model.recipe.run {params} overrides them
//   height = 12
//   [[step]]
//   cmd = "model.fill_box"
//   args = { min = [0, 0, 0], max = [7, "=height - 1", 7], color = "$wood" }
//   repeat = 4                               # optional (integer or "=expr"): variable i = 0..n-1
//
// In args strings: "$name" is the parameter's value (any type); "=expr" is a number computed from
// parameters (+ - * / // % ( ), min max abs floor ceil round sqrt); "{expr}" inside other strings is
// replaced by its value ("leg_{i}"), "{{" and "}}" are literal braces. Expansion is deterministic.
namespace vf::model {

struct RecipeStep {
    std::string cmd;
    std::string args; // JSON object, without "model"
    u32 line = 0;     // line in the recipe text (0: recorded)
};

struct Recipe {
    std::string description;
    std::string name = "untitled";
    f32 voxel_size = 1.0f / 16.0f;
    std::string palette = "default"; // default | empty
    std::vector<RecipeStep> steps;
};

constexpr usize kMaxRecipeSteps = 100'000; // after repeat expansion
constexpr u32 kMaxRepeat = 10'000;

// Parses `text`, applies `overrides` (JSON object or null) to [params] and expands every step.
// Errors name `source` and the line.
bool recipe_expand(std::string_view text, std::string_view source, yyjson_val* overrides, Recipe* out,
                   std::string* error);

// The arithmetic of recipes on its own: "height - 1" with the given variables.
bool recipe_eval(std::string_view expr, const std::map<std::string, f64, std::less<>>& vars, f64* out,
                 std::string* error);

// A recipe as TOML text (steps with plain values: no parameters). Parses back with recipe_expand.
std::string recipe_to_toml(const Recipe& r);

} // namespace vf::model
