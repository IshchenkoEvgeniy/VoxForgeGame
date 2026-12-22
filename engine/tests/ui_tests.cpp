// Interface tests without a window: translations, key names and the editor's keymap.
#include "editor/autosave.h"
#include "editor/keymap.h"
#include "model/file.h"
#include "model/session.h"
#include "platform/platform.h"
#include "platform/window.h"
#include "test.h"
#include "ui/i18n.h"

#include <cstring>
#include <format>
#include <string>
#include <vector>

using namespace vf;

void run_keymap_tests(test::Runner& t);
void run_autosave_tests(test::Runner& t);

void run_ui_tests(test::Runner& t) {
    t.begin("ui: translations and key names");
    std::string problem;
    VF_CHECK(t, ui::Translator::check_table(&problem));
    if (!problem.empty()) {
        std::printf("    %s\n", problem.c_str());
    }
    VF_CHECK(t, ui::Translator::entry_count() > 50);

    ui::Translator tr;
    VF_CHECK(t, std::strcmp(tr.tr("File"), "Файл") == 0);                     // Russian by default
    VF_CHECK(t, std::strcmp(tr.tr("No such string"), "No such string") == 0); // falls back to English
    tr.set_language(ui::Language::English);
    VF_CHECK(t, std::strcmp(tr.tr("File"), "File") == 0);
    ui::Language lang{};
    VF_CHECK(t, ui::language_from_code("en", &lang) && lang == ui::Language::English);
    VF_CHECK(t, ui::language_from_code("ru", &lang) && lang == ui::Language::Russian);
    VF_CHECK(t, !ui::language_from_code("de", &lang));

    // Every key has a unique name that maps back to it, case-insensitively.
    for (u32 k = 1; k < static_cast<u32>(platform::Key::Count); ++k) {
        const auto key = static_cast<platform::Key>(k);
        const char* name = platform::key_name(key);
        VF_CHECK(t, name[0] != '\0');
        VF_CHECK(t, platform::key_from_name(name) == key);
    }
    VF_CHECK(t, platform::key_from_name("numpad1") == platform::Key::Kp1);
    VF_CHECK(t, platform::key_from_name("f3") == platform::Key::F3);
    VF_CHECK(t, platform::key_from_name("Hyper") == platform::Key::None);
    VF_CHECK(t, platform::key_name(platform::Key::None)[0] == '\0');

    run_keymap_tests(t);
    run_autosave_tests(t);
}

// The editor's action table and keymap file (E2.4, ADR-037).
void run_keymap_tests(test::Runner& t) {
    using editor::Action;
    using editor::KeyBinding;
    using platform::Key;
    t.begin("editor: actions and keymap");

    // Every action has a unique id that maps back to it, a label and a context.
    for (u32 i = 1; i < editor::kActionCount; ++i) {
        const auto a = static_cast<Action>(i);
        const editor::ActionInfo& info = editor::action_info(a);
        VF_CHECK(t, info.id[0] != '\0' && info.label[0] != '\0');
        VF_CHECK(t, editor::action_from_id(info.id) == a);
    }
    VF_CHECK(t, editor::action_from_id("no.such") == Action::None);

    // The defaults have no conflicts, and every default key survives the text form.
    editor::Keymap km;
    for (u32 i = 1; i < editor::kActionCount; ++i) {
        const auto a = static_cast<Action>(i);
        for (u32 s = 0; s < editor::kBindingSlots; ++s) {
            if (km.conflict(a, s) != Action::None) {
                std::printf("    conflict: %s and %s\n", editor::action_info(a).id,
                            editor::action_info(km.conflict(a, s)).id);
            }
            VF_CHECK(t, km.conflict(a, s) == Action::None);
            KeyBinding back;
            VF_CHECK(t, editor::binding_from_name(editor::binding_name(km.get(a, s)), &back));
            VF_CHECK(t, back == km.get(a, s));
        }
    }

    // Names: modifiers in any order and case; "+" keys are not modifiers.
    KeyBinding b;
    VF_CHECK(t, editor::binding_from_name("shift+CTRL+z", &b) && b.key == Key::Z &&
                    b.mods == (platform::kModCtrl | platform::kModShift));
    VF_CHECK(t, editor::binding_name(b) == "Ctrl+Shift+Z");
    VF_CHECK(t, editor::binding_from_name("Ctrl+NumpadPlus", &b) && b.key == Key::KpPlus);
    VF_CHECK(t, editor::binding_label({Key::LeftBracket, platform::kModAlt}) == "Alt+[");
    VF_CHECK(t, !editor::binding_from_name("Hyper+A", &b));
    VF_CHECK(t, !editor::binding_from_name("Ctrl+", &b));
    VF_CHECK(t, editor::binding_from_name("", &b) && !b.bound());

    // The same key acts by mode: A selects voxels in Edit mode and parts in Object mode.
    VF_CHECK(t, km.find({Key::A, 0}, false) == Action::SelectAll);
    VF_CHECK(t, km.find({Key::A, 0}, true) == Action::SelectAllParts);
    VF_CHECK(t, km.find({Key::G, 0}, false) == Action::Move && km.find({Key::G, 0}, true) == Action::Move);
    VF_CHECK(t, km.find({Key::S, 0}, false) == Action::ToolSculpt);
    VF_CHECK(t, km.find({Key::Z, platform::kModCtrl}, true) == Action::Undo);
    VF_CHECK(t, km.find({Key::Y, platform::kModCtrl}, false) == Action::Redo); // second slot
    VF_CHECK(t, km.find({Key::F3, 0}, false) == Action::CommandSearch);

    // The file keeps only the differences; loading it gives the same keymap.
    VF_CHECK(t, km.to_toml().find("\"edit.") == std::string::npos);
    km.set(Action::ToolPencil, 0, {Key::P, 0});
    km.set(Action::Undo, 1, {Key::Backspace, platform::kModAlt});
    km.set(Action::Hide, 0, {});
    VF_CHECK(t, km.conflict(Action::ToolPencil, 0) == Action::Separate); // P is taken in Edit mode
    const std::string text = km.to_toml();
    editor::Keymap loaded;
    std::vector<std::string> warnings;
    VF_CHECK(t, loaded.load_toml(text, "keymap.toml", &warnings) && warnings.empty());
    for (u32 i = 1; i < editor::kActionCount; ++i) {
        for (u32 s = 0; s < editor::kBindingSlots; ++s) {
            VF_CHECK(t, loaded.get(static_cast<Action>(i), s) == km.get(static_cast<Action>(i), s));
        }
    }
    VF_CHECK(t, !loaded.get(Action::Hide, 0).bound() && !loaded.is_default(Action::Hide));

    // Bad entries are skipped one by one; the rest of the file still applies.
    warnings.clear();
    VF_CHECK(t, loaded.load_toml("format = \"vfkeymap\"\nversion = 1\n[keys]\n\"no.such\" = \"A\"\n"
                                 "\"tool.eraser\" = \"Hyper+E\"\n\"tool.fill\" = \"Shift+K\"\n",
                                 "keymap.toml", &warnings));
    VF_CHECK(t, warnings.size() == 2);
    VF_CHECK(t, loaded.is_default(Action::ToolEraser));
    VF_CHECK(t, loaded.get(Action::ToolFill, 0) == (KeyBinding{Key::K, platform::kModShift}));
    warnings.clear();
    VF_CHECK(t, !loaded.load_toml("format = \"other\"\n", "x.toml", &warnings) && warnings.size() == 1);
    warnings.clear();
    VF_CHECK(t, !loaded.load_toml("format = = 1", "x.toml", &warnings) && warnings.size() == 1);
}

