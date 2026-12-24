#pragma once

#include "editor/page.h"
#include "wiki/wiki.h"

// Shared by the files of the Encyclopedia page.
namespace vf::editor {

struct WikiLook {
    const char* label;
    ImU32 fill;
};
constexpr WikiLook kWikiLooks[wiki::kStatusCount] = {
    {"Idea", IM_COL32(110, 110, 125, 255)},
    {"Planned", IM_COL32(214, 128, 40, 255)},
    {"In the game", IM_COL32(60, 165, 80, 255)},
};
inline const WikiLook& wiki_look(wiki::Status s) {
    return kWikiLooks[static_cast<usize>(s)];
}

// The section is shown inside another one, not by itself.
inline bool wiki_hidden(const wiki::Row& r) {
    return !r.section->inside.empty();
}

inline void heading(const char* text, f32 scale) {
    ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * scale);
    ImGui::TextWrapped("%s", text);
    ImGui::PopFont();
}

} // namespace vf::editor
