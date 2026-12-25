#pragma once

#include "core/types.h"

#include <algorithm>
#include <cmath>
#include <imgui.h>
#include <string>
#include <vector>

// Shared by the pages that cover the whole window (plan_page.cpp, wiki_page.cpp, board_page.cpp).
namespace vf::editor {

inline ImU32 faded(ImU32 c, f32 alpha) {
    const u32 a = static_cast<u32>(static_cast<f32>(c >> IM_COL32_A_SHIFT) * alpha);
    return (c & ~IM_COL32_A_MASK) | (a << IM_COL32_A_SHIFT);
}

// A text field over a value: true when the person has finished changing it.
inline bool text_field(const char* label, const std::string& value, usize max, std::string* out,
                       f32 lines = 0) {
    std::vector<char> buf(max + 1, '\0');
    std::copy_n(value.begin(), std::min(value.size(), max), buf.begin());
    if (lines > 0) {
        ImGui::InputTextMultiline(label, buf.data(), buf.size(), ImVec2(-1, ImGui::GetFontSize() * lines),
                                  ImGuiInputTextFlags_WordWrap);
    } else {
        ImGui::InputText(label, buf.data(), buf.size());
    }
    if (!ImGui::IsItemDeactivatedAfterEdit() || value == buf.data()) {
        return false;
    }
    *out = buf.data();
    return true;
}

// From the card that comes first to what it opens.
inline void arrow(ImDrawList* dl, ImVec2 a, ImVec2 b, bool upright, ImU32 color, f32 width) {
    const f32 pull = std::max(20.0f, (upright ? std::abs(b.y - a.y) : std::abs(b.x - a.x)) * 0.45f);
    ImVec2 c1 = a, c2 = b;
    f32 dx = 0, dy = 0; // direction at the end
    if (upright) {
        dy = b.y < a.y ? -1.0f : 1.0f;
        c1.y += dy * pull;
        c2.y -= dy * pull;
    } else {
        dx = b.x < a.x ? -1.0f : 1.0f;
        c1.x += dx * pull;
        c2.x -= dx * pull;
    }
    dl->AddBezierCubic(a, c1, c2, b, color, width);
    const f32 s = width * 4;
    dl->AddTriangleFilled(b, {b.x - dx * s - dy * s * 0.5f, b.y - dy * s - dx * s * 0.5f},
                          {b.x - dx * s + dy * s * 0.5f, b.y - dy * s + dx * s * 0.5f}, color);
}

} // namespace vf::editor