// Autosave writes copies of changed models, drops them when a model is saved or closed, and the
// copies of a session that did not exit cleanly are found, recovered and discarded.
void run_autosave_tests(test::Runner& t) {
    t.begin("editor: autosave and crash recovery");
    const std::string dir =
        platform::temp_dir() + std::format("vf_autosave_test_{}/", platform::process_id());
    for (const std::string& name : platform::dir_list(dir)) {
        platform::file_delete(dir + name);
    }

    model::Session s;
    model::Document& d = s.create(model::Model::make_default("robot"));
    d.path = "C:/models/robot.vfmodel.toml";
    const u64 hash = d.model.hash();

    // A crashed session: a process id that does not run (0 is never a user process).
    {
        editor::Autosave crashed;
        crashed.init(dir, 0, nullptr);
        crashed.save_now(s); // not dirty: nothing to copy
        VF_CHECK(t, crashed.copies_written() == 0);
        d.dirty = true;
        crashed.save_now(s);
        VF_CHECK(t, crashed.copies_written() == 1 && crashed.tracked() == 1);
        crashed.save_now(s); // unchanged since the copy
        VF_CHECK(t, crashed.copies_written() == 1);
        // no shutdown(): the process "crashes"
    }

    // A copy no manifest lists, from a dead session: unrecoverable, removed.
    std::string ignored;
    VF_CHECK(t, platform::file_write_atomic(dir + "0_dead_5.vfmodel.toml", "x", &ignored));

    editor::Autosave a;
    a.init(dir, platform::process_id(), nullptr);
    VF_CHECK(t, a.find_recoverable().size() == 1); // looking does not remove anything recoverable
    VF_CHECK(t, !platform::file_exists(dir + "0_dead_5.vfmodel.toml"));
    std::vector<editor::RecoveryItem> items = a.find_recoverable();
    VF_CHECK(t, items.size() == 1);
    if (items.size() == 1) {
        VF_CHECK(t, items[0].name == "robot" && items[0].path == d.path && items[0].pid == 0);
        VF_CHECK(t, !items[0].time.empty() && platform::file_exists(items[0].file));
        model::Model back;
        u32 active = 0;
        std::string error;
        VF_CHECK(t, model::load_model(items[0].file, &back, &active, &error));
        VF_CHECK(t, back.hash() == hash);
        a.discard(items[0]);
        VF_CHECK(t, !platform::file_exists(items[0].file));
        VF_CHECK(t, a.find_recoverable().empty());
    }

    // This session: a copy while the model is changed, gone once it is saved or closed.
    a.set_interval_minutes(1);
    a.update(s, 1); // starts the interval
    VF_CHECK(t, a.copies_written() == 0);
    a.update(s, 1 + 61ull * 1'000'000'000ull);
    VF_CHECK(t, a.copies_written() == 1 && a.tracked() == 1);
    d.dirty = false; // saved (by the window or an agent)
    a.update(s, 2 + 61ull * 1'000'000'000ull);
    VF_CHECK(t, a.tracked() == 0);
    d.dirty = true;
    a.save_now(s);
    VF_CHECK(t, a.tracked() == 1);
    s.close(d.id);
    a.update(s, 3 + 61ull * 1'000'000'000ull);
    VF_CHECK(t, a.tracked() == 0);

    // A clean exit leaves nothing behind.
    model::Document& d2 = s.create(model::Model::make_default("tree"));
    d2.dirty = true;
    a.save_now(s);
    VF_CHECK(t, !platform::dir_list(dir).empty());
    a.shutdown();
    VF_CHECK(t, platform::dir_list(dir).empty());
    platform::dir_remove_empty(dir);
}
