#pragma once

#include "app/boxes.h"
#include "app/viewport.h"
#include "board/board.h"
#include "core/types.h"
#include "editor/autosave.h"
#include "editor/keymap.h"
#include "model/model.h"
#include "platform/window.h"
#include "stages/stages.h"
#include "ui/ui.h"
#include "wiki/wiki.h"

#include <map>
#include <string>
#include <string_view>
#include <vector>

struct VfEngine;
struct ImTextureData;
namespace vf::blocks {
struct BlockType;
struct LoadedFamily;
} // namespace vf::blocks

// The model editor's interface (phase 3 E2; chapter 11, "Функции", ADR-034): docked panels around
// the 3D viewport, menus, hotkeys, notifications. The editor only shows state and turns the
// person's actions into commands (source "user"): everything it does an agent can do through RPC,
// and every action lands in the command journal and the model history.
namespace vf::editor {

struct TimelineKey { // a key of a bone's channel, or of a part's visibility
    u32 bone = 0, part = 0;
    model::Channel channel = model::Channel::Location;
    i32 frame = 0;
    friend bool operator==(const TimelineKey&, const TimelineKey&) = default;
};
enum class TimelineDrag : u8 { None, Scrub, Keys, Event, Box, Value };

// Box models: tool (edit, paint, fill, pick), what is chosen and the drag that goes on.
struct BoxUi {
    u8 tool = 0, face = 0;
    i32 selected = 0; // -1: none
    std::string slot;
    f32 color[4] = {0.55f, 0.38f, 0.22f, 1};
    bool erase = false;
    BoxHit hit;            // under the mouse
    bool dragging = false; // the next change of this drag joins its undo step
    bool pull = false;     // a side is pulled in the viewport
    model::Vec3 pull_at{}, pull_dir{}, pull_from{}, pull_to{};
    bool stroke = false, painted = false; // painting in the viewport; the stroke has an undo step
    i32 stroke_element = -1, last_x = 0, last_y = 0;
    bool uv_drag = false, uv_resize = false;
    f32 press_x = 0, press_y = 0, press_uv[4] = {};
};

struct LibraryUi {
    struct Entry {
        std::string path, name;
        const char* kind;
        std::string command; // that opens it
        i32 icon;            // place in the atlas; -1: none
    };
    std::string folder, filter;
    std::vector<Entry> entries;
    bool scanned = false;
    i32 icons = 0;
    std::unique_ptr<ImTextureData> atlas;
    LibraryUi();
    ~LibraryUi();
};

// The Plan page (plan_page.cpp).
struct PlanUi {
    enum class Drag : u8 { None, Pan, Cards, Link };
    struct Frame { // of a group, on the map
        std::string id;
        f32 x0, y0, x1, y1;
    };
    f32 x = 0, y = 0, zoom = 1; // the point of the map in the middle
    bool fit = true;
    i32 settle = 0;              // frames that fit goes on for
    std::string path, last_path; // shown; the one of the last session
    std::string selected, next_selected, hovered, filter;
    bool all_links = false;  // arrows between groups are drawn for every card, not only the asked one
    bool select = false;     // next_selected becomes selected at the end of the frame
    bool edit_title = false; // the title field takes the keyboard
    Drag drag = Drag::None;
    std::vector<std::string> dragged;
    std::string link;   // the card an arrow is pulled from
    f32 dx = 0, dy = 0; // of the dragged cards
    std::vector<Frame> frames;
    char task[512] = {};
};

// The board of the content (board_page.cpp, board_panel.cpp).
struct BoardUi {
    enum class Drag : u8 { None, Pan, Card, Link };
    f32 x = 0, y = 0, zoom = 1; // the point of the map in the middle; pixels per unit are zoom * kUnit
    bool fit = true;
    i32 settle = 0;              // frames that fit goes on for
    std::string path, last_path; // shown; the one of the last session
    std::string wiki_path;       // the pictures are of this one
    std::string group;           // shown
    std::string selected, next_selected, hovered, filter;
    bool select = false; // next_selected becomes selected at the end of the frame
    bool edit_title = false;
    bool problems = false; // the list of all of them instead of the panel
    Drag drag = Drag::None;
    std::string held;         // the card that is moved or an arrow is pulled from
    f32 dx = 0, dy = 0;       // of the moved card
    f32 mid_x = 0, mid_y = 0; // of the map on the screen
};

// The stages of the game (stages_page.cpp).
struct StagesUi {
    std::string path, last_path; // shown; the one of the last session
    std::string wiki_path;       // the pictures are of this one
    std::string command, params; // to run at the end of the frame
};

// The Encyclopedia page (wiki_page.cpp, wiki_entry.cpp; its pictures: wiki_pictures.cpp).
struct WikiPack;
struct WikiUi {
    struct Place {
        std::string section; // empty: the main page
        std::string group;   // of the section; empty: all
        std::string entry;   // "section/id"; empty: none is open
        friend bool operator==(const Place&, const Place&) = default;
    };
    std::string path, last_path;
    Place at, next; // next: taken at the end of the frame with `go`
    std::vector<Place> back, forward;
    bool go = false;
    bool edit_title = false, focus_filter = false;
    u32 scroll = 0;        // frames in which the open entry is brought into view
    bool problems = false; // the list shows what wiki.check finds
    bool edit = false;     // the open entry is a form, not a page to read
    bool open_setup = false;
    bool setup = false; // the section itself: its name, groups and fields
    bool tiles = true;  // or a list
    std::string filter;
    i32 status = -1; // only these

