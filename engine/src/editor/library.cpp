// The library panel (phase 3 E6b): the files of a folder with their pictures, to open or to put on the
// stand. Pictures come from model.icons and live in the user's cache folder.
#include "app/engine.h"
#include "app/stand.h"
#include "editor/editor.h"
#include "editor/json.h"
#include "model/image.h"
#include "platform/platform.h"
#include "platform/window.h"

#include <algorithm>
#include <cstring>
#include <format>
#include <imgui.h>
#include <imgui_internal.h>

namespace vf::editor {
namespace {

constexpr i32 kIcon = 64, kColumns = 16, kRows = 16; // of the texture that holds all pictures

struct Kind {
    std::string_view ext;
    const char* label;
    const char* command;
};
constexpr Kind kKinds[] = {
    {".vfmodel.toml", "model", "model.open"}, {".vfblocks.toml", "family", "family.open"},
    {".vfbench.toml", "stand", "bench.open"}, {".vox", "MagicaVoxel", "model.import"},
    {".bbmodel", "Blockbench", "box.open"},
};
constexpr Kind kBoxKind{".toml", "block model", "box.open"};

std::string lower(std::string s) {
    for (char& c : s) {
        c = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
    }
    return s;
}

u64 name_hash(std::string_view s) {
    u64 h = 0xcbf29ce484222325ull;
    for (const char c : s) {
        h = (h ^ static_cast<u8>(c)) * 0x100000001b3ull;
    }
    return h;
}

} // namespace

LibraryUi::LibraryUi() = default;
LibraryUi::~LibraryUi() = default;

void Editor::library_scan(VfEngine& e, bool redraw) {
    LibraryUi& l = m_library;
    l.entries.clear();
    l.scanned = true;
    if (l.folder.empty()) {
        return;
    }
    if (!l.atlas) {
        l.atlas = std::make_unique<ImTextureData>();
        l.atlas->Create(ImTextureFormat_RGBA32, kIcon * kColumns, kIcon * kRows);
        std::memset(l.atlas->Pixels, 0, static_cast<usize>(l.atlas->GetSizeInBytes()));
        ImGui::RegisterUserTexture(l.atlas.get());
        l.atlas->SetStatus(ImTextureStatus_WantCreate);
    }
    // The folder and the usual ones in it, as a content pack has them.
    for (const char* sub : {"", "/models", "/blocks", "/blocks/models"}) {
        const std::string dir = l.folder + sub;
        std::vector<std::string> names = platform::dir_list(dir);
        std::sort(names.begin(), names.end());
        bool models = false;
        for (const std::string& n : names) {
            const Kind* kind = nullptr;
            for (const Kind& k : kKinds) {
                kind = !kind && n.ends_with(k.ext) ? &k : kind;
            }
            const bool in_models = dir.ends_with("/models") || dir.ends_with("\\models");
            if (!kind && in_models && n.ends_with(".toml")) {
                kind = &kBoxKind;
            }
            if (kind && l.entries.size() < 1000) {
                l.entries.push_back({dir + "/" + n, n.substr(0, n.size() - kind->ext.size()), kind->label,
                                     kind->command, -1});
                models = models || kind == &kKinds[0];
            }
        }
        const std::string cache = std::format("{}icons/{:016x}", platform::user_config_dir(),
                                              name_hash(platform::path_absolute(dir)));
        if (models) {
            const std::vector<std::string> have = platform::dir_list(cache);
            bool missing = redraw;
            for (const LibraryUi::Entry& x : l.entries) {
                missing = missing || (x.command == "model.open" && x.path.starts_with(dir + "/") &&
                                      x.path.find('/', dir.size() + 1) == std::string::npos &&
                                      std::find(have.begin(), have.end(), x.name + ".png") == have.end());
            }
            if (missing) {
                (void)run(
                    e, "model.icons",
                    std::format("{{\"folder\":{},\"out\":{},\"size\":{}}}", jstr(dir), jstr(cache), kIcon));
            }
        }
        for (LibraryUi::Entry& x : l.entries) {
            if (x.icon >= 0 || x.command != "model.open" || x.path != dir + "/" + x.name + ".vfmodel.toml") {
                continue;
            }
            model::Image img;
            std::string ignored;
            const i32 slot = l.icons;
            if (slot >= kColumns * kRows ||
                !model::load_image(cache + "/" + x.name + ".png", &img, &ignored)) {
                continue;
            }
            if (img.width != kIcon || img.height != kIcon) {
                img = model::resize_image(img, kIcon, kIcon);
            }
            const i32 ax = slot % kColumns * kIcon, ay = slot / kColumns * kIcon;
            for (i32 y = 0; y < kIcon; ++y) {
                std::memcpy(l.atlas->GetPixelsAt(ax, ay + y), &img.pixels[static_cast<usize>(y * kIcon)],
                            kIcon * 4);
            }
            x.icon = slot;
            ++l.icons;
        }
    }
    l.icons = 0; // the next scan writes from the start
    if (l.atlas->Status == ImTextureStatus_OK) {
        l.atlas->UpdateRect = {0, 0, static_cast<unsigned short>(kIcon * kColumns),
                               static_cast<unsigned short>(kIcon * kRows)};
        l.atlas->Updates.push_back(l.atlas->UpdateRect);
        l.atlas->UsedRect = l.atlas->UpdateRect;
        l.atlas->SetStatus(ImTextureStatus_WantUpdates);
    }
}

void Editor::library(VfEngine& e) {
    ImGui::SetNextWindowSize(ImVec2(520 * m_ui.scale(), 420 * m_ui.scale()), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin((std::string(tr("Library")) + "###library").c_str(), &m_show_library)) {
        ImGui::End();
        return;
    }
    LibraryUi& l = m_library;
    char buf[512];
    std::snprintf(buf, sizeof(buf), "%s", l.folder.c_str());
    ImGui::SetNextItemWidth(-ImGui::GetFontSize() * 10);
    if (ImGui::InputTextWithHint("##folder", tr("Folder of models"), buf, sizeof(buf),
                                 ImGuiInputTextFlags_EnterReturnsTrue)) {
        l.folder = buf;
        std::replace(l.folder.begin(), l.folder.end(), '\\', '/');
        while (l.folder.size() > 1 && l.folder.back() == '/') {
            l.folder.pop_back();
        }
        l.scanned = false;
        ImGui::MarkIniSettingsDirty();
    }
    ImGui::SameLine();
    if (ImGui::Button("...")) {
        platform::window_file_dialog(m_window, kDialogLibrary, false, nullptr, 0, nullptr);
    }
    tip(tr("Choose any file: the library shows its folder"));
    ImGui::SameLine();
    const bool redraw = ImGui::Button(tr("Refresh"));
    tip(tr("Reads the folder again and draws the pictures anew"), Action::None, "model.icons");
    if (redraw || !l.scanned) {
        library_scan(e, redraw);
    }
    ImGui::SetNextItemWidth(-1);
    std::snprintf(buf, sizeof(buf), "%s", l.filter.c_str());
    if (ImGui::InputTextWithHint("##filter", tr("Search"), buf, sizeof(buf))) {
        l.filter = buf;
    }
    const std::string wanted = lower(l.filter);
    if (l.entries.empty()) {
        ImGui::TextWrapped("%s", l.folder.empty() ? tr("Give a folder with models or a content pack")
                                                  : tr("Nothing to show in this folder"));
    }
    ImGui::BeginChild("##files");
    const f32 icon = static_cast<f32>(kIcon) * m_ui.scale(),
              cell = icon + ImGui::GetStyle().ItemSpacing.x * 2;
    const i32 columns = std::max(1, static_cast<i32>(ImGui::GetContentRegionAvail().x / cell));
    i32 shown = 0;
    std::string command, params;
    for (usize i = 0; i < l.entries.size(); ++i) {
        const LibraryUi::Entry& x = l.entries[i];
        if (!wanted.empty() && lower(x.name).find(wanted) == std::string::npos) {
            continue;
        }
        ImGui::PushID(static_cast<int>(i));
        if (shown++ % columns != 0) {
            ImGui::SameLine();
        }
        ImGui::BeginGroup();
        const ImVec2 at = ImGui::GetCursorScreenPos();
        if (ImGui::Selectable("##open", false, ImGuiSelectableFlags_AllowDoubleClick,
                              ImVec2(icon, icon + ImGui::GetTextLineHeight())) &&
            ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            command = x.command;
            params = std::format("{{\"path\":{}}}", jstr(x.path));
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s\n%s\n%s", x.name.c_str(), tr(x.kind),
                              tr("Double click opens, right click: more"));
        }
        if (ImGui::BeginPopupContextItem("##more")) {
            if (ImGui::MenuItem(tr("Open"))) {
                command = x.command;
                params = std::format("{{\"path\":{}}}", jstr(x.path));
            }
            if (x.command == "model.open" && ImGui::MenuItem(tr("Put on the Stand"))) {
                run(e, e.blocks.open ? "bench.show" : "bench.new", "{}");
                m_stand_model = x.path; // the next click on the stand puts it there
                m_stand_tool = 0;
            }
            ImGui::EndPopup();
        }
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 end(at.x + icon, at.y + icon);
        if (x.icon >= 0) {
            const f32 u = static_cast<f32>(x.icon % kColumns) / kColumns,
                      v = static_cast<f32>(x.icon / kColumns) / kRows;
            dl->AddImage(l.atlas->GetTexRef(), at, end, {u, v}, {u + 1.0f / kColumns, v + 1.0f / kRows});
        } else {
            dl->AddRectFilled(at, end, ImGui::GetColorU32(ImGuiCol_FrameBg), 4);
            dl->PushClipRect(at, end, true);
            dl->AddText({at.x + 4, at.y + icon * 0.4f}, ImGui::GetColorU32(ImGuiCol_TextDisabled),
                        tr(x.kind));
            dl->PopClipRect();
        }
        dl->PushClipRect({at.x, at.y + icon}, {at.x + icon, at.y + icon * 2}, true);
        dl->AddText({at.x, at.y + icon}, ImGui::GetColorU32(ImGuiCol_Text), x.name.c_str());
        dl->PopClipRect();
        ImGui::EndGroup();
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::End();
    if (!command.empty() && run(e, command, params) && command == "family.open") {
        run(e, "bench.layout", "{}");
    }
}

} // namespace vf::editor
