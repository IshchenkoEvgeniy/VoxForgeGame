#include "app/game_module.h"

#include "api/engine_api.h"
#include "app/engine.h"
#include "core/log.h"
#include "core/profiler.h"

#include <cstddef>

namespace vf {
namespace {

constexpr u64 kPollIntervalNs = 250'000'000ull;
constexpr u64 kSettleNs = 300'000'000ull; // file must stay unchanged this long before reloading

std::string_view to_view(VfStr s) {
    return s.ptr ? std::string_view(s.ptr, s.len) : std::string_view();
}

} // namespace

bool GameModule::load(VfEngine& engine, std::string_view path, std::string* error) {
    m_source_path = platform::path_absolute(path);
    if (!platform::file_exists(m_source_path)) {
        *error = "game module not found: " + m_source_path;
        return false;
    }
    m_copy_dir = platform::temp_dir() + "voxforge-hot\\" + std::to_string(platform::process_id()) + "\\";
    if (!platform::dir_create_all(m_copy_dir)) {
        *error = "cannot create " + m_copy_dir + ": " + platform::last_error_message();
        return false;
    }
    platform::file_write_time(m_source_path, &m_source_time);

    Loaded module;
    if (!open_copy(&module, error)) {
        return false;
    }
    if (!call_init(engine, module, false, error)) {
        engine.jobs.wait_idle(); // jobs spawned by init run code of this dll
        close(module);
        return false;
    }
    m_current = module;
    VF_INFO("game", "loaded game '{}' {} from {}", m_name, to_view(m_current.api->version), m_source_path);
    return true;
}

void GameModule::unload(VfEngine& engine) {
    if (!m_current.api) {
        return;
    }
    if (m_current.api->shutdown) {
        m_current.api->shutdown(&engine);
    }
    engine.systems.remove_owner(kOwnerGame, engine.world);
    engine.commands.remove_owner(kOwnerGame);
    engine.jobs.wait_idle(); // background jobs of the game run code of this dll
    close(m_current);
    m_current = {};
    platform::dir_remove_empty(m_copy_dir);
}

std::string GameModule::version() const {
    return m_current.api ? std::string(to_view(m_current.api->version)) : std::string();
}

bool GameModule::open_copy(Loaded* out, std::string* error) {
    const std::string stem = platform::path_filename_stem(m_source_path);
    out->copy_path = m_copy_dir + stem + "." + std::to_string(++m_copy_counter) + ".dll";
    if (!platform::file_copy(m_source_path, out->copy_path, error)) {
        *error = "cannot copy game module: " + *error;
        return false;
    }
    out->lib = platform::dynlib_open(out->copy_path, error);
    if (!out->lib) {
        *error = "cannot load " + out->copy_path + ": " + *error;
        platform::file_delete(out->copy_path);
        return false;
    }
    auto entry = reinterpret_cast<VfGameEntryFn>(platform::dynlib_symbol(out->lib, VF_GAME_ENTRY_SYMBOL));
    if (!entry) {
        *error = "game module does not export '" VF_GAME_ENTRY_SYMBOL "' (did you use vf::export_game!?)";
        close(*out);
        return false;
    }
    const VfGameApi* api = entry(VF_ABI_MAJOR, VF_ABI_MINOR);
    if (!api) {
        *error = "game module rejected engine ABI " + std::to_string(VF_ABI_MAJOR) + "." +
                 std::to_string(VF_ABI_MINOR) + " (rebuild the game against this engine)";
        close(*out);
        return false;
    }
    if (api->struct_size < offsetof(VfGameApi, shutdown) + sizeof(api->shutdown) ||
        api->abi_major != VF_ABI_MAJOR || api->abi_minor > VF_ABI_MINOR || !api->init) {
        *error = "game module ABI " + std::to_string(api->abi_major) + "." + std::to_string(api->abi_minor) +
                 " is incompatible with engine ABI " + std::to_string(VF_ABI_MAJOR) + "." +
                 std::to_string(VF_ABI_MINOR);
        close(*out);
        return false;
    }
    out->api = api;
    m_name = std::string(to_view(api->name));
    return true;
}

bool GameModule::call_init(VfEngine& engine, Loaded& module, bool is_reload, std::string* error) {
    VF_PROFILE_SCOPE("game init");
    api::set_last_error("");
    engine.registration_open = true;
    engine.input.begin_registration();
    engine.content.begin_registration();
    const VfResult r = module.api->init(&engine, api::engine_api(), is_reload);
    engine.registration_open = false;
    engine.input.end_registration();
    engine.content.end_registration();
    if (r != VF_OK) {
        engine.systems.remove_owner(kOwnerGame, engine.world);
        engine.commands.remove_owner(kOwnerGame);
        const std::string detail = api::last_error_copy();
        *error = "game '" + m_name + "' init failed with " + api::result_name(r) +
                 (detail.empty() ? "" : ": " + detail);
        return false;
    }
    return true;
}

void GameModule::close(Loaded& module) {
    if (module.lib) {
        platform::dynlib_close(module.lib);
    }
    if (!module.copy_path.empty()) {
        platform::file_delete(module.copy_path);
    }
    module = {};
}

bool GameModule::reload(VfEngine& engine, std::string* error) {
    VF_PROFILE_SCOPE("game hot reload");
    const u64 t0 = platform::now_ns();

    // Load and validate the new copy first: a broken build leaves the running game untouched.
    Loaded next;
    if (!open_copy(&next, error)) {
        return false;
    }
    if (m_current.api) {
        if (m_current.api->before_reload) {
            m_current.api->before_reload(&engine);
        }
        engine.systems.remove_owner(kOwnerGame, engine.world);
        engine.commands.remove_owner(kOwnerGame);
        engine.jobs.wait_idle(); // background jobs of the game run code of this dll
        close(m_current);
    }
    if (!call_init(engine, next, true, error)) {
        engine.jobs.wait_idle();
        close(next);
        m_current = {};
        return false;
    }
    m_current = next;
    ++m_reload_count;
    if (std::string why; !load_content_tables(engine, &why)) { // the shape of a row may have changed
        VF_ERROR("content", "{}", why);
    }
    if (std::string why; !engine.args.editor && !load_game_ui(engine, &why)) { // its resources may have moved
        VF_ERROR("ui", "{}", why);
    }
    VF_INFO("game", "game '{}' reloaded (#{}, {:.1f} ms)", m_name, m_reload_count,
            static_cast<double>(platform::now_ns() - t0) / 1e6);
    return true;
}

void GameModule::poll_hot_reload(VfEngine& engine) {
    if (m_source_path.empty()) {
        return;
    }
    const u64 now = platform::now_ns();
    if (now - m_last_poll_ns < kPollIntervalNs) {
        return;
    }
    m_last_poll_ns = now;

    u64 t = 0;
    if (!platform::file_write_time(m_source_path, &t) || t == m_source_time) {
        m_change_seen_ns = 0;
        return;
    }
    if (m_change_seen_ns == 0) {
        m_change_seen_ns = now;
        return;
    }
    if (now - m_change_seen_ns < kSettleNs || !platform::file_is_readable_exclusive(m_source_path)) {
        return;
    }
    m_source_time = t;
    m_change_seen_ns = 0;
    VF_INFO("game", "change detected in {}, reloading", m_source_path);
    std::string error;
    if (!reload(engine, &error)) {
        VF_ERROR("game", "hot reload failed: {}", error);
    }
}

} // namespace vf
