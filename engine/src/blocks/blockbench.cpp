// Blockbench import: .bbmodel projects and Java block models (.json).
#include "blocks/box_model.h"
#include "platform/platform.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <yyjson.h>

namespace vf::blocks {
namespace {

std::string text(yyjson_val* v) {
    if (yyjson_is_str(v)) {
        return {yyjson_get_str(v), yyjson_get_len(v)};
    }
    return yyjson_is_int(v) ? std::to_string(yyjson_get_sint(v)) : std::string();
}

bool numbers(yyjson_val* v, usize count, f32* out) {
    if (!yyjson_is_arr(v) || yyjson_arr_size(v) != count) {
        return false;
    }
    for (usize i = 0; i < count; ++i) {
        yyjson_val* n = yyjson_arr_get(v, i);
        if (!yyjson_is_num(n)) {
            return false;
        }
        out[i] = static_cast<f32>(yyjson_get_num(n));
    }
    return true;
}

bool decode_base64(std::string_view s, std::string* out) {
    out->clear();
    u32 bits = 0, have = 0;
    for (const char c : s) {
        u32 v = 0;
        if (c >= 'A' && c <= 'Z') {
            v = static_cast<u32>(c - 'A');
        } else if (c >= 'a' && c <= 'z') {
            v = static_cast<u32>(c - 'a') + 26;
        } else if (c >= '0' && c <= '9') {
            v = static_cast<u32>(c - '0') + 52;
        } else if (c == '+' || c == '/') {
            v = c == '+' ? 62 : 63;
        } else if (c == '=') {
            break;
        } else {
            return false;
        }
        bits = (bits << 6 | v) & 0xFFFFFF;
        have += 6;
        if (have >= 8) {
            have -= 8;
            out->push_back(static_cast<char>(bits >> have & 0xFF));
        }
    }
    return true;
}

// "Oak Planks.png" -> "oak_planks"; unique in the model.
std::string slot_name(const BoxModel& m, std::string_view from) {
    std::string out;
    from = from.substr(from.find_last_of("/\\:") + 1);
    from = from.substr(0, from.find('.'));
    for (const char c : from.substr(0, 48)) {
        const char low = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
        out += (low >= 'a' && low <= 'z') || (low >= '0' && low <= '9') ? low : '_';
    }
    out = out.empty() ? "texture" : out;
    std::string unique = out;
    for (u32 i = 2; m.texture(unique); ++i) {
        unique = std::format("{}_{}", out, i);
    }
    return unique;
}

struct Importer {
    BoxModel m;
    std::string dir;
    std::vector<std::string>* warnings;
    std::vector<std::pair<std::string, std::string>> keys; // texture in the file -> slot
    f32 uv_scale[2] = {1, 1};                              // to 1/16 of the picture
    f32 shift = 0;                                         // x and z of a model around the origin

    void warn(std::string s) { warnings->push_back(std::move(s)); }

    void java_textures(yyjson_val* root) {
        yyjson_val* t = yyjson_obj_get(root, "textures");
        usize i, n;
        yyjson_val *key, *val;
        yyjson_obj_foreach(t, i, n, key, val) {
            const std::string name = text(key), ref = text(val);
            if (name == "particle" || ref.empty() || ref[0] == '#') {
                continue; // broken pieces fly in the game; a reference is followed below
            }
            const std::string file = ref.substr(ref.find(':') + 1); // "minecraft:block/oak_planks"
            BoxTexture x;
            x.slot = slot_name(m, file);
            keys.emplace_back(name, x.slot);
            const std::string last = file.substr(file.find_last_of('/') + 1) + ".png";
            std::vector<std::string> places{dir + last, dir + file + ".png"};
            if (const usize at = dir.rfind("models");
                at != std::string::npos) { // assets/<pack>/models/block/
                places.push_back(dir.substr(0, at) + "textures/" + file + ".png");
            }
            for (const std::string& p : places) {
                auto image = std::make_shared<model::Image>();
                std::string ignored;
                if (!x.image && platform::file_exists(p) && model::load_image(p, image.get(), &ignored)) {
                    x.image = std::move(image);
                }
            }
            if (!x.image) {
                warn(std::format("texture '{}' was not found: put {} next to the model", ref, last));
            }
            x.dirty = x.image != nullptr; // copied to the model's own files when it is saved
            m.textures.push_back(std::move(x));
        }
        yyjson_obj_foreach(t, i, n, key, val) {
            const std::string ref = text(val);
            for (usize k = 0; !ref.empty() && ref[0] == '#' && k < keys.size(); ++k) {
                if (keys[k].first == ref.substr(1)) {
                    keys.emplace_back(text(key), keys[k].second);
                    break;
                }
            }
        }
    }

