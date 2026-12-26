#include "app/game_ui.h"

#include "app/engine.h"
#include "command/view_common.h"
#include "core/log.h"
#include "core/profiler.h"
#include "core/strings.h"
#include "model/image.h"
#include "platform/platform.h"

#include <algorithm>
#include <charconv>
#include <cstring>
#include <format>
#include <toml++/toml.hpp>
#include <yyjson.h>

namespace vf {
namespace {

// "hair/long,beard/full;skin=e0b090,coat=553322": what a core:variant says, written down.
void dress(const entity::EntityModel& m, std::string_view text, model::Model* copy) {
    const usize half = text.find(';');
    const auto each = [](std::string_view list, auto&& use) {
        while (!list.empty()) {
            const usize end = std::min(list.find(','), list.size());
            use(list.substr(0, end));
            list.remove_prefix(std::min(end + 1, list.size()));
        }
    };
    std::vector<std::string_view> shown;
    each(text.substr(0, half), [&](std::string_view o) { shown.push_back(o); });
    std::erase_if(copy->parts, [&](const model::Part& p) {
        return !p.option.empty() && std::ranges::find(shown, p.option) == shown.end();
    });
    each(half == text.npos ? "" : text.substr(half + 1), [&](std::string_view tint) {
        const usize eq = tint.find('=');
        u32 rgb = 0;
        if (eq == tint.npos ||
            std::from_chars(tint.data() + eq + 1, tint.data() + tint.size(), rgb, 16).ec != std::errc()) {
            return;
        }
        const entity::ColorSlot* slot = m.slot(strings::intern(tint.substr(0, eq)));
        for (const u32 i : slot ? slot->entries : std::vector<u32>()) {
            const u32 c = entity::tinted(m.model.palette[slot->entries.front()], m.model.palette[i], rgb);
            model::PaletteEntry& to = copy->palette[i];
            to.r = static_cast<u8>(c >> 16);
            to.g = static_cast<u8>(c >> 8);
            to.b = static_cast<u8>(c);
        }
    });
}

// "save:<id>@<when>": the picture of a world of the player.
bool load_save_picture(VfEngine& e, std::string_view source, u32 width, u32 height, std::vector<u8>* rgba) {
    model::Image image;
    std::string error;
    const std::string path =
        std::format("{}/{}/picture.png", saves_dir(e), source.substr(0, source.find('@')));
    if (source.find_first_of("/\\.") != source.npos || !model::load_image(path, &image, &error)) {
        VF_WARN("ui", "{}", error);
        return false;
    }
    image = model::resize_image(image, static_cast<i32>(width), static_cast<i32>(height));
    rgba->resize(image.pixels.size() * 4);
    std::memcpy(rgba->data(), image.pixels.data(), rgba->size());
    return true;
}

// "model:<entity model>", and after a ';' what it wears.
bool load_picture(void* user, std::string_view source, u32* width, u32* height, std::vector<u8>* rgba) {
    VfEngine& e = *static_cast<VfEngine*>(user);
    if (constexpr std::string_view kSave = "save:"; source.starts_with(kSave)) {
        return load_save_picture(e, source.substr(kSave.size()), *width, *height, rgba);
    }
    constexpr std::string_view kModel = "model:";
    std::string_view name = source.starts_with(kModel) ? source.substr(kModel.size()) : std::string_view();
    const usize worn = name.find(';');
    const entity::EntityModel* m =
        name.empty() ? nullptr : e.entities.models.find(strings::intern(name.substr(0, worn)));
    std::string error;
    render::Renderer* r = m ? viewcmd::get_renderer(e, &error) : nullptr;
    if (!r) {
        return false;
    }
    model::Model copy = m->model;
    if (worn != name.npos) {
        dress(*m, name.substr(worn + 1), &copy);
    }
    *height = *width; // the side the interface asked for
    if (!viewcmd::render_icon(*r, copy, *width, rgba, &error)) {
        VF_WARN("ui", "{}: {}", source, error);
        return false;
    }
    return true;
}

bool read_screens(const std::string& path, std::string_view pack, std::vector<UiRuntime::Screen>* out,
                  std::string* error) {
    std::string text;
    if (!platform::file_read_all(path, &text, usize{1} << 20, error)) {
        *error = std::format("{}: {}", path, *error);
        return false;
    }
    const toml::parse_result parsed = toml::parse(text, path);
    if (!parsed) {
        *error =
            std::format("{}:{}: {}", path, parsed.error().source().begin.line, parsed.error().description());
        return false;
    }
    for (const auto& [key, node] : parsed.table()) {
        const auto fail = [&](std::string_view what) {
            *error = std::format("{}:{}: '{}' {}", path, key.source().begin.line, key.str(), what);
            return false;
        };
        const toml::table* t = node.as_table();
        const toml::array* modes = t && t->size() == 1 ? (*t)["modes"].as_array() : nullptr;
        if (!modes || modes->empty()) {
            return fail("must be a table with nothing but modes = [\"mygame:play\"]");
        }
        UiRuntime::Screen s{std::format("{}:{}", pack, key.str()), {}};
        for (const toml::node& m : *modes) {
            const std::string mode = m.value_or(std::string());
            s.modes.push_back(mode);
        }
        out->push_back(std::move(s));
    }
    return true;
}

} // namespace

bool load_game_ui(VfEngine& e, std::string* error) {
    unload_game_ui(e); // RmlUi has room for one
    struct File {
        std::string path;
        usize screen;
    };
    std::vector<File> files;
    std::vector<UiRuntime::Screen> screens;
    std::vector<std::string> fonts;
    for (const std::string& dir : e.args.content) {
        const std::string list = dir + "/ui/screens.toml";
        if (!platform::file_exists(list)) {
            continue;
        }
        world::ContentPack pack;
        if (!world::read_pack_manifest(dir, &pack, error)) {
            return false;
        }
        for (const std::string& f : platform::dir_list(dir + "/ui/fonts")) {
            if (f.ends_with(".ttf") || f.ends_with(".otf")) {
                fonts.push_back(dir + "/ui/fonts/" + f);
            }
        }
        const toml::parse_result manifest = toml::parse(pack.manifest.text);
        const std::string name = manifest ? manifest.table()["name"].value_or(std::string()) : std::string();
        const usize first = screens.size();
        if (!read_screens(list, name, &screens, error)) {
            return false;
        }
        for (usize i = first; i < screens.size(); ++i) {
            files.push_back({std::format("{}/ui/{}.rml", dir, screens[i].name.substr(name.size() + 1)), i});
        }
    }
    if (screens.empty() || !e.game.loaded()) {
        return true;
    }
    for (const UiRuntime::Screen& s : screens) {
        for (const std::string& mode : s.modes) {
            if (!e.input.find_mode(mode)) {
                *error = std::format("screen '{}': the game has no mode '{}', see mode.list", s.name, mode);
                return false;
            }
        }
    }
    auto ui = std::make_unique<ui::GameUi>();
    if (!ui->init(
            load_picture,
            [](void* user, std::string_view action) {
                return keys_text(static_cast<VfEngine*>(user)->input, action);
            },
            &e, error)) {
        return false;
    }
    for (const ResourceEntry* r : e.resources.all()) {
        if ((!r->type.name.starts_with("core:") || r->type.name == VF_RESOURCE_SAVES) &&
            !ui->bind(r->type, r->data, error)) {
            return false;
        }
    }
    std::ranges::sort(fonts);
    for (const std::string& f : fonts) {
        if (!ui->add_font(f, error)) {
            return false;
        }
    }
    for (const File& f : files) {
        if (!ui->open(screens[f.screen].name, f.path, error)) {
            return false;
        }
    }
    e.ui.ui = std::move(ui);
    e.ui.screens = std::move(screens);
    VF_INFO("ui", "{} screens", e.ui.screens.size());
    return true;
}

void unload_game_ui(VfEngine& e) {
    e.ui.ui.reset();
    e.ui.screens.clear();
    e.ui.mouse = false;
}

void update_game_ui(VfEngine& e, u32 width, u32 height) {
    UiRuntime& u = e.ui;
    if (!u.ui) {
        return;
    }
    VF_PROFILE_SCOPE("game ui");
    const std::vector<std::string>& stack = e.input.stack();
    for (const UiRuntime::Screen& s : u.screens) {
        u.ui->show(s.name, !stack.empty() && std::ranges::find(s.modes, stack.back()) != s.modes.end());
    }
    u.width = width;
    u.height = height;
    u.ui->update(width, height, e.picture.ui_scale);
}

namespace {

// Keys and letters go to the text field. True: it took Escape.
bool type_into_field(ui::GameUi& ui, const platform::WindowEvents& ev) {
    using platform::Key;
    using ui::UiKey;
    if (!ev.text.empty()) {
        ui.text(ev.text);
    }
    for (u32 i = 0; i < ev.edit_count && ui.typing(); ++i) {
        const platform::KeyPress& k = ev.edits[i];
        const bool ctrl = (k.mods & platform::kModCtrl) != 0;
        UiKey to = UiKey::None;
        switch (k.key) {
        case Key::Escape:
            ui.stop_typing();
            return true;
        case Key::Backspace:
            to = UiKey::Backspace;
            break;
        case Key::Delete:
            to = UiKey::Delete;
            break;
        case Key::Left:
            to = UiKey::Left;
            break;
        case Key::Right:
            to = UiKey::Right;
            break;
        case Key::Up:
            to = UiKey::Up;
            break;
        case Key::Down:
            to = UiKey::Down;
            break;
        case Key::Home:
            to = UiKey::Home;
            break;
        case Key::End:
            to = UiKey::End;
            break;
        case Key::Enter:
        case Key::KpEnter:
            to = UiKey::Enter;
            break;
        case Key::A:
            to = ctrl ? UiKey::SelectAll : UiKey::None;
            break;
        case Key::C:
            to = ctrl ? UiKey::Copy : UiKey::None;
            break;
        case Key::X:
            to = ctrl ? UiKey::Cut : UiKey::None;
            break;
        case Key::V:
            to = ctrl ? UiKey::Paste : UiKey::None;
            break;
        default:
            break;
        }
        if (to != UiKey::None) {
            ui.key(to, (k.mods & platform::kModShift) != 0, ctrl);
        }
    }
    return false;
}

// The cross or the left stick goes from button to button, A presses.
void feed_pad(ui::GameUi& ui, const platform::WindowEvents& ev, ui::UiInput* in) {
    const auto went = [&](platform::Button a, platform::Button b) {
        return ev.pressed.has(a) || ev.pressed.has(b);
    };
    const int right = went(platform::kButtonPadRight, platform::kButtonPadMoveRight) ? 1 : 0;
    const int left = went(platform::kButtonPadLeft, platform::kButtonPadMoveLeft) ? 1 : 0;
    const int down = went(platform::kButtonPadDown, platform::kButtonPadMoveDown) ? 1 : 0;
    const int up = went(platform::kButtonPadUp, platform::kButtonPadMoveUp) ? 1 : 0;
    if (right != left || down != up) {
        ui.go(right - left, right != left ? 0 : down - up);
    }
    ui.mouse(&in->x, &in->y);
    in->held[0] = ev.held.has(platform::kButtonPadA);
    in->pressed[0] = ev.pressed.has(platform::kButtonPadA);
    in->held[1] = ev.held.has(platform::kButtonPadX);
    in->pressed[1] = ev.pressed.has(platform::kButtonPadX);
}

} // namespace

bool feed_game_ui(VfEngine& e, const platform::WindowEvents& ev) {
    const bool by_mouse = ev.mouse_dx != 0 || ev.mouse_dy != 0 || ev.left || ev.right || ev.wheel != 0;
    if (const bool pad = ev.pad_used || (e.input.pad && !by_mouse && ev.key_count == 0); pad != e.input.pad) {
        e.input.pad = pad;
        if (e.ui.ui) {
            e.ui.ui->refresh(); // hints name the other device
        }
    }
    if (!e.ui.ui) {
        return false;
    }
    if (e.input.stack().empty() || e.input.captures_mouse()) {
        if (e.ui.mouse) {
            e.ui.ui->leave();
        }
        e.ui.mouse = false;
        return false;
    }
    e.ui.mouse = true;
    e.ui.pad = ev.pad_used || (e.ui.pad && !by_mouse);
    const bool escape = e.ui.ui->typing() && type_into_field(*e.ui.ui, ev);
    ui::UiInput in;
    in.x = ev.mouse_x;
    in.y = ev.mouse_y;
    in.wheel = ev.wheel;
    in.held[0] = ev.left;
    in.held[1] = ev.right;
    in.held[2] = ev.middle;
    in.pressed[0] = ev.left_pressed;
    in.pressed[1] = ev.right_pressed;
    in.shift = ev.shift;
    in.ctrl = ev.ctrl;
    in.alt = ev.alt;
    if (e.ui.pad) {
        feed_pad(*e.ui.ui, ev, &in);
    }
    e.ui.ui->input(in);
    run_ui_commands(e, "user");
    return escape;
}

void run_ui_commands(VfEngine& e, std::string_view source, std::vector<std::string>* errors) {
    const std::vector<ui::UiCommand> commands =
        e.ui.ui ? e.ui.ui->take_commands() : std::vector<ui::UiCommand>();
    for (const ui::UiCommand& c : commands) {
        yyjson_doc* doc = yyjson_read(c.args_json.data(), c.args_json.size(), 0);
        JsonWriter out;
        std::string error;
        if (execute_command(e, source, c.name, doc ? yyjson_doc_get_root(doc) : nullptr, out, &error) !=
            VF_OK) {
            const std::string what = std::format("'{}' of a screen failed: {}", c.name, error);
            if (errors) {
                errors->push_back(what);
            } else {
                VF_WARN("ui", "{}", what);
            }
        }
        yyjson_doc_free(doc);
    }
}

} // namespace vf
