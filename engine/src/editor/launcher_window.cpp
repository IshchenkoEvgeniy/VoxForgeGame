#include "editor/launcher_window.h"

#include "app/engine.h"
#include "command/commands.h"
#include "platform/platform.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <imgui.h>
#include <yyjson.h>

namespace vf::editor {
namespace {

using State = LauncherRuntime::State;

constexpr ImU32 kGreen = IM_COL32(110, 200, 120, 255), kRed = IM_COL32(240, 100, 90, 255),
                kBlue = IM_COL32(110, 170, 240, 255), kGrey = IM_COL32(150, 150, 150, 255);
constexpr u64 kSecond = 1'000'000'000;

std::string time_text(u64 ns) {
    const u64 s = ns / kSecond;
    return std::format("{}:{:02}", s / 60, s % 60);
}

ImU32 line_color(const std::string& s) {
    const auto has = [&](const char* w) { return s.find(w) != std::string::npos; };
    if (has("FAIL") || has("error") || has("REGRESSION") || has("[fail]")) {
        return kRed;
    }
    if (has("PASS") || has("[ok]") || s.starts_with("test ") || has("passed")) {
        return kGreen;
    }
    return s.starts_with("==>") ? kBlue : 0;
}

} // namespace

bool LauncherWindow::init(VfEngine& e, std::string* error) {
    return m_ui.init(e.window, *e.renderer, platform::user_config_dir() + "launcher.ini", error);
}

void LauncherWindow::call(VfEngine& e, const char* command, const std::string& id, bool force) {
    const std::string params = std::format(R"({{"id":"{}"{}}})", id, force ? R"(,"force":true)" : "");
    yyjson_doc* doc = yyjson_read(params.data(), params.size(), 0);
    JsonWriter out;
    m_error.clear();
    if (execute_command(e, "user", command, yyjson_doc_get_root(doc), out, &m_error) == VF_OK) {
        m_error.clear();
    }
    yyjson_doc_free(doc);
}

void LauncherWindow::frame(VfEngine& e) {
    m_ui.begin_frame();
    draw(e);
    m_ui.end_frame();
}

void LauncherWindow::card(VfEngine& e, usize i, f32 width, f32 height) {
    const launcher::Item& it = e.launcher.board.items[i];
    LauncherRuntime::Run& r = e.launcher.runs[i];
    const bool running = r.process != nullptr;
    ImGui::PushID(it.id.c_str());
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::GetColorU32(ImGuiCol_MenuBarBg));
    const bool chosen = i == m_shown;
    ImGui::PushStyleColor(ImGuiCol_Border,
                          ImGui::GetColorU32(chosen ? ImGuiCol_ButtonActive : ImGuiCol_Border));
    ImGui::BeginChild("##card", ImVec2(width, height), ImGuiChildFlags_Borders);
    ImGui::TextUnformatted(it.title.c_str());
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetColorU32(ImGuiCol_Text, 0.65f));
    ImGui::TextWrapped("%s", it.doc.c_str());
    ImGui::PopStyleColor();

    ImGui::SetCursorPosY(height - ImGui::GetFrameHeight() - ImGui::GetStyle().WindowPadding.y);
    if (!it.open.empty()) {
        if (ImGui::Button(tr("Show"))) {
            call(e, "launcher.run", it.id);
        }
    } else if (!running) {
        if (ImGui::Button(it.window ? tr("Open##launcher") : tr("Run##launcher"))) {
            call(e, "launcher.run", it.id);
            m_shown = i;
            m_read_ns = 0;
        }
    } else {
        // A window that was asked and is still there: maybe it waits for an answer about unsaved work.
        const bool asked = r.asked_ns != 0 && platform::now_ns() - r.asked_ns > 3 * kSecond;
        if (ImGui::Button(asked       ? tr("End at once")
                          : it.window ? tr("Close##launcher")
                                      : tr("Stop##launcher"))) {
            call(e, "launcher.stop", it.id, asked);
        }
        if (asked && ImGui::IsItemHovered()) {
            ImGui::SetTooltip(
                "%s",
                tr("Look at the window first: it may ask about unsaved work. Ending it loses that work"));
        }
    }
    if (r.state != State::Idle) {
        ImGui::SameLine();
        const u64 ns = (running ? platform::now_ns() : r.ended_ns) - r.started_ns;
        const char* what = "";
        ImU32 color = kGrey;
        switch (r.state) {
        case State::Running:
            what = it.window ? tr("window is open") : tr("running");
            color = kBlue;
            break;
        case State::Done:
            what = it.window ? tr("closed") : tr("all right");
            color = it.window ? kGrey : kGreen;
            break;
        case State::Failed:
            what = tr("failed");
            color = kRed;
            break;
        default:
            what = tr("stopped");
        }
        ImGui::PushStyleColor(ImGuiCol_Text, color);
        ImGui::AlignTextToFramePadding();
        ImGui::Text("%s %s", what, time_text(ns).c_str());
        ImGui::PopStyleColor();
    }
    if (ImGui::IsWindowHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && it.open.empty()) {
        m_shown = i;
        m_read_ns = 0;
    }
    ImGui::EndChild();
    ImGui::PopStyleColor(2);
    ImGui::PopID();
}

