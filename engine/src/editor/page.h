#pragma once

#include "core/types.h"

#include <algorithm>
#include <imgui.h>
#include <string>
#include <vector>

// Shared by the pages that cover the whole window (plan_page.cpp, wiki_page.cpp).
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

} // namespace vf::editor