    void project_textures(yyjson_val* root) {
        usize i, n;
        yyjson_val* t;
        yyjson_arr_foreach(yyjson_obj_get(root, "textures"), i, n, t) {
            BoxTexture x;
            x.slot = slot_name(m, text(yyjson_obj_get(t, "name")));
            keys.emplace_back(std::to_string(i), x.slot);
            const std::string source = text(yyjson_obj_get(t, "source"));
            const usize comma = source.find(',');
            std::string data, why = "it is not inside the project file";
            auto image = std::make_shared<model::Image>();
            if (source.starts_with("data:image/") && comma != std::string::npos &&
                decode_base64(std::string_view(source).substr(comma + 1), &data) &&
                model::decode_image(data, image.get(), &why)) {
                x.image = std::move(image);
                x.dirty = true;
            } else {
                warn(std::format("texture '{}': {}", x.slot, why));
            }
            m.textures.push_back(std::move(x));
        }
    }

    bool element(yyjson_val* v, usize index, std::string* error) {
        BoxElement e;
        const auto bad = [&](std::string_view what) {
            *error = std::format("element {} '{}': {}", index, e.name, what);
            return false;
        };
        if (const std::string name = text(yyjson_obj_get(v, "name")); !name.empty()) {
            e.name = name.substr(0, 64);
        }
        if (const std::string type = text(yyjson_obj_get(v, "type")); !type.empty() && type != "cube") {
            warn(std::format("element '{}' is a {}: only boxes are imported", e.name, type));
            return true;
        }
        if (!numbers(yyjson_obj_get(v, "from"), 3, e.from.data()) ||
            !numbers(yyjson_obj_get(v, "to"), 3, e.to.data())) {
            return bad("no 'from' and 'to' of 3 numbers");
        }
        const f32 inflate = static_cast<f32>(yyjson_get_num(yyjson_obj_get(v, "inflate")));
        for (usize a = 0; a < 3; ++a) {
            if (e.from[a] > e.to[a]) {
                std::swap(e.from[a], e.to[a]);
            }
            e.from[a] -= inflate;
            e.to[a] += inflate;
        }
        yyjson_val* turn = yyjson_obj_get(v, "rotation");
        if (yyjson_is_obj(turn)) { // Java: one axis
            const std::string axis = text(yyjson_obj_get(turn, "axis"));
            if (!numbers(yyjson_obj_get(turn, "origin"), 3, e.origin.data())) {
                e.origin = {8, 8, 8};
            }
            if (axis.size() == 1 && axis[0] >= 'x' && axis[0] <= 'z') {
                e.angles[static_cast<usize>(axis[0] - 'x')] =
                    static_cast<f32>(yyjson_get_num(yyjson_obj_get(turn, "angle")));
            }
            if (yyjson_get_bool(yyjson_obj_get(turn, "rescale"))) {
                warn(std::format("element '{}': 'rescale' is ignored, stretch the box instead", e.name));
            }
        } else {
            (void)numbers(turn, 3, e.angles.data());
            if (!numbers(yyjson_obj_get(v, "origin"), 3, e.origin.data())) {
                e.origin = {0, 0, 0};
            }
        }
        for (const usize a : {0, 2}) {
            e.from[a] += shift;
            e.to[a] += shift;
            e.origin[a] += shift;
        }
        yyjson_val* faces = yyjson_obj_get(v, "faces");
        for (u8 d = 0; d < 6; ++d) {
            BoxFace& f = e.faces[d];
            yyjson_val* x = yyjson_obj_get(faces, kDirName[d]);
            yyjson_val* tex = yyjson_obj_get(x, "texture");
            f.on = x && tex && !yyjson_is_null(tex) && !yyjson_is_false(tex);
            if (!f.on) {
                continue;
            }
            std::string key = text(tex);
            key = key.starts_with('#') ? key.substr(1) : key;
            const auto it =
                std::find_if(keys.begin(), keys.end(), [&](const auto& k) { return k.first == key; });
            if (it != keys.end()) {
                f.texture = it->second;
            }
            if (numbers(yyjson_obj_get(x, "uv"), 4, f.uv)) {
                f.has_uv = true;
                for (usize i = 0; i < 4; ++i) {
                    f.uv[i] = std::clamp(f.uv[i] * uv_scale[i & 1], 0.0f, 16.0f);
                }
            }
            f.rotation = static_cast<i32>(yyjson_get_num(yyjson_obj_get(x, "rotation")));
            f.cull = text(yyjson_obj_get(x, "cullface")) == kDirName[d];
        }
        m.elements.push_back(std::move(e));
        return true;
    }