    struct Option { // of a filter by a field
        std::string value, title;
        std::vector<u32> rows; // that have it
    };
    struct Choice {
        std::string id, title;
        std::vector<Option> options;
        std::string value; // chosen; empty: any
    };
    std::vector<Choice> choices; // of the section
    std::string choices_for;
    struct Block { // entries under one heading
        std::string key, title;
        std::vector<u32> rows;
    };
    std::vector<Block> shown;
    std::string shown_for;              // the choice they were found for
    std::map<std::string, bool> closed; // blocks, by key
    std::vector<wiki::Problem> found;   // by the check
    u64 revision = 0;                   // of what is found

    std::map<std::string, i32> pictures; // of entries, by key: places in the atlas
    std::map<std::string, i32> files;    // by path
    std::map<std::string, std::unique_ptr<WikiPack>> packs;
    std::map<std::string, u64> pack_times;
    std::vector<i32> fresh; // have to go to the GPU
    i32 used = 0;           // places taken
    u32 drawn = 0;          // in this frame
    u64 draw_until = 0;
    std::unique_ptr<ImTextureData> atlas;
    char pick[128] = {};
    u32 chips = 0; // in the row that is being drawn
    WikiUi();
    ~WikiUi();
};

class Editor {
  public:
    bool init(VfEngine& e, std::string* error);
    void shutdown();

    // One frame of the interface: menus, panels and hotkeys; passes the rest of the input to the
    // viewport and sets its rectangle (the central area between the panels).
    void frame(VfEngine& e, const platform::WindowEvents& ev);
    render::Overlay overlay() { return m_ui.overlay(); }

    // The window's close button: asks about unsaved models first; quit() becomes true when the
    // editor may close.
    void request_quit(VfEngine& e);
    bool quit() const { return m_quit; }
    // Inside frame() (a command run from a panel must not start another interface frame).
    bool in_frame() const { return m_in_frame; }

    // Runs a command as the person at the window (history source "user"). Errors become a
    // notification and a log warning. `result`: the command's JSON result; `error_out`: the error text.
    bool run(VfEngine& e, std::string_view name, std::string_view params_json, std::string* result = nullptr,
             std::string* error_out = nullptr);
    void notify(std::string text, bool error);
    const char* tr(const char* english) const { return m_ui.tr(english); }

  private:
    friend struct SettingsAccess;   // ImGui ini handler (editor.cpp)
    friend struct EditorTestAccess; // engine/tests/rig_tests.cpp
    friend struct BoxTestAccess;    // engine/tests/box_tests.cpp
    friend struct StandTestAccess;  // engine/tests/blocks_tests.cpp
    friend struct PlanTestAccess;   // engine/tests/plan_tests.cpp
    friend struct StagesTestAccess; // engine/tests/stages_tests.cpp
    friend struct BoardTestAccess;  // engine/tests/board_tests.cpp
    friend struct WikiTestAccess;   // engine/tests/wiki_tests.cpp
    // Pending action after the "unsaved changes" question.
    enum class Pending : u8 { None, Quit, Close };
    enum DialogTag : u32 {
        kDialogOpen = 1,
        kDialogSaveAs,
        kDialogImport,
        kDialogExport,
        kDialogImage,
        kDialogReference,
        kDialogSaveFamily,
        kDialogSaveStand,
        kDialogStandModel,
        kDialogSaveBox,
        kDialogLibrary,
        kDialogOpenPlan,
        kDialogNewPlan,
        kDialogOpenWiki,
        kDialogNewWiki,
        kDialogOpenBoard,
        kDialogOpenStages
    };

