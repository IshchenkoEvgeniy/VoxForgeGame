#include "editor/autosave.h"

#include "vf/vf_api.h"

#include "core/log.h"
#include "jobs/pool.h"
#include "model/file.h"
#include "model/session.h"
#include "platform/platform.h"

#include <algorithm>
#include <format>
#include <toml++/toml.hpp>
#include <utility>

namespace vf::editor {
namespace {

constexpr u64 kNsPerMinute = 60ull * 1000000000ull;
constexpr usize kMaxManifestBytes = 1u << 20;
constexpr std::string_view kManifestPrefix = "session_";
constexpr std::string_view kManifestExt = ".toml";

// The history state a document is in: the last applied step (sequence numbers are unique). Equal
// keys mean the voxels and metadata are those of the last copy.
u64 doc_key(const model::Document& d) {
    const usize pos = d.history.position();
    return pos ? d.history.steps()[pos - 1].seq : 0;
}

std::string toml_string(std::string_view s) {
    std::string out = "\"";
    for (const char c : s) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (static_cast<unsigned char>(c) >= 0x20) {
            out += c;
        }
    }
    return out + "\"";
}

// Manifest lines: `file` relative to the autosave folder.
std::string manifest_text(u32 pid, const std::vector<RecoveryItem>& copies) {
    std::string s =
        "# VoxForge editor autosave (docs/architecture/11-voxel-editor.md). Removed on a clean exit;\n"
        "# left behind by a crash, the editor offers to recover these models.\n";
    s += "format = \"vfautosave\"\n";
    s += std::format("pid = {}\n", pid);
    for (const RecoveryItem& c : copies) {
        s += "\n[[copy]]\n";
        s += "file = " + toml_string(c.file) + "\n";
        s += "path = " + toml_string(c.path) + "\n";
        s += "name = " + toml_string(c.name) + "\n";
        s += "time = " + toml_string(c.time) + "\n";
    }
    return s;
}

// Reads a manifest; `file` of each copy stays relative. False if it is not one.
bool read_manifest(const std::string& path, u32* pid, std::vector<RecoveryItem>* copies) {
    std::string text, error;
    if (!platform::file_read_all(path, &text, kMaxManifestBytes, &error)) {
        return false;
    }
    toml::parse_result parsed = toml::parse(text, path);
    if (!parsed) {
        return false;
    }
    const toml::table& root = parsed.table();
    if (root["format"].value_or(std::string_view{}) != "vfautosave") {
        return false;
    }
    *pid = static_cast<u32>(root["pid"].value_or(i64{0}));
    copies->clear();
    if (const toml::array* arr = root["copy"].as_array()) {
        for (const toml::node& n : *arr) {
            const toml::table* t = n.as_table();
            if (!t) {
                continue;
            }
            RecoveryItem c;
            c.pid = *pid;
            c.file = std::string((*t)["file"].value_or(std::string_view{}));
            c.path = std::string((*t)["path"].value_or(std::string_view{}));
            c.name = std::string((*t)["name"].value_or(std::string_view{}));
            c.time = std::string((*t)["time"].value_or(std::string_view{}));
            // Only plain names inside the folder: a manifest never points elsewhere.
            if (model::is_model_path(c.file) && c.file.find_first_of("/\\:") == std::string::npos) {
                copies->push_back(std::move(c));
            }
        }
    }
    return true;
}

void delete_copy(const std::string& toml_path) {
    platform::file_delete(toml_path);
    platform::file_delete(model::bin_path_for(toml_path));
}

} // namespace

struct Autosave::Job {
    std::vector<std::pair<std::string, std::string>> files; // written in order: copies, then the manifest
    std::string error;
    static void run(void* user) {
        Job& j = *static_cast<Job*>(user);
        for (const auto& [path, data] : j.files) {
            std::string err;
            if (!platform::file_write_atomic(path, data, &err) && j.error.empty()) {
                j.error = err;
            }
        }
    }
};

Autosave::Autosave() = default;

Autosave::~Autosave() {
    finish(); // a crash would not get here; a normal exit calls shutdown() first
}

