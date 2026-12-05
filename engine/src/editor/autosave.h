#pragma once

#include "core/types.h"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace vf::jobs {
class Pool;
}
namespace vf::model {
class Session;
}

// Autosave and crash recovery of the model editor (E2.5, chapter 11 "Файлы, история, настройки",
// ADR-039). Every `interval` minutes the editor writes a copy of each model changed since its last
// copy into <dir> (%APPDATA%/VoxForge/autosave/):
//   <pid>_<doc>.vfmodel.toml + .vfmodel.bin   the copy (the normal model format)
//   session_<pid>.toml                        manifest: which copy belongs to which model
// A model that is saved (by anyone: the window, an agent) or closed loses its copy; a clean exit
// removes the session's files. Files of a session whose process is gone are what a crash left:
// find_recoverable lists them, model.recover opens one in place of the original.
//
// The copy is serialized on the main thread (bounded by the model: ~10 ms for 256^3, see
// model.save_256) and written by one background job of the engine pool; at most one write is in
// flight, deletes wait for it. Not used without a window. Independent of ImGui: native tests.
namespace vf::editor {

struct RecoveryItem {
    u32 pid = 0;      // the session that left it
    std::string file; // the copy (.vfmodel.toml)
    std::string path; // the original model file; empty if it was never saved
    std::string name; // model name
    std::string time; // when the copy was made, local time (for people)
};

class Autosave {
  public:
    Autosave();
    ~Autosave();
    Autosave(const Autosave&) = delete;
    Autosave& operator=(const Autosave&) = delete;

    // dir: folder for the copies (created); pid: this session; pool: background writes (nullptr:
    // write inline).
    void init(std::string dir, u32 pid, jobs::Pool* pool);
    const std::string& dir() const { return m_dir; }
    void set_interval_minutes(u32 minutes) { m_interval_min = minutes; } // 0: off
    u32 interval_minutes() const { return m_interval_min; }

    // Main thread, every frame: drops copies of models that were saved or closed; when the
    // interval has passed, writes copies of the changed ones.
    void update(const model::Session& s, u64 now_ns);
    // Writes copies of all changed models now (whatever the interval).
    void save_now(const model::Session& s);
    // Clean exit: waits for the write in flight and removes this session's files.
    void shutdown();

    // Copies left by sessions whose process is gone (a crash or a killed process), oldest first.
    std::vector<RecoveryItem> find_recoverable() const;
    // Removes one copy of a crashed session (recovered or discarded); the manifest goes with its last copy.
    void discard(const RecoveryItem& item) const;

    u64 copies_written() const { return m_written; }
    const std::string& last_error() const { return m_error; }
    usize tracked() const { return m_entries.size(); } // models that have a copy now

  private:
    struct Entry {
        u32 doc = 0;
        u64 key = 0; // history state the copy was made from
        std::string file, path, name, time;
    };
    struct Job; // the write in flight

    void reconcile(const model::Session& s);
    void write_changed(const model::Session& s);
    void finish(); // waits for the write in flight
    std::string manifest() const;
    std::string manifest_path() const;
    void remove_entry_files(const Entry& en);

    std::string m_dir;
    u32 m_pid = 0;
    std::string m_session; // "<pid>_<start>": names of this session's files
    jobs::Pool* m_pool = nullptr;
    u32 m_interval_min = 2;
    u64 m_last_ns = 0;
    std::vector<Entry> m_entries;
    std::unique_ptr<Job> m_job;
    u64 m_job_handle = 0;
    u64 m_written = 0;
    std::string m_error;
};

} // namespace vf::editor