    void dockspace(VfEngine& e, bool hidden);
    void build_default_layout(u32 dock_id);
    void main_menu(VfEngine& e);
    void status_bar(VfEngine& e);

    // Actions and keys (actions.cpp, E2.4): every hotkey is an Action of the keymap.
    void hotkeys(VfEngine& e, const platform::WindowEvents& ev);
    void do_action(VfEngine& e, Action a, const platform::WindowEvents& ev);
    bool action_available(VfEngine& e, Action a) const; // in the current mode, with what it needs
    static bool page_shown(const VfEngine& e);          // the plan or the encyclopedia covers the window
    static bool page_action_available(const VfEngine& e, Action a); // while one of them does
    void select_tool(VfEngine& e, u8 tool);
    void repeat_last(VfEngine& e, const platform::WindowEvents& ev);
    void remember_repeat(std::string_view name, std::string_view params);
    void load_keymap();
    void save_keymap();
    void keys_settings(VfEngine& e);
    void capture_key(const platform::WindowEvents& ev);
    // Tooltip of the last item: text, its key and (if enabled) the command it runs.
    void tip(const char* text, Action a = Action::None, const char* command = nullptr);
    const char* key_hint(Action a); // for menus: "" if unbound; valid until the next call

    // The Plan page over the whole window (plan_page.cpp, ADR-055).
    void toggle_plan(VfEngine& e);
    void plan_file(VfEngine& e, std::string path, bool create);
    void plan_page(VfEngine& e);
    void plan_canvas(VfEngine& e, f32 width, f32 height);
    void plan_card(VfEngine& e);
    void plan_add(VfEngine& e, f32 x, f32 y, const std::string& after);
    bool plan_edit(VfEngine& e, const std::string& card, const std::string& fields);
    void plan_action(VfEngine& e, Action a);

    // The board of the content over the whole window (board_page.cpp, ADR-095).
    void toggle_board(VfEngine& e);
    void board_file(VfEngine& e, const std::string& path);
    void board_page(VfEngine& e);
    void board_groups(VfEngine& e, f32 width);
    void board_canvas(VfEngine& e, f32 width, f32 height);
    void board_add(VfEngine& e, f32 x, f32 y, const std::string& after);
    void board_add_group(VfEngine& e);
    void board_go(const std::string& row); // at the end of the frame
    void board_action(VfEngine& e, Action a);
    void board_row(VfEngine& e, const board::Row& r); // board_panel.cpp
    void board_group(VfEngine& e, const board::Row& g);
    void board_problems(VfEngine& e);
    bool board_field(VfEngine& e, const board::Field& f, const board::Row& r, std::string* change,
                     std::string* go);
    bool board_icon(VfEngine& e, const std::string& icon, std::string* change);
    const wiki::Row* board_picture(const VfEngine& e, const board::Row& r) const;

    // The stages of the game over the whole window (stages_page.cpp, ADR-096).
    void toggle_stages(VfEngine& e);
    void stages_file(VfEngine& e, const std::string& path);
    void stages_add(VfEngine& e);
    void stages_page(VfEngine& e);
    void stages_column(VfEngine& e, u32 stage);
    void stages_list(VfEngine& e, u32 stage, const char* title, const char* field, const std::string& section,
                     const std::vector<std::string>& list);
    void stages_things(VfEngine& e, u32 stage);

