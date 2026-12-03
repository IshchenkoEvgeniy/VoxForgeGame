#pragma once

#include "vf/vf_api.h"

#include "core/types.h"
#include "platform/platform.h"

#include <string>
#include <string_view>

struct VfEngine;

namespace vf {

// Loads a game module (Rust cdylib) and hot-reloads it when the file changes
// (docs/architecture/02-cpp-rust-boundary.md, "Горячая перезагрузка").
// A COPY of the dll is loaded so cargo can overwrite the original while the game runs.
class GameModule {
  public:
    bool load(VfEngine& engine, std::string_view path, std::string* error);
    void unload(VfEngine& engine);

    // Call at a tick boundary. Checks the file at most every 250 ms; reloads once the new file is
    // complete (stable and no longer locked by the linker).
    void poll_hot_reload(VfEngine& engine);
    bool reload(VfEngine& engine, std::string* error);

    bool loaded() const { return m_current.api != nullptr; }
    const std::string& name() const { return m_name; }
    u32 reload_count() const { return m_reload_count; }
    std::string version() const;

  private:
    struct Loaded {
        platform::DynLib* lib = nullptr;
        const VfGameApi* api = nullptr;
        std::string copy_path;
    };

    bool open_copy(Loaded* out, std::string* error);
    bool call_init(VfEngine& engine, Loaded& module, bool is_reload, std::string* error);
    void close(Loaded& module);

    std::string m_source_path;
    std::string m_copy_dir;
    std::string m_name;
    Loaded m_current;
    u64 m_source_time = 0;
    u64 m_change_seen_ns = 0;
    u64 m_last_poll_ns = 0;
    u32 m_copy_counter = 0;
    u32 m_reload_count = 0;
};

} // namespace vf
