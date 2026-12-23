#pragma once

#include "core/math.h"
#include "core/types.h"
#include "model/modifiers.h"
#include "model/rig.h"
#include "voxel/volume.h"

#include <string>
#include <string_view>
#include <vector>

// Voxel model document: palette, parts with sparse volumes. Headless: no GPU, no window.
// docs/architecture/11-voxel-editor.md, "Модель данных воксельной модели".
//
// Conventions: Y is up, the model faces +Z (glTF), one voxel = `voxel_size` metres. A voxel value
// is a palette index; 0 means empty.
namespace vf::model {

enum class Material : u8 { Diffuse, Metal, Emissive, Glass };
const char* material_name(Material m);
bool parse_material(std::string_view s, Material* out);

struct PaletteEntry {
    u8 r = 255, g = 255, b = 255, a = 255;
    Material material = Material::Diffuse;
    f32 roughness = 0.8f;
    f32 emission = 0.0f;
    std::string name; // unique if not empty; commands may refer to a colour by name
};

constexpr u32 kMaxPalette = 65535;        // indices 1..65534; 0 is the empty voxel
constexpr i32 kModelCoordLimit = 1 << 20; // model voxels lie in [-2^20, 2^20) on each axis

// The voxels a part shows after its modifiers (model/evaluate.h keeps it up to date).
struct PartResult {
    voxel::Volume volume;
    u64 key = 0; // what it was computed from; 0: never computed
    // Modifiers that could not be applied (skipped) and why.
    std::vector<std::pair<u32, std::string>> errors;
};

struct Part {
    u32 id = 0;
    std::string name;
    u32 parent = 0; // part id, 0 = root
    IVec3 offset{}; // integer translation in voxels (free transforms come with E2)
    bool visible = true;
    bool locked = false; // locked parts reject edits
    u32 bone = 0;        // the bone it follows (0: its parent's, if any)
    // "hair/braids": an entity shows the part only if its core:variant names the option (ADR-061). Empty:
    // always there. In the editor and without a core:variant `visible` decides.
    std::string option;
    // Point it turns and scales about (model.part.transform), in part coordinates. Without one: the
    // head of its bone, or the centre of its bounds.
    bool has_pivot = false;
    Vec3 pivot{};
    voxel::Volume volume;            // source voxels: what editing commands change
    std::vector<Modifier> modifiers; // applied in order to the source, without changing it
    u32 next_modifier_id = 1;
    PartResult result; // derived: not saved, not hashed
    Affine placed;     // derived too: where a view puts the part (faces of box models, app/boxes.h)

    bool modified() const { // has an enabled modifier
        for (const Modifier& m : modifiers) {
            if (m.enabled) {
                return true;
            }
        }
        return false;
    }
    // What the part looks like: the result of its modifiers, or the source without them. As fresh as
    // the last model::evaluate.
    const voxel::Volume& shown() const { return modified() && result.key != 0 ? result.volume : volume; }
    voxel::Volume& shown() { return modified() && result.key != 0 ? result.volume : volume; }
};

// A picture behind or in front of the model to work from (a drawing, a photo). Never exported.
struct Reference {
    u32 id = 0;
    std::string name, path; // PNG or JPEG
    u8 axis = 2;            // the plane it is parallel to: normal X, Y or Z
    Vec3 center{};          // model coordinates
    f32 width = 32;         // voxels; the height follows from the picture
    f32 opacity = 0.5f;
    bool flip = false; // mirrored
    bool visible = true;
    friend bool operator==(const Reference&, const Reference&) = default;
};

struct Model {
    std::string name = "untitled";
    f32 voxel_size = 1.0f / 16.0f;
    std::vector<PaletteEntry> palette; // [0] is the reserved empty entry
    std::vector<Part> parts;           // in creation order (outliner order)
    u32 next_part_id = 1;
    Rig rig; // bones and animation clips
    std::vector<Reference> references;
    u32 next_reference_id = 1;

    // A new model: default palette and one empty part "body".
    static Model make_default(std::string_view name);

    Part* find_part(u32 id);
    const Part* find_part(u32 id) const;
    Part* find_part(std::string_view name);
    // Palette index by name; 0 if there is none.
    u32 find_color(std::string_view name) const;
    // Index of an exact RGBA match or a new unnamed entry; 0 if the palette is full.
    u32 find_or_add_rgba(u8 r, u8 g, u8 b, u8 a);

    u64 voxel_count() const; // shown voxels of all parts
    IBox bounds() const;     // shown voxels of all visible parts, offsets applied
    // Content hash: palette, part tree, offsets, flags, source voxels and modifiers. Equal commands on equal
    // files give equal hashes (P5).
    u64 hash() const;
};

// "#rrggbb" or "#rrggbbaa".
bool parse_hex_color(std::string_view s, u8* r, u8* g, u8* b, u8* a);
std::string format_hex_color(const PaletteEntry& e);
// Bit per palette index (65536 bits), set for glass; empty if the palette has none.
std::vector<u64> glass_mask(const Model& m);

} // namespace vf::model