    // The Encyclopedia page over the whole window (wiki_page.cpp, ADR-090).
    void toggle_wiki(VfEngine& e);
    void wiki_file(VfEngine& e, std::string path, bool create);
    void wiki_page(VfEngine& e);
    void wiki_bar(VfEngine& e);
    void wiki_sections(VfEngine& e, f32 width);
    void wiki_home(VfEngine& e);
    void wiki_collect(VfEngine& e); // what the list shows
    void wiki_list(VfEngine& e);
    void wiki_problems_list(VfEngine& e, usize limit);
    bool wiki_block_head(const WikiUi::Block& b, bool many);
    void wiki_tiles(VfEngine& e, const std::vector<u32>& rows);
    void wiki_rows(VfEngine& e, const std::vector<u32>& rows, bool many);
    void wiki_go(WikiUi::Place to);
    void wiki_step(bool forward);                      // through what was open
    void wiki_read(VfEngine& e, const wiki::Row& row); // wiki_entry.cpp
    void wiki_grid(VfEngine& e, const wiki::Row& row, const std::vector<std::string>& cells);
    void wiki_edit(VfEngine& e, const wiki::Row& row);
    void wiki_section(VfEngine& e, const wiki::Section& s);
    bool wiki_chip(VfEngine& e, const wiki::Row& row, const std::string& note = {});
    void wiki_add(VfEngine& e);
    void wiki_action(VfEngine& e, Action a);
    void wiki_pictures_begin(); // wiki_pictures.cpp
    void wiki_pictures_end();
    bool wiki_may_draw();
    void wiki_picture(VfEngine& e, const wiki::Row& row, f32 x, f32 y, f32 size);
    i32 wiki_picture_slot(VfEngine& e, const wiki::Row& row, u32 depth);
    i32 wiki_load_picture(const std::string& png); // place in the atlas; -1: none, -2: later
    i32 wiki_model_picture(VfEngine& e, const std::string& file);
    i32 wiki_block_picture(VfEngine& e, const std::string& pack, std::string_view id);
    void wiki_forget_pictures();
    bool wiki_draw_model(VfEngine& e, model::Model& m, const std::string& folder, const std::string& png);
    bool wiki_pick(VfEngine& e, const char* label, std::string_view section, std::string* key);

    // F3 command search and the command form (command_search.cpp, E2.4).
    void command_search(VfEngine& e);
    // `field` = `value` fills in one parameter.
    void open_command_form(VfEngine& e, std::string_view name, std::string_view field = {},
                           std::string_view value = {});
    void command_form(VfEngine& e);
    void push_recent(std::string id);
    void run_form(VfEngine& e);
    std::string form_params(std::string* error) const;
    void viewport_hover(VfEngine& e, const platform::WindowEvents& ev);
    void outliner(VfEngine& e);
    void part_rows(VfEngine& e, u32 doc, u32 parent, int depth);
    void properties(VfEngine& e);
    void modifiers_panel(VfEngine& e, u32 doc, u32 part); // modifiers.cpp (E3.1)
    bool modifier_param(const model::Model& m, const model::Part& part, const model::ParamDesc& d,
                        model::ParamValue* v);
    void palette(VfEngine& e);
    void sounds_panel(VfEngine& e); // sounds.cpp (ADR-077)
    void history(VfEngine& e);
    void settings_window(VfEngine& e);
    void interface_settings();
    void about_window();
    void notifications();
    void unsaved_modal(VfEngine& e);
    void recovery_window(VfEngine& e); // copies left by a crash (E2.5)
    void files_settings(VfEngine& e);
    void dialog_results(VfEngine& e);

    // Tools of the viewport (tools.cpp, E2.2): each action is a command on the active part.
    void tools_panel(VfEngine& e);
    void sculpt_panel(f32 width);
    bool sculpt_pick(const VfEngine& e, f32 x, f32 y, IVec3* out) const;
    void sculpt_send(VfEngine& e, const std::vector<IVec3>& points);
    void sculpt_press(VfEngine& e, const platform::WindowEvents& ev, f32 x, f32 y);
    void sculpt_move(VfEngine& e, const platform::WindowEvents& ev, f32 x, f32 y);
    void tool_input(VfEngine& e, const platform::WindowEvents& ev, bool over_view);
    bool ruler_point(const VfEngine& e, f32 x, f32 y, render::Vec3* out) const;
    void tool_overlay(VfEngine& e);
    void add_menu(VfEngine& e);
    void last_op_panel(VfEngine& e);
    void finish_stroke(VfEngine& e);
    void stroke_to(VfEngine& e, IVec3 model_pos);
    bool pick_at(VfEngine& e, f32 view_x, f32 view_y, u32 only_part, ViewportHit* hit) const;
    bool brush_target(VfEngine& e, f32 view_x, f32 view_y, bool start, IVec3* model_pos);
    void select_click(VfEngine& e, f32 view_x, f32 view_y, const char* mode);
    void run_primitive(VfEngine& e, bool replace_last);
    void extrude(VfEngine& e);
    void paste(VfEngine& e);
    std::string tool_hint(const VfEngine& e) const;