void LauncherWindow::output(VfEngine& e) {
    if (m_shown >= e.launcher.board.items.size()) {
        ImGui::TextWrapped("%s", tr("Start something: what it writes appears here."));
        return;
    }
    const u64 now = platform::now_ns();
    if (m_read_ns == 0 || now - m_read_ns > kSecond / 4) {
        m_lines = launcher_log(e.launcher, m_shown, 2000);
        m_read_ns = now;
    }
    ImGui::TextUnformatted(e.launcher.board.items[m_shown].title.c_str());
    ImGui::SameLine();
    if (ImGui::SmallButton(tr("Copy##launcher"))) {
        std::string all;
        for (const std::string& s : m_lines) {
            all += s + "\n";
        }
        ImGui::SetClipboardText(all.c_str());
    }
    ImGui::Separator();
    ImGui::BeginChild("##lines", ImVec2(0, 0), 0, ImGuiWindowFlags_HorizontalScrollbar);
    ImGuiListClipper clip;
    clip.Begin(static_cast<int>(m_lines.size()));
    while (clip.Step()) {
        for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i) {
            const std::string& s = m_lines[static_cast<usize>(i)];
            const ImU32 color = line_color(s);
            ImGui::PushStyleColor(ImGuiCol_Text, color ? color : ImGui::GetColorU32(ImGuiCol_Text));
            ImGui::TextUnformatted(s.c_str());
            ImGui::PopStyleColor();
        }
    }
    if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 1) { // stays at the end unless scrolled up
        ImGui::SetScrollHereY(1.0f);
    }
    ImGui::EndChild();
}

void LauncherWindow::draw(VfEngine& e) {
    e.launcher.poll();
    const launcher::Board& b = e.launcher.board;
    m_states.resize(b.items.size());
    for (usize i = 0; i < b.items.size(); ++i) { // what starts or fails shows its output, whoever started it
        const u8 s = static_cast<u8>(e.launcher.runs[i].state);
        if (s != m_states[i] && (e.launcher.runs[i].state == State::Failed || e.launcher.runs[i].process)) {
            m_shown = i;
            m_read_ns = 0;
        }
        m_states[i] = s;
    }
    const ImGuiViewport* v = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(v->Pos);
    ImGui::SetNextWindowSize(v->Size);
    ImGui::Begin("##launcher", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoDocking);
    if (!m_error.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, kRed);
        ImGui::TextWrapped("%s", m_error.c_str());
        ImGui::PopStyleColor();
    }
    const f32 em = ImGui::GetFontSize();
    const f32 all = ImGui::GetContentRegionAvail().x;
    ImGui::BeginChild("##items", ImVec2(all * 0.66f, 0));
    const f32 gap = ImGui::GetStyle().ItemSpacing.x, wide = ImGui::GetContentRegionAvail().x;
    const i32 columns = std::max(1, static_cast<i32>((wide + gap) / (em * 12.4f + gap)));
    const f32 width = std::floor((wide - gap * static_cast<f32>(columns - 1)) / static_cast<f32>(columns));
    for (const launcher::Group& g : b.groups) {
        ImGui::SeparatorText(g.title.c_str());
        i32 n = 0;
        for (usize i = 0; i < b.items.size(); ++i) {
            if (b.items[i].group != g.id) {
                continue;
            }
            if (n++ % columns != 0) {
                ImGui::SameLine();
            }
            card(e, i, width, em * 6.6f);
        }
    }
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##output", ImVec2(0, 0), ImGuiChildFlags_Borders);
    output(e);
    ImGui::EndChild();
    ImGui::End();
}

} // namespace vf::editor
