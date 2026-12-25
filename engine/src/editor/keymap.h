#pragma once

#include "core/types.h"
#include "platform/window.h"

#include <string>
#include <string_view>
#include <vector>

// Editor actions and their keys (phase 3 E2.4; chapter 11, ADR-037). Every hotkey of the editor is
// an action from one table: the dispatcher, the menus, the tooltips, the F3 search and the keymap
// file all read it, so a remapped key shows up everywhere. No ImGui here: the native tests check
// the table and the file format without a window.
namespace vf::editor {

// Where an action's key works. Edit, Object (Tab) and Pose (Ctrl+Tab) are the modes of the editor;
// Both is any of them; Stand: the test stand of block families is shown; Boxes: a box model is shown; Global
// also works with no model open.
enum class ActionContext : u8 { Global, Edit, Object, Both, Pose, Stand, Boxes, Plan, Wiki, Board, Stages };

// A key with exact modifiers (platform::kMod*). Key::None: not bound.
struct KeyBinding {
    platform::Key key = platform::Key::None;
    u8 mods = 0;
    bool bound() const { return key != platform::Key::None; }
    bool operator==(const KeyBinding&) const = default;
};

// "Ctrl+Shift+Z", "Alt+E", "F3", "" for an unbound key. Modifiers in the order Ctrl, Shift, Alt.
std::string binding_name(KeyBinding b);
// Parses binding_name's format (case-insensitive, any modifier order); "" is unbound.
bool binding_from_name(std::string_view text, KeyBinding* out);
// Short text for menus and tooltips: "Ctrl+[" instead of "Ctrl+LeftBracket".
std::string binding_label(KeyBinding b);

enum class Action : u16 {
    None,
    // Global
    FileNew,
    FileOpen,
    FileSave,
    FileSaveAs,
    FileSaveIncremental,
    FileClose,
    Quit,
    Undo,
    Redo,
    CommandSearch,
    RepeatLast,
    ToggleMode,
    ToggleXRay,
    CycleShading,
    TogglePose,
    LocalView,
    TogglePlan,
    ToggleWiki,
    ToggleBoard,
    ToggleStages,
    // Edit mode: tools
    ToolPencil,
    ToolEraser,
    ToolPaint,
    ToolFill,
    ToolEyedropper,
    ToolSculpt,
    ToolSelectBox,
    ToolSelectLasso,
    ToolSelectWand,
    ToolSelectFace,
    ToolRuler,
    BrushSmaller,
    BrushBigger,
    SymmetryX,
    SymmetryY,
    SymmetryZ,
    // Edit mode: selection
    SelectAll,
    SelectNone,
    SelectInvert,
    SelectGrow,
    SelectShrink,
    SelectionDelete,
    Extrude,
    Separate,
    Copy,
    Paste,
    AddShape,
    LastOperationPanel,
    // Both modes
    Move,
    Rotate,
    // Object mode
    Scale,
    Duplicate,
    Join,
    Hide,
    HideOthers,
    ShowAll,
    DeleteParts,
    SelectAllParts,
    SelectNoParts,
    // Pose mode
    ScaleBones,
    AddBone,
    DeleteBone, // or the selected keys, with the mouse over the Timeline
    SelectAllBones,
    SelectNoBones,
    InsertKey,
    ResetPose,
    MirrorPose,
    PlayStop,
    NextFrame,
    PreviousFrame,
    NextKey,
    PreviousKey,
    // The stand (stand.cpp)
    StandPlace,
    StandErase,
    StandPick,
    StandUse,
    StandRotate,
    StandNextState,
    StandLayout,
    StandCheck,
    // Box models (boxes.cpp)
    BoxEdit,
    BoxPaint,
    BoxFill,
    BoxPick,
    BoxAdd,
    BoxDuplicate,
    BoxDelete,
    // The Plan page (plan_page.cpp)
    PlanAdd,
    PlanDelete,
    PlanFit,
    // The Encyclopedia page (wiki_page.cpp)
    WikiAdd,
    WikiDelete,
    WikiFind,
    WikiBack,
    WikiForward,
    // The board of the content (board_page.cpp)
    BoardAdd,
    BoardDelete,
    BoardFit,
    // The stages of the game (stages_page.cpp)
    StagesAdd,
    Count
};

struct ActionInfo {
    const char* id;    // stable name in the keymap file, e.g. "edit.undo"
    const char* label; // English, translated with tr()
    ActionContext context;
    const char* command; // the engine command it runs, for tooltips and F3 ("" if none)
    KeyBinding defaults[2];
};

inline constexpr u32 kActionCount = static_cast<u32>(Action::Count);
inline constexpr u32 kBindingSlots = 2;

const ActionInfo& action_info(Action a);
Action action_from_id(std::string_view id); // Action::None if unknown

// Two contexts can be active at the same time: their actions must not share a key.
bool contexts_overlap(ActionContext a, ActionContext b);

class Keymap {
  public:
    Keymap() { reset(); }
    void reset();         // all actions to their default keys
    void reset(Action a); // one action
    bool is_default(Action a) const;

    KeyBinding get(Action a, u32 slot) const { return m_keys[static_cast<u32>(a)][slot]; }
    void set(Action a, u32 slot, KeyBinding b) { m_keys[static_cast<u32>(a)][slot] = b; }

    // The action bound to `b` that works in the current mode (first in table order); None if none.
    Action find(KeyBinding b, bool object_mode, bool pose_mode = false) const;
    Action find(KeyBinding b, ActionContext mode) const;
    // Another action whose key in some slot equals `a`'s key in `slot` in an overlapping context.
    Action conflict(Action a, u32 slot) const;
    // Text for menus and tooltips: the first bound key, "" if none.
    std::string hint(Action a) const;

    // The keymap file (%APPDATA%/VoxForge/keymap.toml) lists only actions whose keys differ from
    // the defaults: `"edit.undo" = ["Ctrl+Z", "Ctrl+Y"]`, `[]` for an unbound action.
    std::string to_toml() const;
    // Starts from the defaults. Unknown actions and bad keys are skipped with a warning each;
    // false only if the text is not TOML or not a keymap.
    bool load_toml(std::string_view text, std::string_view source, std::vector<std::string>* warnings);

  private:
    KeyBinding m_keys[kActionCount][kBindingSlots];
};

} // namespace vf::editor
