// Pictures of the Encyclopedia page: files, entity models and the blocks of content packs, drawn once and
// kept as .png in the folder of the user. All of them live in one texture.
#include "app/engine.h"
#include "blocks/block_voxels.h"
#include "blocks/world_blocks.h"
#include "command/view_common.h"
#include "core/log.h"
#include "editor/editor.h"
#include "model/evaluate.h"
#include "model/file.h"
#include "model/image.h"
#include "platform/platform.h"
#include "worldgen/terrain.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>
#include <imgui.h>
#include <imgui_internal.h>

namespace vf::editor {

using wiki::Row;

// A content pack read for its looks alone: the engine of the editor has no content loaded.
struct WikiPack {
    world::VoxelRegistry registry;
    blocks::WorldBlocks blocks;
    worldgen::StructureSet structures;
    std::map<std::string, model::Image> images;
    bool ok = false;
};

namespace {

constexpr i32 kIcon = 128, kColumns = 32, kRows = 16; // of the texture
constexpr u64 kDrawNs = 8'000'000;                    // a frame may draw new pictures for this long
constexpr i32 kNone = -1, kLater = -2;

u64 name_hash(std::string_view s) {
    u64 h = 0xcbf29ce484222325ull;
    for (const char c : s) {
        h = (h ^ static_cast<u8>(c)) * 0x100000001b3ull;
    }
    return h;
}

std::string cache_dir(const std::string& folder) {
    return std::format("{}icons/{:016x}-{}", platform::user_config_dir(),
                       name_hash(platform::path_absolute(folder)), kIcon);
}

// When anything in the pack that has a look was written last.
u64 pack_time(const std::string& dir) {
    u64 last = 0;
    for (const char* folder : {"/voxels", "/models", "/structures", "/textures"}) {
        for (const std::string& name : platform::dir_list(dir + folder)) {
            u64 t = 0;
            (void)platform::file_write_time(dir + folder + "/" + name, &t);
            last = std::max(last, t);
        }
    }
    return last;
}

std::unique_ptr<WikiPack> read_pack(const std::string& dir) {
    auto p = std::make_unique<WikiPack>();
    std::vector<world::ContentPack> packs(1);
    std::vector<std::string> errors;
    std::vector<worldgen::Terrain> terrains;
    std::string error;
    p->ok = world::read_content_pack(dir, &packs[0], &error) &&
            world::load_voxel_types(packs, &p->registry, &errors) &&
            worldgen::load_terrains(packs, p->registry, &terrains, &errors, &p->structures) &&
            p->blocks.load(packs, p->registry, &errors);
    if (!p->ok) {
        VF_WARN("editor", "no pictures of {}: {}", dir, errors.empty() ? error : errors.front());
    }
    return p;
}

// "boulder" is adventure:boulder or, of numbered variants, adventure:boulder_1.
const world::VoxelType* type_of(const WikiPack& p, std::string_view id) {
    const world::VoxelType* numbered = nullptr;
    for (const world::VoxelType& t : p.registry.types()) {
        const std::string_view name = wiki::value_id(t.name);
        if (name == id) {
            return &t;
        }
        if (name.size() == id.size() + 2 && name.starts_with(id) && name.ends_with("_1")) {
            numbered = &t;
        }
    }
    return numbered;
}

struct Extent {
    i32 min[3] = {127, 127, 127}, max[3] = {-128, -128, -128};
    void add(const worldgen::Structure::Run& r) {
        const i32 a[3] = {r.x, r.y, r.z}, b[3] = {r.x + r.length - 1, r.y, r.z};
        for (usize i = 0; i < 3; ++i) {
            min[i] = std::min(min[i], a[i]);
            max[i] = std::max(max[i], b[i]);
        }
    }
    i32 size() const { return std::max({max[0] - min[0], max[1] - min[1], max[2] - min[2]}) + 1; }
};

const worldgen::Structure* structure_of(const WikiPack& p, std::string_view id) {
    for (const auto& [name, variants] : p.structures) {
        if (wiki::value_id(name) == id && !variants.empty()) {
            Extent x;
            for (const auto* runs : {&variants[0].blocks, &variants[0].soft}) {
                for (const worldgen::Structure::Run& r : *runs) {
                    x.add(r);
                }
            }
            return x.size() > 1 ? &variants[0] : nullptr; // one block is drawn as a block
        }
    }
    return nullptr;
}

// A whole tree or boulder as one voxel model, coarser the larger it is.
model::Model structure_voxels(WikiPack& p, const worldgen::Structure& s) {
    Extent x;
    for (const auto* runs : {&s.blocks, &s.soft}) {
        for (const worldgen::Structure::Run& r : *runs) {
            x.add(r);
        }
    }
    const i32 side = x.size() <= 3 ? 16 : x.size() <= 7 ? 8 : 4, step = 16 / side;
    model::Model m;
    m.name = "structure";
    m.voxel_size = 1.0f / static_cast<f32>(side);
    m.palette.resize(1);
    model::Part& part = m.parts.emplace_back();
    part.id = m.next_part_id++;
    part.name = "blocks";
    struct Voxel {
        IVec3 at;
        u16 color;
    };
    std::map<world::VoxelState, std::vector<Voxel>> looks; // of a state, `side` voxels to a block
    const auto look = [&](world::VoxelState state) -> const std::vector<Voxel>& {
        const auto [it, fresh] = looks.try_emplace(state);
        const std::string name = p.registry.state_name(state);
        const world::VoxelType* type = p.registry.find_type(name.substr(0, name.find('[')));
        if (!fresh || !type) {
            return it->second;
        }
        world::VoxelType t = *type;
        t.default_state = state;
        const model::Model block = blocks::block_voxels(t, p.blocks, &p.images);
        struct Sum {
            u32 n = 0, rgb[3] = {};
        };
        std::map<std::array<i32, 3>, Sum> cells;
        const auto cell = [&](i32 v) { return v >= 0 ? v / step : (v - step + 1) / step; };
        const voxel::Volume& v = block.parts[0].volume;
        v.visit_box(v.bounds(), [&](IVec3 at, u16 value) {
            if (value != 0) {
                const model::PaletteEntry& p0 = block.palette[value];
                const u8 c[3] = {p0.r, p0.g, p0.b};
                Sum& to = cells[{cell(at.x), cell(at.y), cell(at.z)}];
                ++to.n;
                for (usize i = 0; i < 3; ++i) {
                    to.rgb[i] += c[i];
                }
            }
        });
        for (const auto& [at, sum] : cells) {
            u8 c[3];
            for (usize i = 0; i < 3; ++i) { // few colours: the palette is searched for each
                c[i] = static_cast<u8>(std::min(255u, (sum.rgb[i] / sum.n + 4) / 8 * 8));
            }
            it->second.push_back(
                {{at[0], at[1], at[2]}, static_cast<u16>(m.find_or_add_rgba(c[0], c[1], c[2], 255))});
        }
        return it->second;
    };
    for (const auto* runs : {&s.blocks, &s.soft}) {
        for (const worldgen::Structure::Run& r : *runs) {
            for (const Voxel& v : look(r.state)) {
                for (i32 i = 0; i < r.length; ++i) {
                    const IVec3 at{(r.x + i) * side + v.at.x, r.y * side + v.at.y, r.z * side + v.at.z};
                    if (part.volume.get(at) == 0) {
                        part.volume.set(at, v.color);
                    }
                }
            }
        }
    }
    return m;
}

} // namespace

WikiUi::WikiUi() = default;
WikiUi::~WikiUi() = default;

bool Editor::wiki_may_draw() {
    if (m_wiki.drawn != 0 && platform::now_ns() > m_wiki.draw_until) {
        return false;
    }
    ++m_wiki.drawn;
    return true;
}

void Editor::wiki_pictures_begin() {
    m_wiki.drawn = 0;
    m_wiki.draw_until = platform::now_ns() + kDrawNs;
}

// What was loaded in this frame goes to the GPU.
void Editor::wiki_pictures_end() {
    WikiUi& u = m_wiki;
    if (u.fresh.empty() || !u.atlas || u.atlas->Status != ImTextureStatus_OK) {
        return; // a texture that is not there yet is sent whole
    }
    i32 x0 = kColumns * kIcon, y0 = kRows * kIcon, x1 = 0, y1 = 0;
    for (const i32 slot : u.fresh) {
        const i32 x = slot % kColumns * kIcon, y = slot / kColumns * kIcon;
        u.atlas->Updates.push_back({static_cast<unsigned short>(x), static_cast<unsigned short>(y),
                                    static_cast<unsigned short>(kIcon), static_cast<unsigned short>(kIcon)});
        x0 = std::min(x0, x);
        y0 = std::min(y0, y);
        x1 = std::max(x1, x + kIcon);
        y1 = std::max(y1, y + kIcon);
    }
    u.atlas->UpdateRect = {static_cast<unsigned short>(x0), static_cast<unsigned short>(y0),
                           static_cast<unsigned short>(x1 - x0), static_cast<unsigned short>(y1 - y0)};
    u.atlas->UsedRect = {0, 0, static_cast<unsigned short>(kIcon * kColumns),
                         static_cast<unsigned short>(kIcon * kRows)};
    u.atlas->SetStatus(ImTextureStatus_WantUpdates);
    u.fresh.clear();
}

i32 Editor::wiki_load_picture(const std::string& png) {
    WikiUi& u = m_wiki;
    const auto known = u.files.find(png);
    if (known != u.files.end()) {
        return known->second;
    }
    if (!wiki_may_draw()) {
        return kLater;
    }
    model::Image img;
    std::string ignored;
    i32 slot = kNone;
    if (u.used < kColumns * kRows && model::load_image(png, &img, &ignored)) {
        if (!u.atlas) {
            u.atlas = std::make_unique<ImTextureData>();
            u.atlas->Create(ImTextureFormat_RGBA32, kIcon * kColumns, kIcon * kRows);
            std::memset(u.atlas->Pixels, 0, static_cast<usize>(u.atlas->GetSizeInBytes()));
            ImGui::RegisterUserTexture(u.atlas.get());
            u.atlas->SetStatus(ImTextureStatus_WantCreate);
        }
        if (img.width != kIcon || img.height != kIcon) {
            img = model::resize_image(img, kIcon, kIcon);
        }
        slot = u.used++;
        const i32 ax = slot % kColumns * kIcon, ay = slot / kColumns * kIcon;
        for (i32 y = 0; y < kIcon; ++y) {
            std::memcpy(u.atlas->GetPixelsAt(ax, ay + y), &img.pixels[static_cast<usize>(y * kIcon)],
                        kIcon * 4);
        }
        u.fresh.push_back(slot);
    }
    u.files.emplace(png, slot);
    return slot;
}

// An entity model, drawn again when its file is newer than the picture.
i32 Editor::wiki_model_picture(VfEngine& e, const std::string& file) {
    const std::string dir = platform::path_parent(file);
    const std::string cache = cache_dir(dir);
    const std::string png =
        cache + "/" + file.substr(dir.size() + 1, file.size() - dir.size() - 1 - model::kModelExt.size()) +
        ".png";
    u64 drawn = 0, changed = 0;
    if (m_wiki.files.contains(png) || (platform::file_write_time(png, &drawn) &&
                                       platform::file_write_time(file, &changed) && drawn >= changed)) {
        return wiki_load_picture(png);
    }
    if (!wiki_may_draw()) {
        return kLater;
    }
    model::Model m;
    u32 active = 0;
    std::string error;
    if (!model::load_model(file, &m, &active, &error) || !wiki_draw_model(e, m, cache, png)) {
        m_wiki.files.emplace(png, kNone);
    }
    return wiki_load_picture(png);
}

bool Editor::wiki_draw_model(VfEngine& e, model::Model& m, const std::string& folder,
                             const std::string& png) {
    std::string error;
    std::vector<u8> rgba;
    render::Renderer* r = viewcmd::get_renderer(e, &error);
    model::evaluate(m, &e.jobs);
    if (!r || !platform::dir_create_all(folder) ||
        !viewcmd::render_icon(*r, m, static_cast<u32>(kIcon), &rgba, &error)) {
        VF_WARN("editor", "{}: {}", png, error);
        return false;
    }
    model::Image img;
    img.width = img.height = kIcon;
    img.pixels.resize(static_cast<usize>(kIcon * kIcon));
    std::memcpy(img.pixels.data(), rgba.data(), rgba.size());
    if (!platform::file_write_atomic(png, model::encode_png(img), &error)) {
        VF_WARN("editor", "{}", error);
        return false;
    }
    return true;
}

// The encyclopedia or its content has changed: entries look for their pictures again, and when a pack was
// edited, everything is loaded and, where it is older than the pack, drawn anew.
void Editor::wiki_forget_pictures() {
    WikiUi& u = m_wiki;
    u.pictures.clear();
    if (std::all_of(u.pack_times.begin(), u.pack_times.end(),
                    [](const auto& p) { return pack_time(p.first) == p.second; })) {
        return;
    }
    u.files.clear();
    u.packs.clear();
    u.pack_times.clear();
    u.used = 0;
}

// A voxel type of a content pack or, of the same name, what the land puts on the ground: a whole tree.
i32 Editor::wiki_block_picture(VfEngine& e, const std::string& dir, std::string_view id) {
    WikiUi& u = m_wiki;
    const std::string cache = cache_dir(dir);
    const std::string png = std::format("{}/{}.png", cache, id);
    if (u.files.contains(png)) {
        return wiki_load_picture(png);
    }
    auto time = u.pack_times.find(dir);
    if (time == u.pack_times.end()) {
        time = u.pack_times.emplace(dir, pack_time(dir)).first;
    }
    u64 drawn = 0;
    if (platform::file_write_time(png, &drawn) && drawn >= time->second) {
        return wiki_load_picture(png);
    }
    if (!wiki_may_draw()) {
        return kLater;
    }
    std::unique_ptr<WikiPack>& pack = u.packs[dir];
    if (!pack) {
        pack = read_pack(dir);
    }
    const worldgen::Structure* s = pack->ok ? structure_of(*pack, id) : nullptr;
    const world::VoxelType* t = pack->ok && !s ? type_of(*pack, id) : nullptr;
    bool ok = s || t;
    if (ok) {
        model::Model m =
            s ? structure_voxels(*pack, *s) : blocks::block_voxels(*t, pack->blocks, &pack->images);
        ok = m.parts[0].volume.count() != 0 && wiki_draw_model(e, m, cache, png);
    }
    if (!ok) {
        u.files.emplace(png, kNone);
    }
    return wiki_load_picture(png);
}

// The picture of an entry: its own, of its model, block or texture in the folders of the section, or of
// what it is about elsewhere (an item that places a block looks like the block).
i32 Editor::wiki_picture_slot(VfEngine& e, const Row& row, u32 depth) {
    const std::string key = row.key();
    const auto known = m_wiki.pictures.find(key);
    if (known != m_wiki.pictures.end()) {
        return known->second;
    }
    const auto load = [&](const std::string& file) {
        return file.ends_with(model::kModelExt) ? wiki_model_picture(e, file) : wiki_load_picture(file);
    };
    i32 slot = kNone;
    if (row.entry && !row.entry->picture.empty()) {
        slot = load(vf::wiki_file(e.wiki, row.entry->picture));
    }
    std::vector<std::string> names;
    if (const std::vector<std::string>* v = row.data ? row.data->get("model") : nullptr) {
        names.push_back(v->front());
    }
    names.emplace_back(row.id);
    for (usize i = 0; row.entry && i < row.entry->parts.size(); ++i) {
        const std::string& part = row.entry->parts[i];
        if (part.find('*') == std::string::npos) {
            names.push_back(part);
        }
    }
    for (const auto& [k, v] : row.data ? row.data->values : wiki::Values()) {
        if ((k == "textures" || k.starts_with("textures.")) && !v.empty()) {
            names.push_back(v.front());
        }
    }
    for (const std::string& name : names) {
        const std::string id(wiki::value_id(name));
        for (const std::string& f : row.section->pictures) {
            const std::string folder = vf::wiki_file(e.wiki, f);
            if (slot == kNone && platform::file_exists(folder + "/pack.toml")) {
                slot = wiki_block_picture(e, folder, id);
                continue;
            }
            for (const std::string_view ext : {std::string_view(".png"), model::kModelExt}) {
                const std::string file = folder + "/" + id + std::string(ext);
                if (slot == kNone && platform::file_exists(file)) {
                    slot = load(file);
                }
            }
        }
    }
    if (depth < 2) {
        const auto same_as = [&](const Row* to) {
            slot = slot == kNone && to && to != &row ? wiki_picture_slot(e, *to, depth + 1) : slot;
        };
        for (const u32 i : row.parts) {
            same_as(&e.wiki.index.rows[i]);
        }
        const wiki::Field* f = row.section->find(row.section->picture_from);
        const std::vector<std::string> v = f ? row.values(*f) : std::vector<std::string>();
        same_as(v.empty() ? nullptr : e.wiki.index.follow(e.wiki.wiki, *f, v.front()));
        for (const wiki::Section& s : e.wiki.wiki.sections) {
            const Row* same =
                &s != row.section && row.data ? e.wiki.index.find(s.id + "/" + std::string(row.id)) : nullptr;
            same_as(same && same->data ? same : nullptr);
        }
    }
    if (slot != kLater && (depth == 0 || slot >= 0)) { // deeper the search was cut short: not the final word
        m_wiki.pictures.emplace(key, slot);
    }
    return slot;
}

void Editor::wiki_picture(VfEngine& e, const Row& row, f32 x0, f32 y0, f32 size) {
    const i32 slot = wiki_picture_slot(e, row, 0);
    const ImVec2 at(x0, y0), end(at.x + size, at.y + size);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const f32 round = size * 0.08f;
    dl->AddRectFilled(at, end, ImGui::GetColorU32(ImGuiCol_FrameBg), round);
    if (slot >= 0) {
        const f32 x = static_cast<f32>(slot % kColumns) / kColumns,
                  y = static_cast<f32>(slot / kColumns) / kRows;
        const f32 half = 0.5f / (kIcon * kColumns), halfv = 0.5f / (kIcon * kRows);
        dl->AddImageRounded(m_wiki.atlas->GetTexRef(), at, end, {x + half, y + halfv},
                            {x + 1.0f / kColumns - half, y + 1.0f / kRows - halfv}, IM_COL32_WHITE, round);
    } else if (slot == kNone) { // the first letter
        const char *s = row.title.c_str(), *stop = s;
        unsigned int c = 0;
        stop += std::max(1, ImTextCharFromUtf8(&c, s, s + row.title.size()));
        const f32 font = size * 0.5f;
        const ImVec2 w = ImGui::GetFont()->CalcTextSizeA(font, FLT_MAX, 0, s, stop);
        dl->AddText(ImGui::GetFont(), font, {at.x + (size - w.x) / 2, at.y + (size - w.y) / 2},
                    ImGui::GetColorU32(ImGuiCol_TextDisabled), s, stop);
    }
}

} // namespace vf::editor
