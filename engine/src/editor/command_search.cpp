// F3 command search and the command form (phase 3 E2.4; chapter 11, ADR-037). The search covers
// the editor's actions available in the current mode and every engine and game command of
// cmd.list; a command opens a form built from its JSON Schema, so a person can run anything an
// agent can, with the same names and parameters.
#include "app/engine.h"
#include "command/commands.h"
#include "editor/editor.h"
#include "editor/json.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <format>
#include <imgui.h>
#include <imgui_internal.h>
#include <yyjson.h>

namespace vf::editor {
namespace {

constexpr usize kMaxHits = 60;
constexpr usize kTextCap = 512;
constexpr usize kJsonCap = 8192;
constexpr usize kMaxResultShown = 256u * 1024u;

char lower(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool contains(std::string_view hay, std::string_view needle) {
    if (needle.empty()) {
        return true;
    }
    for (usize i = 0; i + needle.size() <= hay.size(); ++i) {
        usize j = 0;
        while (j < needle.size() && lower(hay[i + j]) == lower(needle[j])) {
            ++j;
        }
        if (j == needle.size()) {
            return true;
        }
    }
    return false;
}

bool starts_with_nocase(std::string_view s, std::string_view prefix) {
    return s.size() >= prefix.size() && contains(s.substr(0, prefix.size()), prefix);
}

// Every space-separated word of the query occurs somewhere in `hay`.
bool matches(std::string_view hay, std::string_view query) {
    while (!query.empty()) {
        const usize sp = query.find(' ');
        const std::string_view word = query.substr(0, sp);
        if (!word.empty() && !contains(hay, word)) {
            return false;
        }
        if (sp == std::string_view::npos) {
            break;
        }
        query.remove_prefix(sp + 1);
    }
    return true;
}

struct Hit {
    Action action = Action::None;
    std::string command; // a command when action is None
    std::string label, detail;
    int score = 0; // 0: the name starts with the query, 1: the name contains it, 2: elsewhere
};

std::string json_of(yyjson_val* v) {
    usize len = 0;
    char* text = yyjson_val_write(v, 0, &len);
    std::string out = text ? std::string(text, len) : std::string();
    std::free(text);
    return out;
}

void set_text(std::vector<char>& buf, usize cap, std::string_view s) {
    buf.assign(cap, '\0');
    std::memcpy(buf.data(), s.data(), std::min(s.size(), cap - 1));
}

bool parses_as_json(std::string_view text) {
    yyjson_doc* d = yyjson_read(text.data(), text.size(), 0);
    yyjson_doc_free(d);
    return d != nullptr;
}

} // namespace

// ---- search ----

void Editor::command_search(VfEngine& e) {
    const char* id = "###cmdsearch";
    if (m_open_search) {
        ImGui::OpenPopup(id);
        m_open_search = false;
        m_search_buf[0] = '\0';
        m_search_sel = 0;
        m_search_focus = true;
    }
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(
        ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.1f),
        ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(std::min(720.0f * m_ui.scale(), vp->WorkSize.x * 0.9f), 0));
    if (!ImGui::BeginPopup(id)) {
        return;
    }
    if (m_search_focus) {
        ImGui::SetKeyboardFocusHere();
        m_search_focus = false;
    }
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputTextWithHint("##query", tr("Search actions and commands..."), m_search_buf,
                                 sizeof(m_search_buf))) {
        m_search_sel = 0;
    }
    std::string_view query = m_search_buf;
    while (!query.empty() && query.front() == ' ') {
        query.remove_prefix(1);
    }

