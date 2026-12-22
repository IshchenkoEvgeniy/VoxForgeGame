// The Timeline of the model editor (phase 3 E4.2; ADR-049): clips, playback, a dope sheet with
// events, and a graph of one channel. It reads the model and changes it only by commands:
// view.timeline, model.clip.*, model.key.*. A drag is previewed here and sent when it ends.
#include "app/engine.h"
#include "editor/editor.h"
#include "editor/json.h"
#include "model/session.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <imgui.h>

namespace vf::editor {
namespace {

using model::Channel;
using model::Clip;
using model::Interp;
using model::Key;

constexpr Interp kInterps[] = {Interp::Constant, Interp::Linear, Interp::Smooth, Interp::Bezier};
constexpr const char* kInterpLabels[] = {"Constant", "Linear", "Smooth", "Bezier"};
constexpr const char* kChannelLabels[] = {"Location", "Rotation", "Scale##pose"};
constexpr const char* kLoopLabels[] = {"Once", "Loop", "Ping-Pong"};
constexpr ImU32 kComponentColors[] = {IM_COL32(230, 70, 70, 255), IM_COL32(110, 200, 70, 255),
                                      IM_COL32(70, 130, 235, 255)};
constexpr ImU32 kKeyColor = IM_COL32(215, 215, 220, 255), kKeySelected = IM_COL32(255, 180, 60, 255);

std::string vec(const model::Vec3& v) {
    return std::format("[{},{},{}]", v[0], v[1], v[2]);
}

std::string key_ref(const TimelineKey& k) {
    return k.part != 0 ? std::format("\"part\":{},\"frame\":{}", k.part, k.frame)
                       : std::format("\"bone\":{},\"channel\":\"{}\",\"frame\":{}", k.bone,
                                     model::channel_name(k.channel), k.frame);
}

const Key* find_key(const Clip& c, const TimelineKey& k) {
    const model::Track* t = k.part == 0 ? c.find_track(k.bone, k.channel) : nullptr;
    for (usize i = 0; t && i < t->keys.size(); ++i) {
        if (t->keys[i].frame == k.frame) {
            return &t->keys[i];
        }
    }
    return nullptr;
}

bool exists(const Clip& c, const TimelineKey& k) {
    for (const model::VisibleTrack& t : c.visible) {
        for (const model::VisibleKey& v : t.keys) {
            if (t.part == k.part && v.frame == k.frame) {
                return true;
            }
        }
    }
    return find_key(c, k) != nullptr;
}

// Slope of the curve just before or after a frame: bezier tangents start from what is there.
model::Vec3 slope(const Clip& c, const model::Track& t, f32 frame, f32 side) {
    const bool loop = c.loop == model::Loop::Loop;
    const model::Vec3 a = model::sample(t, frame, loop, c.length),
                      b = model::sample(t, frame + side, loop, c.length);
    return {(b[0] - a[0]) / side, (b[1] - a[1]) / side, (b[2] - a[2]) / side};
}

f32 nice_step(f32 raw) { // 1, 2, 5, 10, 20, 50...
    for (f32 decade = 1;; decade *= 10) {
        for (const f32 k : {1.0f, 2.0f, 5.0f}) {
            if (k * decade >= raw || decade > 1e8f) {
                return k * decade;
            }
        }
    }
}

void diamond(ImDrawList* dl, ImVec2 p, f32 r, ImU32 color) {
    dl->AddQuadFilled({p.x - r, p.y}, {p.x, p.y - r}, {p.x + r, p.y}, {p.x, p.y + r}, color);
    dl->AddQuad({p.x - r, p.y}, {p.x, p.y - r}, {p.x + r, p.y}, {p.x, p.y + r}, IM_COL32(20, 20, 20, 255));
}

} // namespace

void Editor::show_frame(VfEngine& e, f32 frame) {
    const model::Document* d = e.models.active();
    if (d && d->clip != 0 && frame != d->frame) {
        run(e, "view.timeline", std::format("{{\"frame\":{}}}", std::max(0.0f, frame)));
    }
}

void Editor::toggle_play(VfEngine& e) {
    const model::Document* d = e.models.active();
    if (!d || d->clip == 0) {
        notify(tr("Add a clip in the Timeline first"), true);
        return;
    }
    if (e.view.playing) { // stop on a whole frame: keys live there
        run(e, "view.timeline", std::format("{{\"play\":false,\"frame\":{}}}", std::round(d->frame)));
    } else {
        run(e, "view.timeline", "{\"play\":true}");
    }
}

// The nearest frame with a key or an event before or after the shown one.
void Editor::jump_key(VfEngine& e, i32 direction) {
    const model::Document* d = e.models.active();
    const Clip* c = d ? d->model.rig.find_clip(d->clip) : nullptr;
    if (!c) {
        return;
    }
    f32 best = direction < 0 ? 0.0f : static_cast<f32>(c->length);
    auto look = [&](i32 frame) {
        const f32 f = static_cast<f32>(frame);
        if (direction < 0 ? f < d->frame - 0.01f && f > best : f > d->frame + 0.01f && f < best) {
            best = f;
        }
    };
    for (const model::Track& t : c->tracks) {
        for (const Key& k : t.keys) {
            look(k.frame);
        }
    }
    for (const model::VisibleTrack& t : c->visible) {
        for (const model::VisibleKey& k : t.keys) {
            look(k.frame);
        }
    }
    show_frame(e, best);
}

bool Editor::delete_keys(VfEngine& e) {
    const model::Document* d = e.models.active();
    const Clip* c = d ? d->model.rig.find_clip(d->clip) : nullptr;
    if (!c || m_keys_sel.empty()) {
        return false;
    }
    std::string keys;
    for (const TimelineKey& k : m_keys_sel) {
        keys += std::format("{}{{{}}}", keys.empty() ? "" : ",", key_ref(k));
    }
    m_keys_sel.clear();
    return run(e, "model.key.remove",
               std::format("{{\"model\":{},\"clip\":{},\"keys\":[{}]}}", d->id, c->id, keys));
}

void Editor::send_events(VfEngine& e, const Clip& c, const std::vector<model::ClipEvent>& events) {
    std::string list;
    for (const model::ClipEvent& ev : events) {
        list +=
            std::format("{}{{\"frame\":{},\"name\":{}}}", list.empty() ? "" : ",", ev.frame, jstr(ev.name));
    }
    run(e, "model.clip.set",
        std::format("{{\"model\":{},\"clip\":{},\"events\":[{}]}}", e.models.active()->id, c.id, list));
}

// Clip choice, playback and settings of the clip.
void Editor::timeline_bar(VfEngine& e) {
    model::Document* d = e.models.active();
    const u32 doc = d->id;
    const Clip* c = d->model.rig.find_clip(d->clip);
    const f32 unit = ImGui::GetFontSize();
    ImGui::SetNextItemWidth(unit * 9);
    if (ImGui::BeginCombo("##clip", c ? c->name.c_str() : tr("(no clip)"))) {
        u32 choice = d->clip;
        if (ImGui::Selectable(tr("(no clip)"), choice == 0)) {
            choice = 0;
        }
        for (const Clip& o : d->model.rig.clips) {
            if (ImGui::Selectable(std::format("{}##{}", o.name, o.id).c_str(), o.id == choice)) {
                choice = o.id;
            }
        }
        if (choice != d->clip) {
            run(e, "view.timeline", std::format("{{\"clip\":{}}}", choice));
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::Button("+##clip")) {
        std::string name = "clip";
        for (u32 n = 1; d->model.rig.find_clip(name); ++n) {
            name = std::format("clip.{:03}", n);
        }
        run(e, "model.clip.add", std::format("{{\"model\":{},\"name\":\"{}\"}}", doc, name));
    }
    tip(tr("New clip"), Action::None, "model.clip.add");
    c = d->model.rig.find_clip(d->clip);
    if (!c) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", tr("Press + to add an animation clip"));
        return;
    }
    ImGui::SameLine();
    if (ImGui::Button(std::format("{}##clip", tr("Duplicate")).c_str())) {
        std::string name;
        for (u32 n = 1; name.empty() || d->model.rig.find_clip(name); ++n) {
            name = std::format("{}.{:03}", c->name, n);
        }
        run(e, "model.clip.add",
            std::format("{{\"model\":{},\"name\":{},\"from\":{}}}", doc, jstr(name), c->id));
    }
    ImGui::SameLine();
    if (ImGui::Button(std::format("{}##clip", tr("Delete")).c_str())) {
        run(e, "model.clip.remove", std::format("{{\"model\":{},\"clip\":{}}}", doc, c->id));
        return;
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("Mirror..."))) {
        open_command_form(e, "model.clip.mirror");
    }
    tip(tr("The other side repeats the keys: half the length later for the other leg of a walk"),
        Action::None, "model.clip.mirror");
    ImGui::SameLine();
    if (ImGui::Button(tr(e.view.playing ? "Stop" : "Play"), {unit * 4, 0})) {
        toggle_play(e);
    }
    tip(nullptr, Action::PlayStop);
    // After any command the clip is looked up again: it may have moved in memory.
    auto set = [&](const std::string& field) {
        run(e, "model.clip.set", std::format("{{\"model\":{},\"clip\":{},{}}}", doc, d->clip, field));
        c = d->model.rig.find_clip(d->clip);
    };
    ImGui::SameLine();
    f32 frame = d->frame;
    ImGui::SetNextItemWidth(unit * 4);
    if (ImGui::DragFloat(tr("Frame"), &frame, 0.2f, 0, static_cast<f32>(c->length), "%.0f",
                         ImGuiSliderFlags_AlwaysClamp)) {
        show_frame(e, std::round(frame));
    }
    ImGui::SameLine();
    int length = c->length;
    ImGui::SetNextItemWidth(unit * 4);
    if (ImGui::InputInt(tr("Length"), &length, 0, 0, ImGuiInputTextFlags_EnterReturnsTrue) &&
        length != c->length) {
        set(std::format("\"length\":{}", std::clamp(length, 1, model::kMaxFrame)));
    }
    ImGui::SameLine();
    f32 fps = c->fps;
    ImGui::SetNextItemWidth(unit * 3);
    if (ImGui::InputFloat(tr("FPS"), &fps, 0, 0, "%.0f", ImGuiInputTextFlags_EnterReturnsTrue) &&
        fps != c->fps) {
        set(std::format("\"fps\":{}", std::clamp(fps, 1.0f, 240.0f)));
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(unit * 6);
    if (ImGui::BeginCombo("##loop", tr(kLoopLabels[static_cast<usize>(c->loop)]))) {
        for (usize i = 0; i < 3; ++i) {
            const auto l = static_cast<model::Loop>(i);
            if (ImGui::Selectable(tr(kLoopLabels[i]), c->loop == l) && c->loop != l) {
                set(std::format("\"loop\":\"{}\"", model::loop_name(l)));
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    char name[128];
    std::snprintf(name, sizeof(name), "%s", c->name.c_str());
    ImGui::SetNextItemWidth(unit * 7);
    if (ImGui::InputText("##clip_name", name, sizeof(name), ImGuiInputTextFlags_EnterReturnsTrue) &&
        name[0] && c->name != name) {
        set(std::format("\"name\":{}", jstr(name)));
    }
    tip(tr("Name"));
    ImGui::SameLine();
    int onion = e.view.onion_before;
    ImGui::SetNextItemWidth(unit * 4);
    if (ImGui::SliderInt(tr("Onion Skin"), &onion, 0, 8)) {
        run(e, "view.timeline", std::format("{{\"onion\":[{},{}]}}", onion, onion));
    }
    tip(tr("Ghosts of nearby frames: red before, green after"), Action::None, "view.timeline");
    ImGui::SameLine();
    ImGui::Checkbox(tr("Curves"), &m_tl_curves);
    tip(tr("The graph of one channel of the active bone"));
    if (m_tl_curves) {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(unit * 7);
        if (ImGui::BeginCombo("##channel", tr(kChannelLabels[m_tl_channel]))) {
            for (i32 i = 0; i < 3; ++i) {
                if (ImGui::Selectable(tr(kChannelLabels[i]), i == m_tl_channel)) {
                    m_tl_channel = i;
                }
            }
            ImGui::EndCombo();
        }
    }
}

void Editor::key_menu(VfEngine& e, const Clip& c) {
    if (!ImGui::BeginPopup("##key_menu")) {
        return;
    }
    const u32 doc = e.models.active()->id;
    for (usize i = 0; i < 4; ++i) {
        if (!ImGui::MenuItem(tr(kInterpLabels[i]))) {
            continue;
        }
        std::string keys;
        for (const TimelineKey& k : m_keys_sel) {
            const Key* old = find_key(c, k);
            if (!old) {
                continue; // keys of parts switch at once
            }
            keys += std::format("{}{{{},\"interp\":\"{}\"", keys.empty() ? "" : ",", key_ref(k),
                                model::interp_name(kInterps[i]));
            if (kInterps[i] == Interp::Bezier && old->interp != Interp::Bezier) {
                const model::Track& t = *c.find_track(k.bone, k.channel);
                const f32 f = static_cast<f32>(k.frame);
                keys += std::format(",\"in\":{},\"out\":{}", vec(slope(c, t, f, -0.01f)),
                                    vec(slope(c, t, f, 0.01f)));
            }
            keys += "}";
        }
        if (!keys.empty()) {
            run(e, "model.key.set",
                std::format("{{\"model\":{},\"clip\":{},\"keys\":[{}]}}", doc, c.id, keys));
        }
        ImGui::EndPopup();
        return;
    }
    ImGui::Separator();
    if (ImGui::MenuItem(tr("Delete Keys"), key_hint(Action::DeleteBone))) {
        delete_keys(e);
    }
    ImGui::EndPopup();
}

void Editor::event_menu(VfEngine& e, const Clip& c) {
    if (!ImGui::BeginPopup("##event_menu")) {
        return;
    }
    if (m_tl_event >= c.events.size()) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    std::vector<model::ClipEvent> events = c.events;
    ImGui::TextDisabled("%s", tr("Event for the game"));
    if (ImGui::InputText("##event", m_event_name, sizeof(m_event_name),
                         ImGuiInputTextFlags_EnterReturnsTrue) &&
        m_event_name[0]) {
        events[m_tl_event].name = m_event_name;
        send_events(e, c, events);
        ImGui::CloseCurrentPopup();
    } else if (ImGui::MenuItem(tr("Delete"))) {
        events.erase(events.begin() + static_cast<std::ptrdiff_t>(m_tl_event));
        send_events(e, c, events);
    }
    ImGui::EndPopup();
}

void Editor::timeline(VfEngine& e) {
    model::Document* d = e.models.active();
    m_tl_hovered = false;
    if (!ImGui::Begin(m_title_timeline.c_str(), &m_show_timeline,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse) ||
        !d) {
        ImGui::End();
        return;
    }
    timeline_bar(e);
    const Clip* clip = d->model.rig.find_clip(d->clip);
    if (!clip) {
        m_keys_sel.clear();
        m_tl_drag = TimelineDrag::None;
        ImGui::End();
        return;
    }
    if (m_tl_doc != d->id || m_tl_clip != clip->id) {
        m_tl_doc = d->id;
        m_tl_clip = clip->id;
        m_tl_zoom = 0; // fit
        m_tl_scroll = 0;
        m_keys_sel.clear();
        m_tl_drag = TimelineDrag::None;
    }
    std::erase_if(m_keys_sel, [&](const TimelineKey& k) { return !exists(*clip, k); });

    // ---- layout ----
    const ImGuiIO& io = ImGui::GetIO();
    const f32 unit = ImGui::GetFontSize(), row_h = unit * 1.35f, head_h = unit * 1.4f;
    const ImVec2 lo = ImGui::GetCursorScreenPos();
    ImVec2 size = ImGui::GetContentRegionAvail();
    size.x = std::max(size.x, unit * 16);
    size.y = std::max(size.y, head_h + row_h * 2);
    const ImVec2 hi{lo.x + size.x, lo.y + size.y};
    const f32 x0 = lo.x + unit * 11; // names to the left
    if (m_tl_zoom <= 0) {
        m_tl_zoom = std::max(0.02f, (hi.x - x0 - unit * 2) / static_cast<f32>(clip->length));
        m_tl_start = -unit * 0.7f / m_tl_zoom;
    }
    auto x_of = [&](f32 frame) { return x0 + (frame - m_tl_start) * m_tl_zoom; };
    auto frame_of = [&](f32 x) { return (x - x0) / m_tl_zoom + m_tl_start; };

    struct Row {
        std::string name;
        TimelineKey key; // of the track; frame unused
    };
    std::vector<Row> rows;
    u32 bone = active_bone(e);
    if (bone == 0 && m_tl_curves && !clip->tracks.empty()) { // the graph always has something to show
        bone = clip->tracks[0].bone;
    }
    if (!m_tl_curves) {
        for (const model::Track& t : clip->tracks) {
            const model::Bone* b = d->model.rig.find_bone(t.bone);
            rows.push_back({std::format("{} · {}", b ? b->name : "?",
                                        std::string(tr(kChannelLabels[static_cast<usize>(t.channel)]))),
                            {t.bone, 0, t.channel, 0}});
        }
        for (const model::VisibleTrack& t : clip->visible) {
            const model::Part* p = d->model.find_part(t.part);
            rows.push_back({std::format("{} · {}", p ? p->name : "?", tr("visible")),
                            {0, t.part, Channel::Location, 0}});
        }
    }
    const f32 body = lo.y + head_h + row_h; // under the frames and the events
    const f32 max_scroll = std::max(0.0f, static_cast<f32>(rows.size()) * row_h - (hi.y - body));
    m_tl_scroll = std::clamp(m_tl_scroll, 0.0f, max_scroll);
    auto y_of = [&](usize row) { return body + (static_cast<f32>(row) + 0.5f) * row_h - m_tl_scroll; };

    ImGui::InvisibleButton("##canvas", size,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const bool hovered = ImGui::IsItemHovered();
    m_tl_hovered = hovered;
    const ImVec2 mouse = io.MousePos;
    const f32 mouse_frame = frame_of(mouse.x);
    if (hovered && io.MouseWheel != 0) {
        if (io.KeyShift) {
            m_tl_scroll = std::clamp(m_tl_scroll - io.MouseWheel * row_h * 2, 0.0f, max_scroll);
        } else {
            m_tl_zoom = std::clamp(m_tl_zoom * std::pow(1.2f, io.MouseWheel), 0.02f, 200.0f);
            m_tl_start = mouse_frame - (mouse.x - x0) / m_tl_zoom;
        }
    }
    if (hovered && ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0)) {
        m_tl_start -= io.MouseDelta.x / m_tl_zoom;
        m_tl_scroll = std::clamp(m_tl_scroll - io.MouseDelta.y, 0.0f, max_scroll);
    }

    // ---- the graph: one channel of the active bone, with the drag under way applied ----
    const Channel channel = static_cast<Channel>(m_tl_channel);
    Clip preview;
    model::Track* graph = nullptr;
    if (m_tl_curves && clip->find_track(bone, channel)) {
        preview = *clip;
        if (m_tl_drag == TimelineDrag::Value) {
            preview.remove_key(bone, channel, m_tl_grab.frame);
            preview.set_key(bone, channel, m_tl_key);
        }
        graph = preview.find_track(bone, channel);
    }
    const bool loop = clip->loop == model::Loop::Loop;
    if (graph && m_tl_drag != TimelineDrag::Value) { // the scale holds still during a drag
        f32 a = 1e30f, b = -1e30f;
        for (i32 i = 0; i <= 200; ++i) {
            for (const f32 v :
                 model::sample(*graph, static_cast<f32>(clip->length * i) / 200.0f, loop, clip->length)) {
                a = std::min(a, v);
                b = std::max(b, v);
            }
        }
        const f32 pad = std::max((b - a) * 0.15f, channel == Channel::Scale ? 0.1f : 1.0f);
        m_tl_low = a - pad;
        m_tl_high = b + pad;
    }
    const f32 value_px = (hi.y - body) / std::max(1e-6f, m_tl_high - m_tl_low);
    auto y_value = [&](f32 v) { return hi.y - (v - m_tl_low) * value_px; };
    // Handles are drawn a third of the way to the neighbouring key.
    auto handle_length = [&](usize i, bool out) {
        const auto& k = graph->keys;
        const f32 gap = out ? (i + 1 < k.size() ? static_cast<f32>(k[i + 1].frame - k[i].frame) : 6.0f)
                            : (i > 0 ? static_cast<f32>(k[i].frame - k[i - 1].frame) : 6.0f);
        return gap / 3.0f;
    };

    // ---- what is under the mouse ----
    const bool in_head = mouse.y < lo.y + head_h, in_events = !in_head && mouse.y < body;
    const f32 grab = unit * 0.5f;
    usize hot_event = clip->events.size();
    TimelineKey hot{};
    bool has_hot = false;
    i32 hot_component = 0, hot_handle = 0; // -1 the handle before the key, 1 after
    if (hovered && mouse.x >= x0 - grab) {
        if (in_events) {
            for (usize i = 0; i < clip->events.size(); ++i) {
                if (std::abs(x_of(static_cast<f32>(clip->events[i].frame)) - mouse.x) <= grab) {
                    hot_event = i;
                }
            }
        } else if (!in_head && graph) {
            for (usize i = 0; i < graph->keys.size(); ++i) {
                const Key& k = graph->keys[i];
                for (i32 a = 0; a < 3; ++a) {
                    const f32 v = k.value[static_cast<usize>(a)];
                    for (const i32 side : {-1, 1, 0}) {
                        if (side != 0 && k.interp != Interp::Bezier) {
                            continue;
                        }
                        const f32 w = side == 0 ? 0 : handle_length(i, side > 0) * static_cast<f32>(side);
                        const f32 s = side == 0  ? 0
                                      : side > 0 ? k.out[static_cast<usize>(a)]
                                                 : k.in[static_cast<usize>(a)];
                        if (std::hypot(x_of(static_cast<f32>(k.frame) + w) - mouse.x,
                                       y_value(v + s * w) - mouse.y) <= grab) {
                            hot = {bone, 0, channel, k.frame};
                            has_hot = true;
                            hot_component = a;
                            hot_handle = side;
                        }
                    }
                }
            }
        } else if (!in_head) {
            const f32 r = std::floor((mouse.y - body + m_tl_scroll) / row_h);
            if (r >= 0 && r < static_cast<f32>(rows.size())) {
                hot = rows[static_cast<usize>(r)].key;
                f32 best = grab;
                auto look = [&](i32 frame) {
                    const f32 dist = std::abs(x_of(static_cast<f32>(frame)) - mouse.x);
                    if (dist <= best) {
                        best = dist;
                        hot.frame = frame;
                        has_hot = true;
                    }
                };
                if (const model::Track* t =
                        hot.part == 0 ? clip->find_track(hot.bone, hot.channel) : nullptr) {
                    for (const Key& k : t->keys) {
                        look(k.frame);
                    }
                }
                for (const model::VisibleTrack& t : clip->visible) {
                    for (const model::VisibleKey& k : t.keys) {
                        if (hot.part == t.part) {
                            look(k.frame);
                        }
                    }
                }
            }
        }
    }
    auto selected = [&](const TimelineKey& k) {
        return std::find(m_keys_sel.begin(), m_keys_sel.end(), k) != m_keys_sel.end();
    };

    // ---- presses ----
    bool open_keys = false, open_event = false;
    if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && in_events &&
        hot_event >= clip->events.size() && mouse.x >= x0) {
        std::vector<model::ClipEvent> events = clip->events;
        events.push_back({std::clamp(static_cast<i32>(std::lround(mouse_frame)), 0, clip->length), "event"});
        send_events(e, *clip, events);
        clip = d->model.rig.find_clip(m_tl_clip);
    } else if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        m_tl_x = mouse.x;
        m_tl_y = mouse.y;
        if (in_head || (in_events && hot_event >= clip->events.size())) {
            m_tl_drag = TimelineDrag::Scrub;
        } else if (in_events) {
            m_tl_drag = TimelineDrag::Event;
            m_tl_event = hot_event;
        } else if (has_hot) {
            if (io.KeyShift) {
                if (std::erase(m_keys_sel, hot) == 0) {
                    m_keys_sel.push_back(hot);
                }
            } else if (!selected(hot)) {
                m_keys_sel = {hot};
            }
            if (hot.bone != 0) {
                select_bone(e, hot.bone, false);
            }
            m_tl_drag = graph ? TimelineDrag::Value : TimelineDrag::Keys;
            m_tl_grab = hot;
            m_tl_component = hot_component;
            m_tl_handle = hot_handle;
            if (graph) {
                m_tl_key = *find_key(*clip, hot);
            }
        } else {
            m_tl_drag = TimelineDrag::Box;
            if (!io.KeyShift) {
                m_keys_sel.clear();
            }
        }
    } else if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        if (in_events && hot_event < clip->events.size()) {
            m_tl_event = hot_event;
            std::snprintf(m_event_name, sizeof(m_event_name), "%s", clip->events[hot_event].name.c_str());
            open_event = true;
        } else if (has_hot) {
            if (!selected(hot)) {
                m_keys_sel = {hot};
            }
            open_keys = true;
        }
    }

    // ---- drags ----
    const bool down = ImGui::IsMouseDown(ImGuiMouseButton_Left);
    const bool moved = std::hypot(mouse.x - m_tl_x, mouse.y - m_tl_y) > 3;
    i32 shift = m_tl_drag == TimelineDrag::Keys || m_tl_drag == TimelineDrag::Event
                    ? static_cast<i32>(std::lround((mouse.x - m_tl_x) / m_tl_zoom))
                    : 0;
    if (m_tl_drag == TimelineDrag::Keys) {
        for (const TimelineKey& k : m_keys_sel) {
            shift = std::max(shift, -k.frame); // nothing goes before the start
        }
    }
    if (m_tl_drag == TimelineDrag::Scrub) {
        show_frame(e, std::clamp(std::round(mouse_frame), 0.0f, static_cast<f32>(clip->length)));
    } else if (m_tl_drag == TimelineDrag::Value && moved) {
        const Key* start = find_key(*clip, m_tl_grab);
        const usize a = static_cast<usize>(m_tl_component);
        if (!start) {
            m_tl_drag = TimelineDrag::None;
        } else if (m_tl_handle == 0) {
            m_tl_key = *start;
            const f32 dv = (m_tl_y - mouse.y) / value_px;
            const f32 step = channel == Channel::Rotation   ? 1.0f
                             : channel == Channel::Location ? 0.1f
                                                            : 0.01f;
            m_tl_key.value[a] = std::round((start->value[a] + dv) / step) * step;
            if (channel == Channel::Scale) {
                m_tl_key.value[a] = std::clamp(m_tl_key.value[a], model::kMinPoseScale, model::kMaxPoseScale);
            }
            m_tl_key.frame =
                std::max(0, start->frame + static_cast<i32>(std::lround((mouse.x - m_tl_x) / m_tl_zoom)));
        } else {
            const f32 df = mouse_frame - static_cast<f32>(start->frame);
            const f32 side = static_cast<f32>(m_tl_handle);
            if (df * side > 0.1f) {
                const f32 v = m_tl_low + (hi.y - mouse.y) / value_px;
                const f32 s = (v - start->value[a]) / df;
                m_tl_key = *start;
                if (m_tl_handle > 0 || !io.KeyAlt) { // Alt breaks the tangent in two
                    m_tl_key.out[a] = s;
                }
                if (m_tl_handle < 0 || !io.KeyAlt) {
                    m_tl_key.in[a] = s;
                }
            }
        }
    }
    if (!down && m_tl_drag != TimelineDrag::None) {
        const TimelineDrag drag = m_tl_drag;
        m_tl_drag = TimelineDrag::None;
        if (drag == TimelineDrag::Keys && shift != 0) {
            std::string keys;
            for (const TimelineKey& k : m_keys_sel) {
                keys += std::format("{}{{{}}}", keys.empty() ? "" : ",", key_ref(k));
            }
            if (run(e, "model.key.move",
                    std::format("{{\"model\":{},\"clip\":{},\"shift\":{},\"copy\":{},\"keys\":[{}]}}", d->id,
                                clip->id, shift, io.KeyAlt ? "true" : "false", keys))) {
                for (TimelineKey& k : m_keys_sel) {
                    k.frame += shift;
                }
            }
        } else if (drag == TimelineDrag::Event && shift != 0 && m_tl_event < clip->events.size()) {
            std::vector<model::ClipEvent> events = clip->events;
            events[m_tl_event].frame = std::clamp(events[m_tl_event].frame + shift, 0, clip->length);
            send_events(e, *clip, events);
        } else if (drag == TimelineDrag::Value) {
            const Key* start = find_key(*clip, m_tl_grab);
            if (start && !(*start == m_tl_key)) {
                const u32 doc = d->id, id = clip->id;
                run(e, "model.history.begin_group",
                    std::format("{{\"model\":{},\"label\":\"model.key.set\"}}", doc));
                if (m_tl_key.frame != start->frame) {
                    run(e, "model.key.move",
                        std::format("{{\"model\":{},\"clip\":{},\"shift\":{},\"keys\":[{{{}}}]}}", doc, id,
                                    m_tl_key.frame - m_tl_grab.frame, key_ref(m_tl_grab)));
                    m_tl_grab.frame = m_tl_key.frame;
                }
                run(e, "model.key.set",
                    std::format(
                        "{{\"model\":{},\"clip\":{},\"keys\":[{{{},\"value\":{},\"in\":{},\"out\":{}}}]}}",
                        doc, id, key_ref(m_tl_grab), vec(m_tl_key.value), vec(m_tl_key.in),
                        vec(m_tl_key.out)));
                run(e, "model.history.end_group", std::format("{{\"model\":{}}}", doc));
                m_keys_sel = {m_tl_grab};
            }
        } else if (drag == TimelineDrag::Box && moved) {
            const f32 ax = std::min(m_tl_x, mouse.x), bx = std::max(m_tl_x, mouse.x);
            const f32 ay = std::min(m_tl_y, mouse.y), by = std::max(m_tl_y, mouse.y);
            auto take = [&](TimelineKey k, i32 frame, f32 y) {
                const f32 x = x_of(static_cast<f32>(frame));
                k.frame = frame;
                if (x >= ax && x <= bx && y >= ay && y <= by && !selected(k)) {
                    m_keys_sel.push_back(k);
                }
            };
            for (usize i = 0; i < rows.size(); ++i) {
                const TimelineKey& r = rows[i].key;
                if (const model::Track* t = r.part == 0 ? clip->find_track(r.bone, r.channel) : nullptr) {
                    for (const Key& k : t->keys) {
                        take(r, k.frame, y_of(i));
                    }
                }
                for (const model::VisibleTrack& t : clip->visible) {
                    for (const model::VisibleKey& k : t.keys) {
                        if (r.part == t.part) {
                            take(r, k.frame, y_of(i));
                        }
                    }
                }
            }
            if (graph) {
                for (const Key& k : graph->keys) {
                    for (const f32 v : k.value) {
                        take({bone, 0, channel, 0}, k.frame, y_value(v));
                    }
                }
            }
        }
        clip = d->model.rig.find_clip(m_tl_clip);
        graph = nullptr; // the preview is out of date: drawn again next frame
        shift = 0;
    }

    // ---- drawing ----
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 text = ImGui::GetColorU32(ImGuiCol_Text), dim = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const ImU32 line = (dim & 0x00FFFFFFu) | 0x38000000u;
    dl->PushClipRect(lo, hi, true);
    dl->AddRectFilled(lo, hi, ImGui::GetColorU32(ImGuiCol_FrameBg, 0.5f));
    dl->AddRectFilled({x0, lo.y}, {hi.x, lo.y + head_h}, ImGui::GetColorU32(ImGuiCol_FrameBg));
    dl->PushClipRect({x0 - grab, lo.y}, hi, true);
    const f32 step = nice_step(unit * 3 / m_tl_zoom);
    for (f32 f = std::max(0.0f, std::ceil(m_tl_start / step) * step); x_of(f) < hi.x; f += step) {
        dl->AddLine({x_of(f), lo.y + head_h}, {x_of(f), hi.y}, line);
        dl->AddText({x_of(f) + 3, lo.y + 2}, dim, std::format("{:.0f}", f).c_str());
    }
    for (const f32 f : {0.0f, static_cast<f32>(clip->length)}) { // outside the clip: darker
        const f32 x = x_of(f);
        dl->AddRectFilled({f == 0 ? x0 - grab : x, lo.y}, {f == 0 ? x : hi.x, hi.y}, IM_COL32(0, 0, 0, 70));
        dl->AddLine({x, lo.y}, {x, hi.y}, dim);
    }
    dl->AddLine({x0, body}, {hi.x, body}, line);
    for (usize i = 0; i < clip->events.size(); ++i) {
        const model::ClipEvent& ev = clip->events[i];
        const f32 x = x_of(
            static_cast<f32>(ev.frame + (m_tl_drag == TimelineDrag::Event && i == m_tl_event ? shift : 0)));
        const f32 y = lo.y + head_h + row_h * 0.5f;
        const ImU32 color = i == hot_event ? kKeySelected : IM_COL32(120, 200, 255, 255);
        dl->AddTriangleFilled({x - unit * 0.35f, y - unit * 0.35f}, {x + unit * 0.35f, y - unit * 0.35f},
                              {x, y + unit * 0.4f}, color);
        dl->AddText({x + unit * 0.45f, y - unit * 0.5f}, color, ev.name.c_str());
    }
    dl->PushClipRect({x0 - grab, body}, hi, true);
    for (usize i = 0; i < rows.size(); ++i) {
        const TimelineKey& r = rows[i].key;
        const f32 y = y_of(i);
        if (r.bone != 0 && r.bone == bone) {
            dl->AddRectFilled({x0, y - row_h / 2}, {hi.x, y + row_h / 2}, IM_COL32(255, 180, 60, 18));
        }
        auto draw = [&](i32 frame, ImU32 color) {
            TimelineKey k = r;
            k.frame = frame;
            const bool on = selected(k);
            diamond(dl,
                    {x_of(static_cast<f32>(frame + (on && m_tl_drag == TimelineDrag::Keys ? shift : 0))), y},
                    unit * 0.36f, on ? kKeySelected : color);
        };
        if (const model::Track* t = r.part == 0 ? clip->find_track(r.bone, r.channel) : nullptr) {
            for (const Key& k : t->keys) {
                draw(k.frame, kKeyColor);
            }
        }
        for (const model::VisibleTrack& t : clip->visible) {
            for (const model::VisibleKey& k : t.keys) {
                if (r.part == t.part) {
                    draw(k.frame, k.visible ? IM_COL32(130, 220, 130, 255) : IM_COL32(110, 110, 115, 255));
                }
            }
        }
    }
    if (graph) {
        for (usize a = 0; a < 3; ++a) {
            std::vector<ImVec2> pts;
            for (f32 x = x0; x <= hi.x + 2; x += 2) {
                pts.push_back({x, y_value(model::sample(*graph, frame_of(x), loop, clip->length)[a])});
            }
            dl->AddPolyline(pts.data(), static_cast<int>(pts.size()), kComponentColors[a], 1.5f);
            for (usize i = 0; i < graph->keys.size(); ++i) {
                const Key& k = graph->keys[i];
                const f32 f = static_cast<f32>(k.frame);
                const ImVec2 at{x_of(f), y_value(k.value[a])};
                if (k.interp == Interp::Bezier) {
                    for (const bool out : {false, true}) {
                        const f32 w = handle_length(i, out) * (out ? 1.0f : -1.0f);
                        const ImVec2 h{x_of(f + w), y_value(k.value[a] + (out ? k.out[a] : k.in[a]) * w)};
                        dl->AddLine(at, h, kComponentColors[a]);
                        dl->AddCircleFilled(h, unit * 0.22f, kComponentColors[a]);
                    }
                }
                diamond(dl, at, unit * 0.32f,
                        selected({bone, 0, channel, k.frame}) ? kKeySelected : kKeyColor);
            }
        }
    } else if (m_tl_curves && m_tl_drag == TimelineDrag::None && !clip->find_track(bone, channel)) {
        dl->AddText({x0 + unit, body + unit}, dim, tr("Select a bone that has keys in this channel"));
    }
    dl->PopClipRect();
    if (m_tl_drag == TimelineDrag::Box && moved) {
        dl->AddRectFilled({m_tl_x, m_tl_y}, mouse, IM_COL32(255, 180, 60, 40));
        dl->AddRect({m_tl_x, m_tl_y}, mouse, kKeySelected);
    }
    const f32 now = x_of(d->frame);
    dl->AddLine({now, lo.y}, {now, hi.y}, IM_COL32(90, 170, 255, 255), 2);
    dl->PopClipRect();
    // Names of the rows (or the values of the graph).
    dl->AddText({lo.x + 4, lo.y + head_h + 2}, dim, tr("Events"));
    dl->PushClipRect({lo.x, body}, {x0 - grab, hi.y}, true);
    for (usize i = 0; i < rows.size(); ++i) {
        const std::string& n = rows[i].name; // "Scale##pose": the part after ## is an ImGui id
        dl->AddText({lo.x + 4, y_of(i) - unit * 0.5f},
                    rows[i].key.bone == bone && bone != 0 ? kKeySelected : text, n.data(),
                    n.data() + std::min(n.size(), n.find("##")));
    }
    if (m_tl_curves) {
        const f32 vstep = std::max(channel == Channel::Scale ? 0.1f : 1.0f, nice_step(unit * 2 / value_px));
        for (f32 v = std::ceil(m_tl_low / vstep) * vstep; v <= m_tl_high; v += vstep) {
            dl->AddText({x0 - unit * 4, y_value(v) - unit * 0.5f}, dim,
                        std::format("{:.4g}", v + 0.0f).c_str());
        }
    }
    dl->PopClipRect();
    dl->PopClipRect();
    if (open_keys) {
        ImGui::OpenPopup("##key_menu");
    }
    if (open_event) {
        ImGui::OpenPopup("##event_menu");
    }
    key_menu(e, *clip);
    if (const Clip* c = d->model.rig.find_clip(m_tl_clip)) {
        event_menu(e, *c);
    }
    ImGui::End();
}

} // namespace vf::editor
