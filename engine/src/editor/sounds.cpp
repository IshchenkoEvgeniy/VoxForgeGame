// The Sounds panel (ADR-077): the sounds of the content packs to listen to, the volumes of the groups, what
// has played. Everything it does is an audio.* command.
#include "app/engine.h"
#include "editor/editor.h"

#include <algorithm>
#include <cstdio>
#include <format>
#include <imgui.h>

namespace vf::editor {
namespace {

constexpr const char* kGroups[] = {"Effects", "Ambient", "Music", "Interface"};
static_assert(std::size(kGroups) == std::size(audio::kGroupNames));

} // namespace

void Editor::sounds_panel(VfEngine& e) {
    const std::string title = std::format("{}###sounds", tr("Sounds"));
    ImGui::SetNextWindowSize({ImGui::GetFontSize() * 26, ImGui::GetFontSize() * 28}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(title.c_str(), &m_show_sounds)) {
        ImGui::End();
        return;
    }
    const SoundRuntime& r = e.sounds;
    std::string command, params = "{}"; // after the panel: a command may replace the list
    if (!r.out) {
        ImGui::TextDisabled("%s", tr("No sound card: nothing is heard"));
    }
    if (ImGui::Button(tr("Files again"))) {
        command = "resource.reload";
    }
    tip(tr("Reads the sounds of the packs again"), Action::None, "resource.reload");
    ImGui::SameLine();
    if (ImGui::Button(tr("Silence"))) {
        command = "audio.stop";
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##filter", tr("Search"), m_sound_filter, sizeof(m_sound_filter));

    if (ImGui::CollapsingHeader(tr("Volumes"))) {
        const auto slider = [&](const char* label, const char* key, f32 value) {
            ImGui::PushID(key);
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.6f);
            if (ImGui::SliderFloat(label, &value, 0, 1, "%.2f", ImGuiSliderFlags_AlwaysClamp)) {
                command = "audio.settings";
                params = std::format(R"({{"{}":{:.3f}}})", key, value);
            }
            ImGui::PopID();
        };
        slider(tr("Everything"), "master", r.master);
        for (usize i = 0; i < std::size(kGroups); ++i) {
            slider(tr(kGroups[i]), audio::kGroupNames[i], r.volumes[i]);
        }
    }

    if (r.defs.empty()) {
        ImGui::TextWrapped("%s", tr("No sounds: start the editor with --content <pack folder>"));
    }
    const f32 log_height = ImGui::GetTextLineHeightWithSpacing() * 7;
    if (ImGui::BeginChild("list", {0, -log_height})) {
        for (const auto& [name, d] : r.defs) {
            if (m_sound_filter[0] != '\0' && name.find(m_sound_filter) == std::string::npos) {
                continue;
            }
            ImGui::PushID(name.c_str());
            ImGui::BeginDisabled(d.loop);
            if (ImGui::ArrowButton("play", ImGuiDir_Right)) {
                command = "audio.play"; // without a place: at the ears
                params = std::format(R"({{"sound":"{}"}})", name);
            }
            ImGui::EndDisabled();
            if (d.loop && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                ImGui::SetTooltip("%s", tr("A loop: it plays while an entity has it in core:emitter"));
            }
            ImGui::SameLine();
            ImGui::TextUnformatted(name.c_str());
            ImGui::SameLine();
            std::string more = tr(kGroups[static_cast<usize>(d.group)]);
            char range[64];
            std::snprintf(range, sizeof(range), tr("up to %.0f m"), static_cast<double>(d.range));
            more += std::string(", ") + (d.range > 0 ? range : tr("everywhere"));
            more += d.files.size() > 1 ? std::format(", ×{}", d.files.size()) : "";
            more += d.loop ? std::string(", ") + tr("loop") : "";
            ImGui::TextDisabled("%s", more.c_str());
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    ImGui::SeparatorText(tr("Played"));
    if (ImGui::BeginChild("log")) {
        for (usize i = 0; i < std::min<usize>(r.log.size(), 50); ++i) { // the newest first
            const PlayedSound& p = r.log[r.log.size() - 1 - i];
            ImGui::TextDisabled("%llu", static_cast<unsigned long long>(p.tick));
            ImGui::SameLine();
            ImGui::Text("%s (%s)", p.sound.c_str(), p.file.c_str());
        }
    }
    ImGui::EndChild();
    ImGui::End();
    if (!command.empty()) {
        run(e, command, params);
    }
}

} // namespace vf::editor