    std::vector<Hit> hits;
    auto action_hit = [&](Action a, int score) {
        const ActionInfo& info = action_info(a);
        const std::string key = m_keymap.hint(a);
        hits.push_back(
            {a, {}, tr(info.label), key.empty() ? info.command : key + "   " + info.command, score});
    };
    auto command_hit = [&](const CommandEntry& c, int score) {
        hits.push_back({Action::None, c.name, c.name, c.doc, score});
    };
    if (query.empty()) {
        for (const std::string& r : m_recent) { // what was run lately, newest first
            if (r.starts_with("a:")) {
                const Action a = action_from_id(std::string_view(r).substr(2));
                if (a != Action::None && action_available(e, a)) {
                    action_hit(a, 0);
                }
            } else if (const CommandEntry* c = e.commands.find(std::string_view(r).substr(2))) {
                command_hit(*c, 0);
            }
        }
    } else {
        for (u32 i = 1; i < kActionCount; ++i) {
            const Action a = static_cast<Action>(i);
            const ActionInfo& info = action_info(a);
            if (!action_available(e, a)) {
                continue;
            }
            const std::string hay =
                std::format("{} {} {} {}", tr(info.label), info.label, info.id, info.command);
            if (matches(hay, query)) {
                const int score =
                    starts_with_nocase(tr(info.label), query) || starts_with_nocase(info.label, query) ? 0
                    : contains(tr(info.label), query) || contains(info.label, query)                   ? 1
                                                                                                       : 2;
                action_hit(a, score);
            }
        }
        for (const CommandEntry& c : e.commands.all()) {
            if (matches(c.name + " " + c.doc, query)) {
                command_hit(c, starts_with_nocase(c.name, query) ? 0 : contains(c.name, query) ? 1 : 2);
            }
        }
        std::stable_sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) {
            if (a.score != b.score) {
                return a.score < b.score;
            }
            if ((a.action != Action::None) != (b.action != Action::None)) {
                return a.action != Action::None; // the editor's own actions first
            }
            return a.label < b.label;
        });
        if (hits.size() > kMaxHits) {
            hits.resize(kMaxHits);
        }
    }

    // Keyboard: arrows choose, Enter runs, Esc closes.
    bool moved = false;
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) {
        ++m_search_sel;
        moved = true;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) {
        --m_search_sel;
        moved = true;
    }
    m_search_sel = hits.empty() ? 0 : std::clamp(m_search_sel, 0, static_cast<i32>(hits.size()) - 1);
    bool chosen = ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter);
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        ImGui::CloseCurrentPopup();
    }

    const f32 list_h = ImGui::GetTextLineHeightWithSpacing() * 14.0f;
    if (ImGui::BeginChild("##hits", ImVec2(0, list_h), ImGuiChildFlags_None, ImGuiWindowFlags_NoNav)) {
        if (hits.empty()) {
            ImGui::TextDisabled("%s", query.empty() ? tr("Type to search. Recently run items appear here.")
                                                    : tr("Nothing found"));
        }
        if (ImGui::BeginTable("##hit_table", 2, ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("##l", ImGuiTableColumnFlags_WidthStretch, 0.45f);
            ImGui::TableSetupColumn("##d", ImGuiTableColumnFlags_WidthStretch, 0.55f);
            for (usize i = 0; i < hits.size(); ++i) {
                const Hit& h = hits[i];
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::PushID(static_cast<int>(i));
                const bool on = static_cast<i32>(i) == m_search_sel;
                if (ImGui::Selectable(h.label.c_str(), on, ImGuiSelectableFlags_SpanAllColumns)) {
                    m_search_sel = static_cast<i32>(i);
                    chosen = true;
                }
                if (on && moved) {
                    ImGui::SetScrollHereY();
                }
                ImGui::PopID();
                ImGui::TableSetColumnIndex(1);
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                ImGui::TextUnformatted(h.detail.c_str(),
                                       h.detail.c_str() + std::min<usize>(h.detail.size(), 120));
                ImGui::PopStyleColor();
            }
            ImGui::EndTable();
        }
    }
    ImGui::EndChild();
    ImGui::TextDisabled("%s",
                        tr("Up/Down: choose  Enter: run  Esc: close  Actions first, then engine commands"));

    Hit pick;
    const bool run_pick = chosen && !hits.empty();
    if (run_pick) {
        pick = hits[static_cast<usize>(m_search_sel)];
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();

    if (!run_pick) {
        return;
    }
    if (pick.action != Action::None) {
        push_recent(std::string("a:") + action_info(pick.action).id);
        do_action(e, pick.action, *m_frame_ev);
    } else {
        push_recent("c:" + pick.command);
        open_command_form(e, pick.command);
    }
}

// ---- command form ----

void Editor::open_command_form(VfEngine& e, std::string_view name, std::string_view field,
                               std::string_view value) {
    const CommandEntry* c = e.commands.find(name);
    if (!c) {
        notify(std::format("{}: {}", tr("Unknown command"), name), true);
        return;
    }
    m_form = CommandForm{};
    m_form.open = true;
    m_form.focus = true;
    m_form.name = c->name;
    m_form.doc = c->doc;
    m_form.kind = cmd_kind_name(c->kind);

    JsonWriter w;
    e.commands.write_schema(*c, w);
    const std::string schema = w.str();
    yyjson_doc* doc = yyjson_read(schema.data(), schema.size(), 0);
    yyjson_val* root = doc ? yyjson_doc_get_root(doc) : nullptr;
    yyjson_val* props = root ? yyjson_obj_get(root, "properties") : nullptr;
    if (!props || !yyjson_is_obj(props)) {
        m_form.raw = true; // a schema without plain properties: edit the params as JSON
        set_text(m_form.raw_text, kJsonCap, "{}");
        yyjson_doc_free(doc);
        return;
    }
    yyjson_val* required = yyjson_obj_get(root, "required");
    const model::Document* active = e.models.active();
    usize idx, max;
    yyjson_val *key, *prop;
    yyjson_obj_foreach(props, idx, max, key, prop) {
        FormField f;
        f.name = yyjson_get_str(key);
        if (yyjson_val* d = yyjson_obj_get(prop, "description"); yyjson_is_str(d)) {
            f.description = yyjson_get_str(d);
        }
        if (yyjson_is_arr(required)) {
            usize ri, rmax;
            yyjson_val* r;
            yyjson_arr_foreach(required, ri, rmax, r) {
                if (yyjson_is_str(r) && f.name == yyjson_get_str(r)) {
                    f.required = true;
                }
            }
        }
        std::vector<std::string> types;
        yyjson_val* t = yyjson_obj_get(prop, "type");
        if (yyjson_is_str(t)) {
            types.emplace_back(yyjson_get_str(t));
        } else if (yyjson_is_arr(t)) {
            usize ti, tmax;
            yyjson_val* tv;
            yyjson_arr_foreach(t, ti, tmax, tv) {
                if (yyjson_is_str(tv)) {
                    types.emplace_back(yyjson_get_str(tv));
                }
            }
        }
        const std::string type = types.size() == 1 ? types[0] : std::string();
        yyjson_val* def = yyjson_obj_get(prop, "default");
        yyjson_val* en = yyjson_obj_get(prop, "enum");
        if (yyjson_is_arr(en) && (type == "string" || types.empty())) {
            f.type = FormField::Enum;
            usize ei, emax;
            yyjson_val* ev;
            yyjson_arr_foreach(en, ei, emax, ev) {
                f.options.emplace_back(yyjson_is_str(ev) ? yyjson_get_str(ev) : json_of(ev));
                if (def && yyjson_equals(def, ev)) {
                    f.choice = static_cast<i32>(f.options.size()) - 1;
                }
            }
        } else if (type == "integer") {
            f.type = FormField::Int;
            f.i = yyjson_is_num(def) ? static_cast<i64>(yyjson_get_num(def)) : 0;
        } else if (type == "number") {
            f.type = FormField::Number;
            f.f = yyjson_is_num(def) ? yyjson_get_num(def) : 0.0;
        } else if (type == "boolean") {
            f.type = FormField::Bool;
            f.b = yyjson_is_true(def);
        } else if (type == "string") {
            f.type = FormField::String;
            set_text(f.text, kTextCap, yyjson_is_str(def) ? yyjson_get_str(def) : "");
        } else if (type == "array") {
            yyjson_val* items = yyjson_obj_get(prop, "items");
            yyjson_val* it = items ? yyjson_obj_get(items, "type") : nullptr;
            const std::string item_type = yyjson_is_str(it) ? yyjson_get_str(it) : "";
            yyjson_val* mn = yyjson_obj_get(prop, "minItems");
            yyjson_val* mx = yyjson_obj_get(prop, "maxItems");
            const i64 n = yyjson_is_int(mn) ? yyjson_get_sint(mn) : -1;
            if ((item_type == "integer" || item_type == "number") && yyjson_is_int(mx) &&
                yyjson_get_sint(mx) == n && n >= 2 && n <= 4) {
                f.type = item_type == "integer" ? FormField::IntVec : FormField::NumVec;
                f.count = static_cast<i32>(n);
                if (yyjson_is_arr(def)) {
                    for (i32 k = 0; k < f.count; ++k) {
                        yyjson_val* dv = yyjson_arr_get(def, static_cast<usize>(k));
                        f.iv[k] = yyjson_is_num(dv) ? static_cast<i32>(yyjson_get_num(dv)) : 0;
                        f.fv[k] = yyjson_is_num(dv) ? static_cast<f32>(yyjson_get_num(dv)) : 0.0f;
                    }
                }
            } else {
                f.type = FormField::Json;
                set_text(f.text, kJsonCap, def ? json_of(def) : "[]");
            }
        } else if (type == "object") {
            f.type = FormField::Json;
            set_text(f.text, kJsonCap, def ? json_of(def) : "{}");
        } else {
            f.type = FormField::Auto; // several types: typed text, JSON if it parses, else a string
            set_text(f.text, kTextCap, def ? (yyjson_is_str(def) ? yyjson_get_str(def) : json_of(def)) : "");
        }
        if (yyjson_val* v = yyjson_obj_get(prop, "minimum"); yyjson_is_num(v)) {
            f.has_min = true;
            f.min = yyjson_get_num(v);
        }
        if (yyjson_val* v = yyjson_obj_get(prop, "maximum"); yyjson_is_num(v)) {
            f.has_max = true;
            f.max = yyjson_get_num(v);
        }
        if (f.name == "model" && f.type == FormField::Int && active) {
            f.i = active->id; // aimed at the model on screen
            f.use = true;
        }
        m_form.fields.push_back(std::move(f));
    }
    for (FormField& f : m_form.fields) {
        if (!field.empty() && f.name == field) {
            set_text(f.text, kTextCap, value);
            f.use = true;
        }
    }
    yyjson_doc_free(doc);
    if (m_form.fields.empty()) {
        run_form(e); // nothing to fill in: run it and show the result
    }
}

std::string Editor::form_params(std::string* error) const {
    if (m_form.raw) {
        const std::string_view text = m_form.raw_text.data();
        if (!parses_as_json(text)) {
            *error = tr("The params are not valid JSON");
        }
        return std::string(text);
    }
    std::string out = "{";
    bool first = true;
    for (const FormField& f : m_form.fields) {
        if (!f.required && !f.use) {
            continue;
        }
        std::string v;
        const std::string_view text = f.text.empty() ? std::string_view() : std::string_view(f.text.data());
        switch (f.type) {
        case FormField::Int:
            v = std::to_string(f.i);
            break;
        case FormField::Number:
            v = std::format("{}", f.f);
            break;
        case FormField::Bool:
            v = f.b ? "true" : "false";
            break;
        case FormField::Enum:
            v = f.options.empty() ? "\"\"" : jstr(f.options[static_cast<usize>(f.choice)]);
            break;
        case FormField::String:
            v = jstr(text);
            break;
        case FormField::Auto:
            if (text.empty() && f.required) {
                *error = std::format("{}: {}", f.name, tr("required"));
            }
            v = !text.empty() && parses_as_json(text) ? std::string(text) : jstr(text);
            break;
        case FormField::IntVec:
        case FormField::NumVec:
            v = "[";
            for (i32 k = 0; k < f.count; ++k) {
                v += (k ? "," : "") +
                     (f.type == FormField::IntVec ? std::to_string(f.iv[k]) : std::format("{}", f.fv[k]));
            }
            v += "]";
            break;
        case FormField::Json:
            if (!parses_as_json(text)) {
                *error = std::format("{}: {}", f.name, tr("not valid JSON"));
            }
            v = std::string(text);
            break;
        }
        out += (first ? "" : ",") + jstr(f.name) + ":" + v;
        first = false;
    }
    return out + "}";
}

void Editor::run_form(VfEngine& e) {
    std::string error;
    const std::string params = form_params(&error);
    if (!error.empty()) {
        m_form.result = error;
        m_form.result_error = true;
        return;
    }
    std::string result;
    m_force_repeat = true; // Shift+R runs it again, whatever command it is
    const bool ok = run(e, m_form.name, params, &result, &error);
    m_force_repeat = false;
    if (!ok) {
        m_form.result = error;
        m_form.result_error = true;
        return;
    }
    m_form.result_error = false;
    yyjson_doc* doc = yyjson_read(result.data(), result.size(), 0);
    if (doc) {
        usize len = 0;
        char* pretty = yyjson_write(doc, YYJSON_WRITE_PRETTY_TWO_SPACES, &len);
        m_form.result = pretty ? std::string(pretty, len) : result;
        std::free(pretty);
        yyjson_doc_free(doc);
    } else {
        m_form.result = result;
    }
    if (m_form.result.size() > kMaxResultShown) {
        m_form.result.resize(kMaxResultShown);
        m_form.result += "\n...";
    }
}

void Editor::command_form(VfEngine& e) {
    if (!m_form.open) {
        return;
    }
    const f32 s = m_ui.scale();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowSize(ImVec2(560 * s, 0), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(
        ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.15f),
        ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.0f));
    if (m_form.focus) {
        ImGui::SetNextWindowFocus();
        m_form.focus = false;
    }
    if (!ImGui::Begin(m_title_form.c_str(), &m_form.open, ImGuiWindowFlags_NoDocking)) {
        ImGui::End();
        return;
    }
    // Ctrl+Enter runs the command: while Ctrl is held the form owns Enter, so keyboard navigation
    // does not also press the focused widget (a checkbox would flip).
    const ImGuiIO& io = ImGui::GetIO();
    const ImGuiID run_key_owner = ImGui::GetID("##run_key");
    const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (focused && io.KeyCtrl) {
        ImGui::SetKeyOwner(ImGuiKey_Enter, run_key_owner);
        ImGui::SetKeyOwner(ImGuiKey_KeypadEnter, run_key_owner);
    }
    const bool ctrl_enter = focused && io.KeyCtrl &&
                            (ImGui::IsKeyPressed(ImGuiKey_Enter, ImGuiInputFlags_None, run_key_owner) ||
                             ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, ImGuiInputFlags_None, run_key_owner));
    ImGui::TextUnformatted(m_form.name.c_str());
    ImGui::SameLine();
    ImGui::TextDisabled("(%s)", m_form.kind.c_str());
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("%s", m_form.doc.c_str());
    ImGui::PopTextWrapPos();
    ImGui::Separator();

    if (m_form.raw) {
        ImGui::TextUnformatted(tr("Params (JSON)"));
        ImGui::InputTextMultiline("##raw", m_form.raw_text.data(), m_form.raw_text.size(),
                                  ImVec2(-1, ImGui::GetTextLineHeight() * 6));
    } else if (m_form.fields.empty()) {
        ImGui::TextDisabled("%s", tr("No parameters"));
    } else if (ImGui::BeginTable("##fields", 3, ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("##use", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFrameHeight());
        ImGui::TableSetupColumn("##name", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("##value", ImGuiTableColumnFlags_WidthStretch);
        for (usize i = 0; i < m_form.fields.size(); ++i) {
            FormField& f = m_form.fields[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            if (f.required) {
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted("*");
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("%s", tr("required"));
                }
            } else {
                ImGui::Checkbox("##use", &f.use);
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("%s", tr("Send this parameter (otherwise the command's default)"));
                }
            }
            ImGui::TableSetColumnIndex(1);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(f.name.c_str());
            if (!f.description.empty() && ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s", f.description.c_str());
            }
            ImGui::TableSetColumnIndex(2);
            ImGui::SetNextItemWidth(-1);
            bool edited = false;
            switch (f.type) {
            case FormField::Int: {
                const i64 one = 1;
                edited = ImGui::InputScalar("##v", ImGuiDataType_S64, &f.i, &one);
                if (f.has_min && static_cast<f64>(f.i) < f.min) {
                    f.i = static_cast<i64>(f.min);
                }
                if (f.has_max && static_cast<f64>(f.i) > f.max) {
                    f.i = static_cast<i64>(f.max);
                }
                break;
            }
            case FormField::Number:
                edited = ImGui::InputDouble("##v", &f.f, 0.0, 0.0, "%.4g");
                break;
            case FormField::Bool:
                edited = ImGui::Checkbox("##v", &f.b);
                break;
            case FormField::Enum:
                if (!f.options.empty() &&
                    ImGui::BeginCombo("##v", f.options[static_cast<usize>(f.choice)].c_str())) {
                    for (usize o = 0; o < f.options.size(); ++o) {
                        if (ImGui::Selectable(f.options[o].c_str(), static_cast<i32>(o) == f.choice)) {
                            f.choice = static_cast<i32>(o);
                            edited = true;
                        }
                    }
                    ImGui::EndCombo();
                }
                break;
            case FormField::String:
            case FormField::Auto:
                edited = ImGui::InputText("##v", f.text.data(), f.text.size());
                break;
            case FormField::IntVec:
                edited = ImGui::InputScalarN("##v", ImGuiDataType_S32, f.iv, f.count);
                break;
            case FormField::NumVec:
                edited =
                    ImGui::InputScalarN("##v", ImGuiDataType_Float, f.fv, f.count, nullptr, nullptr, "%.3g");
                break;
            case FormField::Json:
                edited = ImGui::InputTextMultiline("##v", f.text.data(), f.text.size(),
                                                   ImVec2(-1, ImGui::GetTextLineHeight() * 3));
                break;
            }
            if (edited) {
                f.use = true;
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }

    if (ImGui::Button(tr("Run")) || ctrl_enter) {
        run_form(e);
    }
    tip(tr("Ctrl+Enter"), Action::None, m_form.name.c_str());
    ImGui::SameLine();
    std::string error;
    const std::string params = form_params(&error);
    if (ImGui::Button(tr("Copy JSON"))) {
        ImGui::SetClipboardText(std::format("{} {}", m_form.name, params).c_str());
    }
    ImGui::PushTextWrapPos(0.0f);
    if (error.empty()) {
        ImGui::TextDisabled("%s %s", m_form.name.c_str(), params.c_str());
    } else {
        ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "%s", error.c_str());
    }
    ImGui::PopTextWrapPos();
    if (!m_form.result.empty()) {
        ImGui::Separator();
        if (m_form.result_error) {
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "%s", tr("Error"));
        } else {
            ImGui::TextUnformatted(tr("Result"));
        }
        ImGui::InputTextMultiline("##result", m_form.result.data(), m_form.result.size() + 1,
                                  ImVec2(-1, ImGui::GetTextLineHeight() * 12), ImGuiInputTextFlags_ReadOnly);
    }
    ImGui::End();
}

} // namespace vf::editor
