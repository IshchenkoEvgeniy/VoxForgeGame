#pragma once

#include "core/types.h"

#include <string>
#include <string_view>
#include <vector>

// OS abstraction (ADR-011: Windows only, but every OS call lives here so a port stays possible).
// All strings are UTF-8.
namespace vf::platform {

// ---- time ----
u64 now_ns();      // monotonic
u64 random_seed(); // another one with every call; short enough to write down
void sleep_ns(u64 ns);

// ---- process ----
std::vector<std::string> command_line_args(); // argv[0] excluded
u32 process_id();
bool process_alive(u32 pid);   // a process with this id is running (ids can be reused: a hint, not a proof)
u64 boot_time();               // when the computer started: seconds since 1970, give or take a few
std::string local_time_text(); // "2026-12-05 14:03", local time: for people (file lists), never for logic
void install_interrupt_handler(); // Ctrl+C / console close -> interrupt_requested()
bool interrupt_requested();

// ---- dynamic libraries ----
struct DynLib;
DynLib* dynlib_open(std::string_view path, std::string* error);
void* dynlib_symbol(DynLib* lib, const char* name);
void dynlib_close(DynLib* lib);

// ---- files ----
bool file_exists(std::string_view path);
bool file_write_time(std::string_view path, u64* out_time); // opaque monotonic-ish timestamp
bool file_copy(std::string_view from, std::string_view to, std::string* error);
bool file_delete(std::string_view path);
bool file_is_readable_exclusive(std::string_view path); // false while a writer (linker) holds it
bool dir_create_all(std::string_view path);
bool dir_remove_empty(std::string_view path);            // removes the directory only if it is empty
std::vector<std::string> dir_list(std::string_view dir); // names of the files in a folder (no subfolders)
std::vector<std::string> dir_list_folders(std::string_view dir);
bool dir_exists(std::string_view path);
bool dir_move(std::string_view from, std::string_view to);  // on the same drive; `to` must not exist
bool file_link(std::string_view from, std::string_view to); // a second name; false: copy it instead
// Whole-file read; fails on files larger than `max_bytes`.
bool file_read_all(std::string_view path, std::string* out, usize max_bytes, std::string* error);
// Writes `data` to `path` atomically: a temporary file next to it, then a replace. A crash leaves
// either the old or the new file, never a torn one. Creates missing parent directories.
bool file_write_atomic(std::string_view path, std::string_view data, std::string* error);
std::string program_dir(); // where the program itself lies, without trailing separator
bool set_work_dir(std::string_view path);
void message_box(const std::string& title, const std::string& text); // waits until it is closed
bool ask_box(const std::string& title, const std::string& question); // yes or no; no is the default
void show_in_folder(std::string_view path);                          // a file in the file manager
std::string path_parent(std::string_view path);                      // without trailing separator; "" if none
std::string temp_dir();                                              // with trailing separator
// Per-user settings folder %APPDATA%/VoxForge/ (created; with trailing separator; the working
// folder if there is no APPDATA).
std::string user_config_dir();
std::string path_absolute(std::string_view path);
std::string path_filename_stem(std::string_view path);

std::string last_error_message();

} // namespace vf::platform