    // Object mode and modal transforms (object.cpp, E2.3).
    bool object_input(VfEngine& e, const platform::WindowEvents& ev, bool over_view); // true: consumed
    void object_overlay(VfEngine& e);
    void object_panel(VfEngine& e);
    bool axis_gizmo(VfEngine& e, const platform::WindowEvents& ev, bool over_view); // true: clicked
    void begin_modal(VfEngine& e, u8 kind, const platform::WindowEvents& ev);
    void update_modal(VfEngine& e, const platform::WindowEvents& ev);
    void apply_modal(VfEngine& e, const platform::WindowEvents& ev);
    void end_modal(VfEngine& e, bool confirm);
    void set_mode(VfEngine& e, bool object);
    void select_part(VfEngine& e, u32 part, bool add);
    void hide_parts(VfEngine& e, int how); // 0 selected, 1 others, 2 show all
    void delete_parts(VfEngine& e);
    void join_parts(VfEngine& e);
    void apply_part_transform(VfEngine& e, const std::string& params);
    std::vector<u32> selected_parts(const VfEngine& e) const;

    void local_view(VfEngine& e); // only the selected parts, or all again
    void references_panel(VfEngine& e);

    // Pose mode (pose.cpp, E4.1).
    std::vector<u32> selected_bones(const VfEngine& e) const;
    u32 active_bone(const VfEngine& e) const; // the last selected, 0: none
    void select_bone(VfEngine& e, u32 bone, bool add);
    void set_pose_mode(VfEngine& e, bool on);
    void end_pose_drag(VfEngine& e);
    void insert_keys(VfEngine& e, u32 channels);
    void add_bone(VfEngine& e);
    void delete_bones(VfEngine& e);
    void reset_pose(VfEngine& e);
    void mirror_pose(VfEngine& e);
    void check_model(VfEngine& e);

    // The stand of block families (stand.cpp, E6a): used while it is the shown model.
    void stand_tools(VfEngine& e, f32 width);
    void stand_properties(VfEngine& e);
    void stand_input(VfEngine& e, const platform::WindowEvents& ev, bool over_view);
    void stand_overlay(VfEngine& e);
    void stand_action(VfEngine& e, Action a);
    void stand_check(VfEngine& e);
    std::string stand_hint(const VfEngine& e) const;
    const blocks::BlockType* stand_block(const VfEngine& e, const blocks::LoadedFamily** family) const;
    std::string stand_block_name(const VfEngine& e) const; // with the chosen state
    void blocks_menu(VfEngine& e);
    void save_family(VfEngine& e, const std::string& name);
    void save_stand(VfEngine& e, bool save_as);
    // Box models with textures (boxes.cpp, E6b): used while one is the shown model.
    blocks::BoxElement* box_selected(VfEngine& e);
    void box_tools(VfEngine& e);
    void box_list(VfEngine& e);
    void box_properties(VfEngine& e);
    void box_textures(VfEngine& e);
    void box_input(VfEngine& e, const platform::WindowEvents& ev, bool over_view);
    void box_overlay(VfEngine& e);
    void box_action(VfEngine& e, Action a);
    void box_set(VfEngine& e, const std::string& fields, bool more); // of the selected box
    void box_paint(VfEngine& e, const std::string& slot, i32 x, i32 y, bool start, bool joined);
    bool box_pick_color(VfEngine& e, const std::string& slot, i32 x, i32 y);
    std::string box_hint(const VfEngine& e) const;
    void save_box(VfEngine& e, bool save_as);
    void library(VfEngine& e); // library.cpp
    void library_scan(VfEngine& e, bool redraw);
    struct UnsavedBlocks {
        std::string name;
        bool has_path;
        const char* command;
        std::string params;
    };
    std::vector<UnsavedBlocks> unsaved_blocks(const VfEngine& e) const;
    void begin_pose_modal(VfEngine& e, u8 kind, const platform::WindowEvents& ev);
    void update_pose_modal(VfEngine& e, const platform::WindowEvents& ev, f32 number);
    void end_pose_modal(VfEngine& e, u8 kind, bool confirm);
    void cursor_input(VfEngine& e, const platform::WindowEvents& ev, bool over_view);
    void pose_input(VfEngine& e, const platform::WindowEvents& ev, bool over_view);
    void pose_overlay(VfEngine& e);
    void bone_rows(VfEngine& e, const model::Rig& rig, u32 parent, u32 depth);
    void pose_panel(VfEngine& e);

    // Timeline (timeline.cpp, E4.2).
    void timeline(VfEngine& e);
    void timeline_bar(VfEngine& e);
    void key_menu(VfEngine& e, const model::Clip& c);
    void event_menu(VfEngine& e, const model::Clip& c);
    void send_events(VfEngine& e, const model::Clip& c, const std::vector<model::ClipEvent>& events);
    void show_frame(VfEngine& e, f32 frame);
    void toggle_play(VfEngine& e);
    void jump_key(VfEngine& e, i32 direction);
    bool delete_keys(VfEngine& e); // the selected ones; false: none

