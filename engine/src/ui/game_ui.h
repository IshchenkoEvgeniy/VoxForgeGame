#pragma once

#include "core/types.h"
#include "render/renderer.h"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace vf::reflect {
struct TypeInfo;
}

// The interface of a game on RmlUi (docs/architecture/10-game-modes.md, "Экраны"; ADR-064): screens are
// *.rml and *.rcss files of a content pack, their data are structs with a schema, buttons run commands.
// Works without a window and without a GPU: scenarios and AI read the screen as text and click.
// RmlUi keeps its state in library globals, like Dear ImGui (the exception to P8), so there is one
// GameUi at a time.
namespace vf::ui {

struct UiCommand {
    std::string name, args_json;
};

// What a screen shows, for people who cannot see it.
struct UiItem {
    std::string screen, id, classes, text;
    f32 x = 0, y = 0, w = 0, h = 0; // pixels
    bool field = false;             // a text field; `text` is what stands there
};

struct UiInput {
    f32 x = 0, y = 0;  // pixels
    f32 wheel = 0;     // > 0: away from the user
    bool held[3]{};    // left, right, middle
    bool pressed[3]{}; // since the last call, even if up again
    bool shift = false, ctrl = false, alt = false;
};

enum class UiKey : u8 { // for a text field
    None,
    Backspace,
    Delete,
    Left,
    Right,
    Up,
    Down,
    Home,
    End,
    Enter,
    SelectAll,
    Copy,
    Cut,
    Paste
};

class GameUi {
  public:
    // Pictures that are no files: "model:<name>". False: not known.
    using LoadPicture = bool (*)(void* user, std::string_view source, u32* width, u32* height,
                                 std::vector<u8>* rgba);

    GameUi();
    GameUi(const GameUi&) = delete;
    GameUi& operator=(const GameUi&) = delete;
    ~GameUi();

    // {{ keys('game:jump', x) }} in a screen: the keys of an action, read again when x changes.
    using KeysText = std::string (*)(void* user, std::string_view action);

    [[nodiscard]] bool init(LoadPicture load, KeysText keys, void* user, std::string* error);
    // A data model: <body data-model="name">, fields are its variables. `type` and `data` outlive this.
    [[nodiscard]] bool bind(const reflect::TypeInfo& type, const void* data, std::string* error);
    // A font file of the game (.ttf, .otf); screens name it by its family. Before open().
    [[nodiscard]] bool add_font(const std::string& path, std::string* error);
    // Everything RmlUi complains about in the file is an error.
    [[nodiscard]] bool open(std::string_view name, const std::string& path, std::string* error);
    void show(std::string_view name, bool on);

    // Lays the screens out for a target of this size, after reading what changed in the data.
    void update(u32 width, u32 height, f32 scale = 1.0f);
    void input(const UiInput& in);
    void leave(); // the mouse belongs to the game
    // A click in the middle of the element with this id.
    [[nodiscard]] bool click(std::string_view id, u32 button, bool shift, std::string* error);
    [[nodiscard]] bool hover(std::string_view id, std::string* error);

    // Text fields: <input type="text" id="name" maxlength="24"/>. {{typed('name')}} is what stands there,
    // also for a command: run('game.new', 'name', typed('name')). enter="ok": the Enter key clicks the
    // element "ok". autofocus="": letters go there as soon as the screen appears.
    bool typing() const; // a field has the keyboard
    void text(std::string_view utf8);
    void key(UiKey key, bool shift, bool ctrl);
    void stop_typing();
    // Replaces the text of a field and leaves the keyboard to it.
    [[nodiscard]] bool type(std::string_view id, std::string_view text, bool enter, std::string* error);

    // Without a mouse: to the next thing to press in this direction (-1, 0, 1).
    void go(int right, int down);
    void mouse(f32* x, f32* y) const;
    void refresh(); // everything that depends on data is read again

    std::vector<UiCommand> take_commands(); // what was asked for since the last call, in order
    std::vector<UiItem> items() const;      // visible elements with an id or a text

    // Prepares the pictures of what update() laid out (they may be rendered with `renderer`), then gives the
    // function that records it. The overlay is valid until the next update().
    render::Overlay overlay(render::Renderer& renderer);
    void release_gpu(); // before the renderer goes

  private:
    struct Impl;
    std::unique_ptr<Impl> m;
};

} // namespace vf::ui
