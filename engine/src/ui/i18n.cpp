#include "ui/i18n.h"

namespace vf::ui {
namespace {

struct Entry {
    const char* en;
    const char* ru;
};

// English source text -> Russian. Keep sorted by area; a missing entry shows the English text.
constexpr Entry kRussian[] = {
    // Menus
    {"File", "Файл"},
    {"Edit", "Правка"},
    {"View", "Вид"},
    {"Help", "Справка"},
    {"New", "Новая"},
    {"Open...", "Открыть..."},
    {"Save", "Сохранить"},
    {"Save As...", "Сохранить как..."},
    {"Import .vox...", "Импорт .vox..."},
    {"Export .vox...", "Экспорт .vox..."},
    {"Close", "Закрыть"},
    {"Quit", "Выход"},
    {"Undo", "Отменить"},
    {"Redo", "Повторить"},
    {"Settings...", "Настройки..."},
    {"Front", "Спереди"},
    {"Back", "Сзади"},
    {"Right", "Справа"},
    {"Left", "Слева"},
    {"Top", "Сверху"},
    {"Bottom", "Снизу"},
    {"Orthographic", "Ортографическая"},
    {"Frame Model", "Показать модель целиком"},
    {"Grid", "Сетка"},
    {"Ambient Occlusion", "Затенение (AO)"},
    {"Clip Off", "Убрать сечение"},
    {"Reset Layout", "Сбросить раскладку"},
    {"About VoxForge", "О VoxForge"},
    {"Dear ImGui Demo", "Демо Dear ImGui"},
    // Panels
    {"Outliner", "Структура"},
    {"Properties", "Свойства"},
    {"Palette", "Палитра"},
    {"History", "История"},
    {"Settings", "Настройки"},
    {"No model open", "Нет открытой модели"},
    {"New Model", "Новая модель"},
    {"Part", "Часть"},
    {"Parts", "Частей"},
    {"part", "часть"},
    {"Visible", "Видна"},
    {"Locked", "Закреплена"},
    {"+ Part", "+ Часть"},
    {"Delete Part", "Удалить часть"},
    {"Rename", "Переименовать"},
    {"Add Child Part", "Добавить дочернюю часть"},
    {"Delete", "Удалить"},
    {"Model", "Модель"},
    {"Name", "Имя"},
    {"not saved", "не сохранена"},
    {"Voxels", "Вокселей"},
    {"Size", "Размер"},
    {"Voxel size", "Размер вокселя"},
    {"Active Part", "Активная часть"},
    {"Offset", "Смещение"},
    {"Parent", "Родитель"},
    {"(none)", "(нет)"},
    {"Colour", "Цвет"},
    {"+ Colour", "+ Цвет"},
    {"Right click: edit", "Правый клик: изменить"},
    {"(original)", "(исходное состояние)"},
    {"Steps", "Шагов"},
    // Status bar, dialogs, notifications
    {"MMB: orbit  Shift+MMB: pan  Wheel: zoom  Numpad 1/3/7: views",
     "СКМ: вращение  Shift+СКМ: сдвиг  Колесо: масштаб  Numpad 1/3/7: виды"},
    {"Unsaved Changes", "Несохранённые изменения"},
    {"Model '%s' has unsaved changes.", "В модели «%s» есть несохранённые изменения."},
    {"Don't Save", "Не сохранять"},
    {"Cancel", "Отмена"},
    {"These models have unsaved changes:", "В этих моделях есть несохранённые изменения:"},
    {" (never saved)", " (ещё не сохранялась)"},
    {"Save All and Quit", "Сохранить все и выйти"},
    {"Save the new models with File > Save As first", "Сначала сохраните новые модели: Файл > Сохранить как"},
    {"Quit Without Saving", "Выйти без сохранения"},
    {"Saved", "Сохранено:"},
    {"Exported", "Экспортировано:"},
    {"Language", "Язык"},
    {"Interface Scale", "Масштаб интерфейса"},
    {"Voxel model editor of the VoxForge engine", "Редактор воксельных моделей движка VoxForge"},
    {"Third-party software:", "Сторонние компоненты:"},
};

} // namespace

const char* language_code(Language lang) {
    return lang == Language::Russian ? "ru" : "en";
}

bool language_from_code(std::string_view code, Language* out) {
    if (code == "ru") {
        *out = Language::Russian;
        return true;
    }
    if (code == "en") {
        *out = Language::English;
        return true;
    }
    return false;
}

Translator::Translator() {
    m_ru.reserve(sizeof(kRussian) / sizeof(kRussian[0]));
    for (const Entry& e : kRussian) {
        m_ru.emplace(e.en, e.ru);
    }
}

const char* Translator::tr(const char* english) const {
    if (m_lang == Language::English) {
        return english;
    }
    const auto it = m_ru.find(english);
    return it != m_ru.end() ? it->second : english;
}

bool Translator::check_table(std::string* problem) {
    auto placeholders = [](std::string_view s) {
        std::string out;
        for (usize i = 0; i + 1 < s.size(); ++i) {
            if (s[i] == '%') {
                out += s[i + 1];
                ++i;
            }
        }
        return out;
    };
    std::unordered_map<std::string_view, int> seen;
    for (const Entry& e : kRussian) {
        const std::string_view en = e.en, ru = e.ru;
        if (en.empty() || ru.empty()) {
            *problem = std::string("empty entry near '") + e.en + "'";
            return false;
        }
        if (++seen[en] > 1) {
            *problem = std::string("duplicate entry '") + e.en + "'";
            return false;
        }
        if (placeholders(en) != placeholders(ru)) {
            *problem = std::string("placeholders differ in '") + e.en + "'";
            return false;
        }
    }
    return true;
}

usize Translator::entry_count() {
    return sizeof(kRussian) / sizeof(kRussian[0]);
}

} // namespace vf::ui