    void new_model(VfEngine& e);
    void open_dialog(bool import_vox);
    void save(VfEngine& e, u32 doc, bool save_as, bool incremental = false);
    void export_dialog(VfEngine& e);
    void close_model(VfEngine& e, u32 doc);
    void undo(VfEngine& e, bool redo, u64 steps = 1);
    void register_settings();
    void apply_language();

    ui::Ui m_ui;
    platform::Window* m_window = nullptr;
    u32 m_dock_id = 0;
    bool m_reset_layout = false;
    int m_focus_properties = 0; // frames left to focus the Properties tab after a layout reset

    // Panels shown (View menu; kept in the settings).
    bool m_show_outliner = true, m_show_properties = true, m_show_palette = true, m_show_history = true;
    bool m_show_settings = false, m_show_about = false, m_show_demo = false;

    u32 m_color = 1; // current palette colour (tools, E2.2)
    ViewportHit m_hover;

    // Tools (E2.2). Brush tools write with model.brush in one history group per stroke.
    enum class Tool : u8 {
        Pencil,
        Eraser,
        Paint,
        Fill,
        Eyedropper,
        Sculpt,
        SelectBox,
        SelectLasso,
        SelectWand,
        SelectFace,
        Ruler,
        Count
    };
    Tool m_tool = Tool::Pencil;
    bool m_show_tools = true;
    i32 m_brush_radius = 0; // cube half-size or sphere radius, voxels
    bool m_brush_sphere = false;
    bool m_symmetry[3] = {};       // mirror strokes across the model's x = 0 / y = 0 / z = 0 planes
    bool m_fill_layer = false;     // fill in the clicked layer only
    bool m_wand_same_color = true; // wand: only the clicked colour

    bool m_stroke = false; // a brush stroke is under way (the history group is open)
    u32 m_stroke_doc = 0;  // model and part the stroke writes to
    u32 m_stroke_part = 0;
    IVec3 m_stroke_last{}; // last stroke point (model coordinates)
    i32 m_stroke_axis = 1; // pencil: the stroke stays in this layer across the start face
    i32 m_stroke_layer = 0;
    // Sculpt tool (sculpt.cpp, E3.2): settings, then the stroke under way (with m_stroke).
    u8 m_sculpt_brush = 0; // model::SculptBrush
    i32 m_sculpt_radius = 6;
    f32 m_sculpt_strength = 1.0f;
    bool m_sculpt_color = false; // added voxels take the current colour, not the surface's
    bool m_sculpting = false;
    u8 m_sculpting_brush = 0;      // of this stroke: Shift makes it Smooth
    voxel::Volume m_sculpt_before; // the part when the stroke began: picking and normals
    IVec3 m_sculpt_offset{};       // of the part
    IVec3 m_sculpt_target{};       // grab: where the start point goes
    bool m_sculpt_shift = false, m_sculpt_invert = false;
    f32 m_sculpt_pressure = 1.0f;
    u32 m_sculpt_dab = 0;
    bool m_tool_drag = false; // a select tool drag (box or lasso) is under way
    f32 m_drag_x0 = 0, m_drag_y0 = 0, m_drag_x1 = 0, m_drag_y1 = 0; // view pixels
    std::vector<f32> m_lasso;                                       // x, y pairs, view pixels
    IVec3 m_face_normal{}; // normal of the last face selection (Alt+E extrudes along it)

