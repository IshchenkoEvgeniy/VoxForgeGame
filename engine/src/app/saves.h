#pragma once

#include "vf/vf_api.h"

#include "core/types.h"

#include <string>
#include <string_view>
#include <vector>

struct VfEngine;

// The worlds of the player: folders with a save (app/voxels.h) and what a menu shows of it
// (docs/architecture/08-persistence-content.md, "Миры игрока"; ADR-101):
//   <saves>/world_3/             the save itself: world.toml, regions/, state.*.vfs
//   <saves>/world_3/info.toml    title, kind and note of the game, dates, minutes of play
//   <saves>/world_3/picture.png  what was seen when it was saved
//   <saves>/world_3.backup/      the same world as it was when it was opened last
// The resource core:saves shows them to the screens and to the game. It is not part of the world.
namespace vf {

struct SaveInfo {
    std::string id; // name of the folder
    std::string title, kind, note;
    std::string created, saved; // local time, "2026-12-26 16:40"
    u64 minutes = 0;            // of play
    bool playable = false;      // there is a readable world.toml
    bool backup = false;
    bool picture = false;
};

struct SavesRuntime {
    std::string dir;     // "" until it is needed
    std::string opened;  // id of the world that is played; "": none of them
    std::string kind;    // only these are shown; "": all
    std::string error;   // of the last command, for the player
    std::string picture; // PNG on its way into the save that is being written
    VfResourceId resource = 0;
};

void register_saves(VfEngine& e);
const std::string& saves_dir(VfEngine& e);
std::vector<SaveInfo> list_saves(VfEngine& e, std::string_view kind); // the last played first
void show_saves(VfEngine& e);                                         // reads the folder into core:saves

// The world as it is now becomes a new one of the list and is written in the background.
[[nodiscard]] VfResult new_save(VfEngine& e, std::string_view title, std::string_view kind,
                                std::string_view note, std::string* id, std::string* error);
// Opens a world. It is copied to its backup first; a failure leaves the running world and the backup.
[[nodiscard]] VfResult open_save(VfEngine& e, std::string_view id, std::string* error);
[[nodiscard]] VfResult rename_save(VfEngine& e, std::string_view id, std::string_view title,
                                   std::string* error);
// For good, together with the backup. Not the one that is played.
[[nodiscard]] VfResult delete_save(VfEngine& e, std::string_view id, std::string* error);
// The world and its backup change places. Not the one that is played.
[[nodiscard]] VfResult restore_save(VfEngine& e, std::string_view id, std::string* error);

// app/voxels.cpp calls these: another world is there; `dir` is about to be written; it was written.
void save_opened(VfEngine& e, std::string_view dir);
void save_begins(VfEngine& e, std::string_view dir);
void save_written(VfEngine& e, std::string_view dir, u64 tick);

} // namespace vf