void Autosave::init(std::string dir, u32 pid, jobs::Pool* pool) {
    m_dir = std::move(dir);
    if (!m_dir.empty() && m_dir.back() != '/' && m_dir.back() != '\\') {
        m_dir += '/';
    }
    platform::dir_create_all(m_dir);
    m_pid = pid;
    m_pool = pool;
    // A session name that a later process with the same id does not reuse.
    m_session = std::format("{}_{:x}", pid, platform::now_ns());
}

std::string Autosave::manifest() const {
    std::vector<RecoveryItem> copies;
    copies.reserve(m_entries.size());
    for (const Entry& en : m_entries) {
        copies.push_back(RecoveryItem{m_pid, en.file, en.path, en.name, en.time});
    }
    return manifest_text(m_pid, copies);
}

std::string Autosave::manifest_path() const {
    return std::format("{}{}{}{}", m_dir, kManifestPrefix, m_session, kManifestExt);
}

void Autosave::finish() {
    if (!m_job) {
        return;
    }
    if (m_pool && m_job_handle) {
        m_pool->wait(m_job_handle);
    }
    if (!m_job->error.empty()) {
        m_error = m_job->error;
        VF_WARN("editor", "autosave: {}", m_error);
    }
    m_job.reset();
    m_job_handle = 0;
}

void Autosave::remove_entry_files(const Entry& en) {
    delete_copy(m_dir + en.file);
}

void Autosave::reconcile(const model::Session& s) {
    bool changed = false;
    for (usize i = 0; i < m_entries.size();) {
        Entry& en = m_entries[i];
        const model::Document* d = s.find(en.doc);
        if (!d || !d->dirty) { // closed, or saved by someone: the copy is not needed
            finish();
            remove_entry_files(en);
            m_entries.erase(m_entries.begin() + static_cast<std::ptrdiff_t>(i));
            changed = true;
            continue;
        }
        if (en.path != d->path || en.name != d->model.name) { // Save As elsewhere, rename
            en.path = d->path;
            en.name = d->model.name;
            changed = true;
        }
        ++i;
    }
    if (!changed) {
        return;
    }
    finish();
    if (m_entries.empty()) {
        platform::file_delete(manifest_path());
    } else if (!platform::file_write_atomic(manifest_path(), manifest(), &m_error)) {
        VF_WARN("editor", "autosave: {}", m_error);
    }
}

void Autosave::write_changed(const model::Session& s) {
    auto job = std::make_unique<Job>();
    const std::string time = platform::local_time_text();
    for (const auto& dp : s.documents()) {
        const model::Document& d = *dp;
        if (!d.dirty) {
            continue;
        }
        const u64 key = doc_key(d);
        Entry* en = nullptr;
        for (Entry& x : m_entries) {
            en = x.doc == d.id ? &x : en;
        }
        if (en && en->key == key) {
            continue; // the copy is current
        }
        if (!en) {
            m_entries.push_back(Entry{d.id, key, std::format("{}_{}{}", m_session, d.id, model::kModelExt)});
            en = &m_entries.back();
        }
        en->key = key;
        en->path = d.path;
        en->name = d.model.name;
        en->time = time;
        const std::string toml_path = m_dir + en->file;
        const std::string bin_path = model::bin_path_for(toml_path);
        const std::string bin_name = model::bin_path_for(en->file);
        job->files.emplace_back(toml_path, model::model_to_toml(d.model, d.active_part, bin_name));
        job->files.emplace_back(bin_path, model::model_to_bin(d.model));
        ++m_written;
    }
    if (job->files.empty()) {
        return;
    }
    job->files.emplace_back(manifest_path(), manifest());
    m_job = std::move(job);
    m_job_handle = m_pool ? m_pool->spawn(VF_PRIORITY_IDLE, &Job::run, m_job.get()) : 0;
    if (!m_pool) {
        Job::run(m_job.get());
    }
}