    // Object mode (Tab): parts are picked and transformed whole; Edit mode: voxels and the tools.
    bool m_object_mode = false;
    std::vector<u32> m_part_sel; // Object mode: selected parts of m_part_sel_doc (editor state)
    u32 m_part_sel_doc = 0;
    // Modal transform G / R / S (Blender): the mouse drives it, X/Y/Z constrain the axis, digits
    // type the value, LMB or Enter confirm, RMB or Esc cancel. Moves run inside a history group.
    enum ModalKind : u8 { kModalNone, kModalMove, kModalRotate, kModalScale };
    u8 m_modal = kModalNone;
    bool m_modal_edit = false; // moving the voxel selection (Edit mode) instead of parts
    i32 m_modal_axis = -1;     // -1: free (move in the view plane; rotate around the view axis)
    std::string m_modal_number;
    f32 m_modal_x0 = 0, m_modal_y0 = 0; // view pixels where it started
    render::Vec3 m_modal_pivot{};       // model coordinates
    IVec3 m_modal_applied{};            // move: delta already applied
    usize m_modal_history = 0;          // history position before it started
    u32 m_modal_doc = 0;
    f32 m_modal_degrees = 0, m_modal_scale = 1;         // current value of R / S
    std::vector<std::pair<u32, IVec3>> m_modal_offsets; // move: parts and their offsets at the start
    // The same transforms on bones: what they started from, and the text shown at the mouse.
    struct PoseStart {
        model::BonePose pose;
        model::Affine parent; // posed matrix of the parent bone
    };
    bool m_modal_pose = false;
    std::vector<PoseStart> m_pose_start;
    std::string m_modal_sent, m_modal_text;
    // Pose mode.
    bool m_pose_mode = false;
    std::vector<u32> m_bone_sel; // of m_bone_sel_doc; the last one is active
    u32 m_bone_sel_doc = 0;
    bool m_auto_key = false;
    u32 m_pose_group = 0;                     // model whose history group a drag in the panel holds open
    model::Vec3 m_bone_head{}, m_bone_tail{}; // being dragged in the panel
    bool m_bone_head_drag = false, m_bone_tail_drag = false;
    // Timeline: view, selection, the drag under way.
    bool m_show_timeline = true;
    bool m_tl_curves = false, m_tl_hovered = false;
    i32 m_tl_channel = 1;                               // model::Channel of the graph
    u32 m_tl_doc = 0, m_tl_clip = 0;                    // the clip the view below was set up for
    f32 m_tl_start = 0, m_tl_zoom = 0, m_tl_scroll = 0; // first frame, pixels per frame, pixels
    f32 m_tl_low = 0, m_tl_high = 1;                    // values of the graph
    std::vector<TimelineKey> m_keys_sel;
    TimelineDrag m_tl_drag = TimelineDrag::None;
    f32 m_tl_x = 0, m_tl_y = 0; // where it started
    TimelineKey m_tl_grab{};    // Value: the dragged key, its component and handle (-1, 0, 1)
    model::Key m_tl_key;        // and its new state
    i32 m_tl_component = 0, m_tl_handle = 0;
    usize m_tl_event = 0;
    char m_event_name[64] = {};
    model::Reference m_ref_edit; // the picture whose value is being dragged in the panel
    bool m_ref_dragging = false;
    // Ruler (view pixels are not kept: the points stay in the model).
    bool m_ruler = false, m_ruler_drag = false;
    render::Vec3 m_ruler_a{}, m_ruler_b{};
    IBox m_modal_box{}; // R / S preview: the box being transformed
    i32 m_xf_axis = 1;  // Object panel: exact transform of the active part
    f32 m_xf_degrees = 90, m_xf_scale = 2;

    // Stand: tool (place, erase, pick, use), the chosen block and the properties set by hand.
    struct StandIssue {
        bool error = false, has_pos = false;
        IVec3 pos{};
        std::string text;
    };
    u8 m_stand_tool = 0;
    std::string m_stand_block; // "oak:oak_fence"
    std::map<std::string, std::string> m_stand_state;
    bool m_stand_raw = false, m_stand_labels = true;
    bool m_stand_hit = false, m_stand_marked = false;
    IVec3 m_stand_target{}, m_stand_mark{};
    std::vector<StandIssue> m_stand_issues;
    std::string m_stand_color_key; // material whose colour is being dragged
    f32 m_stand_rgb[3] = {};
    std::string m_dialog_family;
    std::string m_stand_model; // the model file that Place puts down instead of a block

    BoxUi m_box;
    LibraryUi m_library;
    char m_sound_filter[64] = {};
    bool m_show_library = false;
    bool m_show_sounds = false;
    PlanUi m_plan;
    BoardUi m_board;
    StagesUi m_stages;
    WikiUi m_wiki;

    // Shift+A primitive and its "last operation" panel: changing a value redoes the primitive.
    struct LastPrimitive {
        bool valid = false;
        u32 doc = 0, part = 0;
        u64 seq = 0; // history step it made
        i32 shape = 0, axis = 1, mode = 0, hollow = 0;
        bool flip = false;
        IVec3 min{}, max{}; // part coordinates
        u32 color = 1;
    };
    LastPrimitive m_last_prim;
    bool m_last_op_dirty = false;
    bool m_open_add_menu = false;
    bool m_last_op_open = true;
    bool m_drag_view = false; // a mouse drag that began in the viewport keeps going to it

