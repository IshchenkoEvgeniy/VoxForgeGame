// Interface tests without a window: translations and key names (the editor's keymap uses them).
#include "platform/window.h"
#include "test.h"
#include "ui/i18n.h"

#include <cstring>
#include <string>

using namespace vf;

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
}
