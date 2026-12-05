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
    {"you", "вы"},
    {"AI", "ИИ"},
    {"recipe", "рецепт"},
    {"game", "игра"},
    {"Made by the AI agent %s", "Сделал ИИ-агент %s"},
    {"Save New Version", "Сохранить новую версию"},
    {"Saves the next version next to the file: robot_001, robot_002, ...",
     "Сохраняет следующую версию рядом с файлом: robot_001, robot_002, ..."},
    {"Files", "Файлы"},
    {"Autosave every", "Автосохранение каждые"},
    {"%d min", "%d мин"},
    {"Copies of changed models go to the autosave folder; after a crash the editor offers to recover "
     "them. 0 turns autosave off",
     "Копии изменённых моделей сохраняются в папку автосохранений; после сбоя редактор предложит их "
     "восстановить. 0 выключает автосохранение"},
    {"Save Copies Now", "Сохранить копии сейчас"},
    {"Copies are kept in", "Копии хранятся в"},
    {"Copies written", "Записано копий"},
    {"Recover Models", "Восстановление моделей"},
    {"The editor did not close properly last time. Copies of unsaved models were found:",
     "В прошлый раз редактор закрылся некорректно. Найдены копии несохранённых моделей:"},
    {"(never saved)", "(ни разу не сохранялась)"},
    {"Recover", "Восстановить"},
    {"Discard", "Удалить"},
    {"Recover All", "Восстановить все"},
    {"Discard All", "Удалить все"},
    {"Later", "Позже"},
    {"Recovered", "Восстановлена модель"},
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
    // Tools (E2.2)
    {"Tools", "Инструменты"},
    {"Pencil", "Карандаш"},
    {"Eraser", "Ластик"},
    {"Paint", "Покраска"},
    {"Paint##sel", "Покрасить##sel"},
    {"Fill", "Заливка"},
    {"Eyedropper", "Пипетка"},
    {"Box select", "Выделение рамкой"},
    {"Lasso select", "Лассо"},
    {"Wand", "Палочка"},
    {"Face select", "Выделение грани"},
    {"LMB: draw  Ctrl+LMB: pick colour  [ ]: size", "ЛКМ: рисовать  Ctrl+ЛКМ: взять цвет  [ ]: размер"},
    {"LMB: erase  [ ]: size", "ЛКМ: стереть  [ ]: размер"},
    {"LMB: recolour  Ctrl+LMB: pick colour  [ ]: size",
     "ЛКМ: перекрасить  Ctrl+ЛКМ: взять цвет  [ ]: размер"},
    {"LMB: recolour the region  Shift+LMB: fill the empty area in front of the face",
     "ЛКМ: перекрасить область  Shift+ЛКМ: залить пустоту перед гранью"},
    {"LMB: pick the colour under the cursor", "ЛКМ: взять цвет под курсором"},
    {"Drag: select in a rectangle  Click: face  Shift: add  Ctrl: subtract",
     "Тянуть: выделить рамкой  Клик: грань  Shift: добавить  Ctrl: вычесть"},
    {"Drag: select in a freehand outline  Shift: add  Ctrl: subtract",
     "Тянуть: обвести контур  Shift: добавить  Ctrl: вычесть"},
    {"Click: connected voxels  Shift: add  Ctrl: subtract",
     "Клик: связные воксели  Shift: добавить  Ctrl: вычесть"},
    {"Click: the flat face under the cursor  Shift: add  Ctrl: subtract  Alt+E: extrude",
     "Клик: плоская грань под курсором  Shift: добавить  Ctrl: вычесть  Alt+E: выдавить"},
    {"Cube", "Куб"},
    {"Sphere", "Шар"},
    {"Symmetry", "Симметрия"},
    {"In the clicked layer", "Только в слое клика"},
    {"Same colour only", "Только тот же цвет"},
    {"Selected", "Выделено"},
    {"Extrude", "Выдавить"},
    {"Grow", "Расширить"},
    {"Shrink", "Сузить"},
    {"Invert", "Инвертировать"},
    {"None", "Снять"},
    {"Selection Highlight", "Подсветка выделения"},
    {"Select a part in the outliner first", "Сначала выберите часть в структуре"},
    {"Extrude: select a face first (F)", "Выдавливание: сначала выделите грань (F)"},
    {"Extrude: point at a face to choose the direction",
     "Выдавливание: наведите на грань, чтобы задать направление"},
    // Shapes and the last operation panel
    {"Add shape", "Добавить фигуру"},
    {"Box", "Параллелепипед"},
    {"Ellipsoid", "Эллипсоид"},
    {"Cylinder", "Цилиндр"},
    {"Cone", "Конус"},
    {"Pyramid", "Пирамида"},
    {"Torus", "Тор"},
    {"Last operation", "Последняя операция"},
    {"Shape", "Фигура"},
    {"From", "От"},
    {"To", "До"},
    {"Axis", "Ось"},
    {"Flip", "Перевернуть"},
    {"Hollow", "Стенка"},
    {"Mode", "Режим"},
    {"Add", "Добавить"},
    {"Remove", "Удалить"},
    {"Use the current colour", "Взять текущий цвет"},
    // Object mode (E2.3)
    {"Edit Mode", "Воксели"},
    {"Object Mode", "Объекты"},
    {"Switch between Edit (voxels) and Object (whole parts)",
     "Переключение между правкой вокселей и частями целиком"},
    {"X-Ray", "Рентген"},
    {"Duplicate", "Дублировать"},
    {"Join", "Объединить"},
    {"Hide", "Скрыть"},
    {"Show all", "Показать все"},
    {"Transform the active part", "Преобразовать активную часть"},
    {"Move", "Перемещение"},
    {"Rotate", "Повернуть"},
    {"Scale", "Масштаб"},
    {"Mirror", "Отразить"},
    {"A model keeps at least one part", "В модели должна остаться хотя бы одна часть"},
    {"Join: Shift+click the parts to join into the active one",
     "Объединение: Shift+клик по частям, которые влить в активную"},
    {"Select voxels first, or press Tab for Object mode",
     "Сначала выделите воксели или нажмите Tab для режима объектов"},
    {"Scale works on whole parts: press Tab for Object mode",
     "Масштаб работает с частями целиком: нажмите Tab для режима объектов"},
    {"The part is empty", "Часть пуста"},
    {"X/Y/Z: axis  digits: value  Ctrl: fine steps  LMB/Enter: apply  RMB/Esc: cancel",
     "X/Y/Z: ось  цифры: значение  Ctrl: мелкий шаг  ЛКМ/Enter: применить  ПКМ/Esc: отмена"},
    {"Object: LMB select  Shift: add", "Объекты: ЛКМ выбор  Shift: добавить"},
    // Actions and keys (E2.4)
    {"Search Commands...", "Поиск команд..."},
    {"Repeat Last", "Повторить последнее"},
    {"Repeat Last: move", "Повторить последнее: перемещение"},
    {"Find any action of the editor or command of the engine and run it",
     "Найти любое действие редактора или команду движка и выполнить"},
    {"Switch Edit / Object Mode", "Переключить воксели / объекты"},
    {"Smaller Brush", "Кисть меньше"},
    {"Bigger Brush", "Кисть больше"},
    {"Symmetry X", "Симметрия X"},
    {"Symmetry Y", "Симметрия Y"},
    {"Symmetry Z", "Симметрия Z"},
    {"Select All", "Выделить всё"},
    {"Select None", "Снять выделение"},
    {"Invert Selection", "Инвертировать выделение"},
    {"Grow Selection", "Расширить выделение"},
    {"Shrink Selection", "Сузить выделение"},
    {"Delete Selected Voxels", "Удалить выделенные воксели"},
    {"Separate to New Part", "Выделение в новую часть"},
    {"Copy", "Копировать"},
    {"Paste", "Вставить"},
    {"Add Shape", "Добавить фигуру"},
    {"Last Operation Panel", "Панель «Последняя операция»"},
    {"Hide Others", "Скрыть остальные"},
    {"Delete Parts", "Удалить части"},
    {"Select All Parts", "Выбрать все части"},
    {"Select No Parts", "Снять выбор частей"},
    {"Everywhere", "Везде"},
    {"Both Modes", "Оба режима"},
    {"Keys", "Клавиши"},
    {"Interface", "Интерфейс"},
    {"Theme", "Тема"},
    {"Dark", "Тёмная"},
    {"Light", "Светлая"},
    {"High Contrast", "Контрастная"},
    {"Command names in tooltips", "Имена команд в подсказках"},
    {"Tooltips show the engine command a button runs: an agent can do the same through RPC",
     "Подсказки показывают команду движка за кнопкой: агент может сделать то же по RPC"},
    {"Command", "Команда"},
    {"Key", "Клавиша"},
    {"Nothing to repeat yet", "Повторять пока нечего"},
    {"Keymap", "Раскладка клавиш"},
    {"Click a key to change it, then press the new key with its modifiers. Esc cancels, right click "
     "removes the key. Keys are physical: the keyboard layout does not matter.",
     "Нажмите на клавишу, чтобы сменить её, затем нажмите новую вместе с модификаторами. Esc — "
     "отмена, правый клик убирает клавишу. Клавиши физические: раскладка клавиатуры не важна."},
    {"Filter", "Фильтр"},
    {"Reset All", "Сбросить всё"},
    {"Action", "Действие"},
    {"Second Key", "Вторая клавиша"},
    {"Press a key...", "Нажмите клавишу..."},
    {"Also bound to: %s", "Та же клавиша у: %s"},
    {"Back to the default key", "Вернуть клавишу по умолчанию"},
    {"See through the model", "Смотреть сквозь модель"},
    {"Mirror strokes across the plane through the model origin",
     "Отражать мазки относительно плоскости через начало модели"},
    {"Copy the selection one voxel along the face normal", "Копия выделения на воксель по нормали грани"},
    {"Recolour the selection with the current colour", "Перекрасить выделение текущим цветом"},
    {"Copy the active part", "Копия активной части"},
    {"Join the selected parts into the active one", "Влить выбранные части в активную"},
    {"Rotate the voxels of the active part around the centre of its bounds",
     "Повернуть воксели активной части вокруг центра её границ"},
    // F3 command search (E2.4)
    {"Search actions and commands...", "Поиск действий и команд..."},
    {"Type to search. Recently run items appear here.",
     "Начните вводить. Здесь появятся недавно выполненные."},
    {"Nothing found", "Ничего не найдено"},
    {"Up/Down: choose  Enter: run  Esc: close  Actions first, then engine commands",
     "Вверх/вниз: выбор  Enter: выполнить  Esc: закрыть  Сначала действия, потом команды движка"},
    {"Unknown command", "Неизвестная команда"},
    {"The params are not valid JSON", "Параметры — не корректный JSON"},
    {"required", "обязательный"},
    {"not valid JSON", "не корректный JSON"},
    {"Params (JSON)", "Параметры (JSON)"},
    {"No parameters", "Без параметров"},
    {"Send this parameter (otherwise the command's default)",
     "Передать параметр (иначе значение по умолчанию у команды)"},
    {"Run", "Выполнить"},
    {"Copy JSON", "Копировать JSON"},
    {"Error", "Ошибка"},
    {"Result", "Результат"},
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
