#pragma once

#include "core/types.h"

#include <span>
#include <string>
#include <string_view>

// Programs started by the engine (the launcher). A program is watched together with everything it
// starts: `cargo` that starts the game is one thing.
namespace vf::platform {

struct Process;

// command[0] is searched like in a console (PATH, .exe). No console window appears; what the program
// writes goes to `log_path` (replaced). It goes on when the engine ends.
Process* process_start(std::span<const std::string> command, std::string_view cwd, std::string_view log_path,
                       std::string* error);
bool process_ended(Process* p, i32* exit_code);
u32 process_ask_to_close(Process* p); // its windows, like the close button does; how many there were
void process_end_all(Process* p);     // at once, with all it started
void process_release(Process* p);     // stops watching

// Shows a file or folder with the program the system has for it.
bool open_with_system(std::string_view path, std::string* error);

// The last `max_bytes` of a file others may be writing. `cut`: it is longer.
bool file_read_tail(std::string_view path, usize max_bytes, std::string* out, bool* cut);

} // namespace vf::platform