void Autosave::update(const model::Session& s, u64 now_ns) {
    if (m_dir.empty()) {
        return;
    }
    reconcile(s);
    if (m_interval_min == 0) {
        m_last_ns = now_ns;
        return;
    }
    if (m_last_ns == 0) {
        m_last_ns = now_ns; // the first copy comes one interval after the start
    }
    if (now_ns - m_last_ns < m_interval_min * kNsPerMinute) {
        return;
    }
    if (m_job && m_pool && !m_pool->done(m_job_handle)) {
        return; // the previous write is still going: try next frame
    }
    finish();
    m_last_ns = now_ns;
    write_changed(s);
}

void Autosave::save_now(const model::Session& s) {
    if (m_dir.empty()) {
        return;
    }
    reconcile(s);
    finish();
    write_changed(s);
}

void Autosave::shutdown() {
    finish();
    for (const Entry& en : m_entries) {
        remove_entry_files(en);
    }
    m_entries.clear();
    if (!m_dir.empty()) {
        platform::file_delete(manifest_path());
    }
}

std::vector<RecoveryItem> Autosave::find_recoverable() const {
    std::vector<RecoveryItem> items;
    if (m_dir.empty()) {
        return items;
    }
    const std::vector<std::string> names = platform::dir_list(m_dir);
    std::vector<std::string> sessions; // sessions that have a manifest
    for (const std::string& name : names) {
        if (!name.starts_with(kManifestPrefix) || !name.ends_with(kManifestExt)) {
            continue;
        }
        const std::string session =
            name.substr(kManifestPrefix.size(), name.size() - kManifestPrefix.size() - kManifestExt.size());
        sessions.push_back(session);
        if (session == m_session) {
            continue;
        }
        u32 pid = 0;
        std::vector<RecoveryItem> copies;
        if (!read_manifest(m_dir + name, &pid, &copies) || (pid != m_pid && platform::process_alive(pid))) {
            continue; // not a manifest, or another editor that is still running
        }
        usize found = 0;
        for (RecoveryItem& c : copies) {
            c.file = m_dir + c.file;
            if (platform::file_exists(c.file)) {
                items.push_back(std::move(c));
                ++found;
            }
        }
        if (found == 0) {
            platform::file_delete(m_dir + name); // nothing left to recover
        }
    }
    // Copies that no manifest lists ("<pid>_<start>_<doc>.vfmodel.toml" of a session without a
    // manifest, whose process is gone) cannot be recovered: remove them.
    for (const std::string& name : names) {
        if (!model::is_model_path(name)) {
            continue;
        }
        const std::string stem(name.substr(0, name.size() - model::kModelExt.size()));
        const usize cut = stem.rfind('_');
        const std::string session = cut == std::string::npos ? std::string() : stem.substr(0, cut);
        if (session.empty() || session == m_session ||
            std::find(sessions.begin(), sessions.end(), session) != sessions.end()) {
            continue;
        }
        u32 pid = 0;
        for (const char ch : session) {
            if (ch < '0' || ch > '9') {
                break;
            }
            pid = pid * 10 + static_cast<u32>(ch - '0');
        }
        if (pid == m_pid || !platform::process_alive(pid)) {
            delete_copy(m_dir + name);
        }
    }
    std::stable_sort(items.begin(), items.end(),
                     [](const RecoveryItem& a, const RecoveryItem& b) { return a.time < b.time; });
    return items;
}

void Autosave::discard(const RecoveryItem& item) const {
    delete_copy(item.file);
    // Rewrite the manifest that listed it; remove the manifest with its last copy.
    for (const std::string& name : platform::dir_list(m_dir)) {
        if (!name.starts_with(kManifestPrefix) || !name.ends_with(kManifestExt)) {
            continue;
        }
        u32 pid = 0;
        std::vector<RecoveryItem> copies;
        if (!read_manifest(m_dir + name, &pid, &copies) || pid != item.pid) {
            continue;
        }
        const usize before = copies.size();
        std::erase_if(copies, [&](const RecoveryItem& c) { return m_dir + c.file == item.file; });
        if (copies.size() == before) {
            continue;
        }
        std::string err;
        if (copies.empty()) {
            platform::file_delete(m_dir + name);
        } else if (!platform::file_write_atomic(m_dir + name, manifest_text(pid, copies), &err)) {
            VF_WARN("editor", "autosave: {}", err);
        }
    }
}

} // namespace vf::editor