    u32 m_rename_part = 0; // part being renamed in the outliner (0: none)
    char m_rename_buf[128] = {};
    u32 m_shown_doc = 0;  // the tab the outliner showed last frame
    u32 m_edit_color = 0; // palette entry in the colour editor popup
    f32 m_edit_rgb[3] = {};
    f32 m_edit_alpha = 1, m_edit_roughness = 0.8f, m_edit_emission = 0;
    IVec3 m_offset_edit{}; // properties: the offset being dragged
    u32 m_offset_part = 0;
    bool m_offset_dragging = false;
    bool m_mod_drag = false; // properties: the modifier parameter being dragged
    u32 m_mod_doc = 0, m_mod_part = 0, m_mod_id = 0;
    usize m_mod_param = 0;
    model::ParamValue m_mod_value;

    // Keys (E2.4): the keymap, its file and the key being rebound in Settings > Keys.
    // Autosave and crash recovery (E2.5, autosave.h).
    Autosave m_autosave;
    int m_autosave_min = 2; // minutes between copies, 0: off (kept in the settings)
    std::vector<RecoveryItem> m_recovery;
    bool m_open_recovery = false;

    Keymap m_keymap;
    std::string m_keymap_path;
    Action m_capture_action = Action::None;
    u32 m_capture_slot = 0;
    char m_keys_filter[64] = {};
    std::string m_hint_buf;
    bool m_cmd_tooltips = true; // tooltips name the command an item runs (Blender's Python tooltips)
    const platform::WindowEvents* m_frame_ev = nullptr; // input of the current frame (inside frame())

    // Shift+R: what the last discrete action did. Brush strokes and selection clicks do not count.
    struct RepeatOp {
        enum Kind : u8 { None, Command, MoveParts, DuplicateMove };
        Kind kind = None;
        std::string name, params; // Command
        IVec3 delta{};            // MoveParts, DuplicateMove
    };
    RepeatOp m_repeat;
    u32 m_repeat_depth = 0;        // inside repeat_last: do not record
    bool m_force_repeat = false;   // the next successful run() is repeatable whatever it is (F3)
    bool m_duplicate_move = false; // the current modal move follows Shift+D

    // F3: search over the actions of the current mode and every engine command.
    bool m_open_search = false;
    bool m_search_focus = false;
    char m_search_buf[128] = {};
    i32 m_search_sel = 0;
    std::vector<std::string> m_recent; // "a:<action id>" / "c:<command>", newest first, at most 8
    // The command form: fields built from the command's JSON Schema.
    struct FormField {
        enum Type : u8 { Int, Number, Bool, Enum, String, Auto, IntVec, NumVec, Json };
        std::string name, description;
        Type type = Auto;
        bool required = false, use = false;
        bool has_min = false, has_max = false;
        f64 min = 0, max = 0;
        i64 i = 0;
        f64 f = 0;
        bool b = false;
        i32 choice = 0;
        i32 count = 0; // vectors: 2..4 components
        i32 iv[4] = {};
        f32 fv[4] = {};
        std::vector<std::string> options;
        std::vector<char> text; // String, Auto, Json (NUL-terminated, fixed capacity)
    };
    struct CommandForm {
        bool open = false;
        bool focus = false;
        std::string name, doc, kind;
        bool raw = false; // no usable "properties": the params are edited as JSON text
        std::vector<FormField> fields;
        std::vector<char> raw_text;
        std::string result;
        bool result_error = false;
    };
    CommandForm m_form;

    Pending m_pending = Pending::None;
    u32 m_pending_doc = 0;
    bool m_open_unsaved = false;
    bool m_close_after_save = false; // Save As of a closing model: close it when saved
    u32 m_dialog_doc = 0;            // the model a save or export dialog is for
    bool m_quit = false;
    bool m_in_frame = false;

    struct Notification {
        std::string text;
        bool error = false;
        u64 until_ns = 0;
    };
    static constexpr usize kMaxNotifications = 6;
    std::vector<Notification> m_notes;

    // Window titles with stable ids (translated part + "###id"), rebuilt when the language changes.
    std::string m_title_tools;
    std::string m_title_outliner, m_title_properties, m_title_palette, m_title_history, m_title_settings,
        m_title_about;
    std::string m_title_form, m_title_timeline;
    std::string m_language_setting = "ru";
    f32 m_scale_setting = 1.0f;
    std::string m_theme_setting = "dark";
};

} // namespace vf::editor