    void groups(yyjson_val* list, u32 depth) {
        usize i, n;
        yyjson_val* g;
        yyjson_arr_foreach(list, i, n, g) {
            model::Vec3 r{};
            if (yyjson_is_obj(g) && numbers(yyjson_obj_get(g, "rotation"), 3, r.data()) &&
                r != model::Vec3{}) {
                warn(std::format("group '{}' is turned: its rotation is not imported",
                                 text(yyjson_obj_get(g, "name"))));
            }
            if (yyjson_is_obj(g) && depth < 16) {
                groups(yyjson_obj_get(g, "children"), depth + 1);
            }
        }
    }
};

} // namespace

bool import_blockbench(std::string_view json, std::string_view path, BoxModel* out,
                       std::vector<std::string>* warnings, std::string* error) {
    yyjson_read_err err{};
    yyjson_doc* doc = yyjson_read_opts(const_cast<char*>(json.data()), json.size(), 0, nullptr, &err);
    if (!doc) {
        *error = std::format("{}: not JSON: {} at byte {}", path, err.msg, err.pos);
        return false;
    }
    yyjson_val* root = yyjson_doc_get_root(doc);
    Importer im;
    im.warnings = warnings;
    const usize slash = path.find_last_of("/\\") + 1;
    im.dir = path.substr(0, slash);
    std::replace(im.dir.begin(), im.dir.end(), '\\', '/');
    im.m.name = path.substr(slash, path.find('.', slash) - slash);
    yyjson_val* elements = yyjson_obj_get(root, "elements");
    bool ok = yyjson_is_arr(elements) && yyjson_arr_size(elements) > 0;
    if (!ok) {
        const std::string parent = text(yyjson_obj_get(root, "parent"));
        *error = parent.empty()
                     ? std::string("it has no elements")
                     : std::format("it has no elements of its own, only the parent '{}': import that file",
                                   parent);
    } else if (yyjson_arr_size(elements) > kMaxBoxElements) {
        *error = std::format("it has {} elements, at most {} are possible", yyjson_arr_size(elements),
                             kMaxBoxElements);
        ok = false;
    }
    if (ok && yyjson_obj_get(root, "meta")) {
        yyjson_val* res = yyjson_obj_get(root, "resolution");
        const f64 w = yyjson_get_num(yyjson_obj_get(res, "width")),
                  h = yyjson_get_num(yyjson_obj_get(res, "height"));
        im.uv_scale[0] = w > 0 ? static_cast<f32>(16 / w) : 1;
        im.uv_scale[1] = h > 0 ? static_cast<f32>(16 / h) : 1;
        im.shift =
            text(yyjson_obj_get(yyjson_obj_get(root, "meta"), "model_format")) == "java_block" ? 0.0f : 8.0f;
        im.project_textures(root);
        im.groups(yyjson_obj_get(root, "outliner"), 0);
    } else if (ok) {
        im.java_textures(root);
    }
    usize i, n;
    yyjson_val* e;
    yyjson_arr_foreach(elements, i, n, e) {
        ok = ok && im.element(e, i, error);
    }
    yyjson_doc_free(doc);
    for (const BoxTexture& t : im.m.textures) {
        if (t.image) {
            im.m.texture_size[0] = std::min(t.image->width, kMaxTextureSide);
            im.m.texture_size[1] = std::min(t.image->height, kMaxTextureSide);
            break;
        }
    }
    if (!ok || !validate(im.m, error)) {
        *error = std::format("{}: {}", path, *error);
        return false;
    }
    *out = std::move(im.m);
    return true;
}

} // namespace vf::blocks
