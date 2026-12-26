#include "ui/game_ui.h"

#include "vf/vf_api.h"

#include "core/json.h"
#include "core/log.h"
#include "core/strings.h"
#include "platform/platform.h"
#include "platform/window.h"
#include "reflect/reflect.h"
#include "ui/game_ui_render.h"

#include <RmlUi/Core.h>
#include <RmlUi/Core/DataVariable.h>
#include <RmlUi/Core/Elements/ElementFormControl.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <embed/noto_sans.h>
#include <format>
#include <map>

namespace vf::ui {
namespace {

constexpr usize kMaxFile = usize{4} << 20, kMaxItems = 1024;
constexpr f32 kDesignHeight = 720; // 1dp is a pixel at this height

template <class T> T load(const void* p) {
    T v;
    std::memcpy(&v, p, sizeof(T));
    return v;
}

// One value of a struct with a schema.
class Scalar final : public Rml::VariableDefinition {
  public:
    explicit Scalar(u32 type) : VariableDefinition(Rml::DataVariableType::Scalar), m_type(type) {}
    bool Get(void* p, Rml::Variant& out) override {
        switch (m_type) {
        case VF_FIELD_BOOL:
            out = load<u8>(p) != 0;
            return true;
        case VF_FIELD_U8:
            out = static_cast<int>(load<u8>(p));
            return true;
        case VF_FIELD_U16:
            out = static_cast<int>(load<u16>(p));
            return true;
        case VF_FIELD_I8:
            out = static_cast<int>(load<i8>(p));
            return true;
        case VF_FIELD_I16:
            out = static_cast<int>(load<i16>(p));
            return true;
        case VF_FIELD_I32:
            out = static_cast<int>(load<i32>(p));
            return true;
        case VF_FIELD_U32:
            out = static_cast<i64>(load<u32>(p));
            return true;
        case VF_FIELD_I64:
        case VF_FIELD_U64:
        case VF_FIELD_TICK:
            out = load<i64>(p);
            return true;
        case VF_FIELD_F32:
            out = load<f32>(p);
            return true;
        case VF_FIELD_F64:
            out = load<f64>(p);
            return true;
        case VF_FIELD_STRING_ID:
            out = Rml::String(strings::get(load<u32>(p)));
            return true;
        default:
            return false; // vectors, boxes, entities: nothing to read on a screen
        }
    }

  private:
    u32 m_type;
};

class Array final : public Rml::VariableDefinition {
  public:
    Array(Rml::VariableDefinition* element, u32 count, u32 bytes)
        : VariableDefinition(Rml::DataVariableType::Array), m_element(element), m_count(count),
          m_bytes(bytes) {}
    int Size(void* /*p*/) override { return static_cast<int>(m_count); }
    Rml::DataVariable Child(void* p, const Rml::DataAddressEntry& at) override {
        if (at.index < 0) {
            return at.name == "size" ? Rml::MakeLiteralIntVariable(static_cast<int>(m_count))
                                     : Rml::DataVariable();
        }
        if (static_cast<u32>(at.index) >= m_count) {
            return {};
        }
        return {m_element, static_cast<u8*>(p) + static_cast<usize>(at.index) * m_bytes};
    }

  private:
    Rml::VariableDefinition* m_element;
    u32 m_count, m_bytes;
};

class Files final : public Rml::FileInterface {
  public:
    Rml::FileHandle Open(const Rml::String& path) override {
        File f;
        std::string error;
        if (!platform::file_read_all(path, &f.text, kMaxFile, &error)) {
            return 0;
        }
        m_open.emplace(++m_last, std::move(f));
        return m_last;
    }
    void Close(Rml::FileHandle file) override { m_open.erase(file); }
    size_t Read(void* buffer, size_t size, Rml::FileHandle file) override {
        File& f = m_open.at(file);
        const usize n = std::min(size, f.text.size() - f.at);
        std::memcpy(buffer, f.text.data() + f.at, n);
        f.at += n;
        return n;
    }
    bool Seek(Rml::FileHandle file, long offset, int origin) override {
        File& f = m_open.at(file);
        const i64 to =
            offset + (origin == SEEK_SET ? 0 : static_cast<i64>(origin == SEEK_CUR ? f.at : f.text.size()));
        if (to < 0 || to > static_cast<i64>(f.text.size())) {
            return false;
        }
        f.at = static_cast<usize>(to);
        return true;
    }
    size_t Tell(Rml::FileHandle file) override { return m_open.at(file).at; }

  private:
    struct File {
        std::string text;
        usize at = 0;
    };
    std::map<Rml::FileHandle, File> m_open;
    Rml::FileHandle m_last = 0;
};

class System final : public Rml::SystemInterface {
  public:
    double GetElapsedTime() override { return static_cast<double>(platform::now_ns() - m_start) / 1e9; }
    void JoinPath(Rml::String& out, const Rml::String& document, const Rml::String& path) override {
        if (path.starts_with("model:") || path.starts_with("save:")) {
            out = path;
        } else {
            SystemInterface::JoinPath(out, document, path);
        }
    }
    bool LogMessage(Rml::Log::Type type, const Rml::String& message) override {
        if (type == Rml::Log::LT_ERROR || type == Rml::Log::LT_ASSERT || type == Rml::Log::LT_WARNING) {
            if (complaints) {
                complaints->push_back(message);
            } else {
                VF_WARN("ui", "{}", message);
            }
        }
        return true;
    }
    void SetClipboardText(const Rml::String& text) override { platform::set_clipboard_text(text); }
    void GetClipboardText(Rml::String& text) override { text = platform::clipboard_text(); }
    std::vector<std::string>* complaints = nullptr; // while a file is read

  private:
    u64 m_start = platform::now_ns();
};

int modifiers(bool shift, bool ctrl, bool alt) {
    return (shift ? Rml::Input::KM_SHIFT : 0) | (ctrl ? Rml::Input::KM_CTRL : 0) |
           (alt ? Rml::Input::KM_ALT : 0);
}

void write_value(JsonWriter& out, const Rml::Variant& v) {
    switch (v.GetType()) {
    case Rml::Variant::BOOL:
        out.boolean(v.Get<bool>());
        break;
    case Rml::Variant::FLOAT:
    case Rml::Variant::DOUBLE: { // every number of an expression is one of these
        const f64 x = v.Get<f64>();
        if (x == static_cast<f64>(static_cast<i64>(x))) {
            out.i64(static_cast<i64>(x));
        } else {
            out.f64(x);
        }
        break;
    }
    case Rml::Variant::STRING:
        out.string(v.Get<Rml::String>());
        break;
    default:
        out.i64(v.Get<i64>());
        break;
    }
}

} // namespace

struct GameUi::Impl final : Rml::EventListener {
    struct Model {
        const reflect::TypeInfo* type;
        const u8* data;
        std::vector<u8> seen;
        Rml::DataModelHandle handle;
    };
    struct Screen {
        std::string name;
        Rml::ElementDocument* document;
    };
    UiRenderer renderer;
    Files files;
    System system;
    Rml::Context* context = nullptr;
    std::vector<std::unique_ptr<Rml::VariableDefinition>> definitions;
    std::vector<Model> models;
    std::vector<Screen> screens;
    std::vector<UiCommand> commands;
    KeysText keys = nullptr;
    void* user = nullptr;
    Rml::Vector2f mouse;
    bool inside = false, moved = false; // the mouse: over the screens, to be told again
    bool held[3] = {};

    // run_held(button, 'game.do', ...): only while that button is down, for things drawn over with the mouse.
    void run_held(const Rml::VariantList& a) {
        const int button = a.empty() ? -1 : a[0].Get<int>(-1);
        if (button < 0 || button > 2) {
            VF_WARN("ui", "run_held() takes a button, 0..2, and then what run() takes");
        } else if (held[button]) {
            run(Rml::VariantList(a.begin() + 1, a.end()));
        }
    }

    // <body sound="game:click">, or nearer to the element: what a click on anything that listens to it
    // sounds like; sound="" is silence.
    void ProcessEvent(Rml::Event& event) override {
        bool listens = false;
        for (Rml::Element* e = event.GetTargetElement(); e; e = e->GetParentNode()) {
            listens =
                listens || e->HasAttribute("data-event-click") || e->HasAttribute("data-event-mousedown");
            if (!listens || !e->HasAttribute("sound")) {
                continue;
            }
            if (const Rml::String sound = e->GetAttribute<Rml::String>("sound", ""); !sound.empty()) {
                JsonWriter json;
                json.begin_object();
                json.key("sound");
                json.string(sound);
                json.end_object();
                commands.push_back({"audio.play", json.str()});
            }
            return;
        }
    }

    void run(const Rml::VariantList& a) {
        if (a.empty() || a.size() % 2 == 0) {
            VF_WARN("ui", "run() takes a command and then names with values: run('game.do', 'slot', i)");
            return;
        }
        JsonWriter json;
        json.begin_object();
        for (usize i = 1; i + 1 < a.size(); i += 2) {
            json.key(a[i].Get<Rml::String>());
            write_value(json, a[i + 1]);
        }
        json.end_object();
        commands.push_back({a[0].Get<Rml::String>(), json.str()});
    }

    // run_slide(min, max, step, 'game.do', ...): the command gets 'value', the place of the mouse along the
    // element. For mousedown and drag; the element only shows the data, so a late answer never moves it back
    // and forth.
    void run_slide(Rml::Event& event, const Rml::VariantList& a) {
        Rml::Element* e = event.GetCurrentElement();
        const f32 min = a.size() < 4 ? 0.0f : a[0].Get<f32>(0), max = a.size() < 4 ? 0.0f : a[1].Get<f32>(0),
                  step = a.size() < 4 ? 0.0f : a[2].Get<f32>(0);
        if (!e || !(max > min) || !(step > 0)) {
            VF_WARN("ui", "run_slide() takes min, max, step and then what run() takes");
            return;
        }
        const f32 width = e->GetBox().GetSize(Rml::BoxArea::Border).x;
        const f32 at = event.GetParameter<f32>("mouse_x", 0) - e->GetAbsoluteOffset(Rml::BoxArea::Border).x;
        const f32 part = width > 0 ? std::clamp(at / width, 0.0f, 1.0f) : 0.0f;
        Rml::VariantList list(a.begin() + 3, a.end());
        list.emplace_back(Rml::String("value"));
        list.emplace_back(std::min(min + std::round(part * (max - min) / step) * step, max));
        run(list);
    }

    // run_at('game.do', ...): the command gets 'x' and 'y', the place of the mouse from the corner of the
    // element in dp: for maps that are dragged and zoomed.
    void run_at(Rml::Event& event, const Rml::VariantList& a) {
        Rml::Element* e = event.GetCurrentElement();
        const f32 dp = e && e->GetContext() ? e->GetContext()->GetDensityIndependentPixelRatio() : 0.0f;
        if (!(dp > 0) || a.empty()) {
            VF_WARN("ui", "run_at() takes what run() takes");
            return;
        }
        const Rml::Vector2f from = e->GetAbsoluteOffset(Rml::BoxArea::Border);
        Rml::VariantList list(a);
        list.emplace_back(Rml::String("x"));
        list.emplace_back((event.GetParameter<f32>("mouse_x", 0) - from.x) / dp);
        list.emplace_back(Rml::String("y"));
        list.emplace_back((event.GetParameter<f32>("mouse_y", 0) - from.y) / dp);
        run(list);
    }

    Rml::Element* find(std::string_view id) const {
        for (auto it = screens.rbegin(); it != screens.rend(); ++it) {
            Rml::Element* e =
                it->document->IsVisible() ? it->document->GetElementById(Rml::String(id)) : nullptr;
            if (e && e->IsVisible(true)) {
                return e;
            }
        }
        return nullptr;
    }
    // The mouse goes to the middle of the element.
    bool point(std::string_view id, int keys, std::string* error) {
        Rml::Element* e = find(id);
        if (!e) {
            *error = std::format("no visible element '{}', see ui.read", id);
            return false;
        }
        if (reach(e, keys)) {
            return true;
        }
        *error = std::format(
            "'{}' cannot be reached with the mouse: something lies over it, or it is off the screen", id);
        return false;
    }
    bool reach(Rml::Element* e, int keys) {
        const Rml::Vector2f from = e->GetAbsoluteOffset(Rml::BoxArea::Border),
                            size = e->GetBox().GetSize(Rml::BoxArea::Border);
        inside = true;
        // The middle may lie under another element, as the ground behind a window does.
        for (const f32 part : {0.5f, 0.05f, 0.95f}) {
            mouse = from + size * part;
            context->ProcessMouseMove(static_cast<int>(mouse.x), static_cast<int>(mouse.y), keys);
            for (Rml::Element* over = context->GetHoverElement(); over; over = over->GetParentNode()) {
                if (over == e) {
                    return true;
                }
            }
        }
        return false;
    }
    // The text field with the keyboard.
    Rml::ElementFormControl* field() const {
        Rml::Element* e = context ? context->GetFocusElement() : nullptr;
        return e && is_field(e) && e->IsVisible(true) ? rmlui_dynamic_cast<Rml::ElementFormControl*>(e)
                                                      : nullptr;
    }
    static bool is_field(Rml::Element* e) {
        if (e->GetTagName() == "textarea") {
            return true;
        }
        const Rml::String type = e->GetAttribute<Rml::String>("type", "text");
        return e->GetTagName() == "input" && (type == "text" || type == "password");
    }
    void press_enter() {
        Rml::Element* e = field();
        const Rml::String next = e ? e->GetAttribute<Rml::String>("enter", "") : Rml::String();
        if (Rml::Element* button = next.empty() ? nullptr : find(next)) {
            button->Click();
        }
    }
    void list(const Screen& s, Rml::Element* e, std::vector<UiItem>* out) const {
        if (!e->IsVisible() || out->size() >= kMaxItems) {
            return;
        }
        UiItem item;
        for (int i = 0; i < e->GetNumChildren(); ++i) {
            if (const auto* t = rmlui_dynamic_cast<Rml::ElementText*>(e->GetChild(i))) {
                item.text += t->GetText();
            }
        }
        if (is_field(e)) {
            if (const auto* control = rmlui_dynamic_cast<Rml::ElementFormControl*>(e)) {
                item.text = control->GetValue();
                item.field = true;
            }
        }
        const usize from = item.text.find_first_not_of(" \t\r\n");
        item.text = from == std::string::npos
                        ? ""
                        : item.text.substr(from, item.text.find_last_not_of(" \t\r\n") - from + 1);
        if (!e->GetId().empty() || !item.text.empty() || item.field) {
            const Rml::Vector2f at = e->GetAbsoluteOffset(Rml::BoxArea::Border),
                                size = e->GetBox().GetSize(Rml::BoxArea::Border);
            item.screen = s.name;
            item.id = e->GetId();
            item.classes = e->GetClassNames();
            item.x = at.x;
            item.y = at.y;
            item.w = size.x;
            item.h = size.y;
            out->push_back(std::move(item));
        }
        for (int i = 0; i < e->GetNumChildren() && !is_field(e); ++i) {
            list(s, e->GetChild(i), out);
        }
    }
};

GameUi::GameUi() : m(std::make_unique<Impl>()) {
}

GameUi::~GameUi() {
    if (m->context) {
        m->renderer.release_gpu();
        Rml::Shutdown(); // closes the documents and gives the pictures back
        Rml::SetRenderInterface(nullptr);
        Rml::SetFileInterface(nullptr);
        Rml::SetSystemInterface(nullptr);
    }
}

bool GameUi::init(LoadPicture load, KeysText keys, void* user, std::string* error) {
    m->keys = keys;
    m->user = user;
    m->renderer.set_loader(load, user);
    Rml::SetRenderInterface(&m->renderer);
    Rml::SetFileInterface(&m->files);
    Rml::SetSystemInterface(&m->system);
    if (!Rml::Initialise()) {
        *error = "RmlUi does not start";
        return false;
    }
    m->context = Rml::CreateContext("game", {1280, 720});
    const Rml::Span<const Rml::byte> font(reinterpret_cast<const Rml::byte*>(fonts::k_noto_sans),
                                          fonts::k_noto_sans_size);
    if (!m->context || !Rml::LoadFontFace(font, "Noto Sans", Rml::Style::FontStyle::Normal,
                                          Rml::Style::FontWeight::Normal, true)) {
        *error = "RmlUi: no context or font";
        return false;
    }
    m->context->GetRootElement()->AddEventListener(Rml::EventId::Click, m.get());
    return true;
}

bool GameUi::bind(const reflect::TypeInfo& type, const void* data, std::string* error) {
    Rml::DataModelConstructor c = m->context->CreateDataModel(type.name);
    if (!c) {
        *error = std::format("RmlUi: data '{}' cannot be bound", type.name);
        return false;
    }
    for (const reflect::FieldInfo& f : type.fields) {
        Rml::VariableDefinition* d = m->definitions.emplace_back(std::make_unique<Scalar>(f.type)).get();
        if (f.array_len > 1) {
            d = m->definitions.emplace_back(std::make_unique<Array>(d, f.array_len, f.elem_size)).get();
        }
        // Screens only read: Scalar has no Set.
        c.BindCustomDataVariable(f.name, {d, const_cast<u8*>(static_cast<const u8*>(data)) + f.offset});
    }
    c.BindEventCallback("run",
                        [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList& a) { m->run(a); });
    c.BindEventCallback(
        "run_held", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList& a) { m->run_held(a); });
    c.BindEventCallback("run_at", [this](Rml::DataModelHandle, Rml::Event& e, const Rml::VariantList& a) {
        m->run_at(e, a);
    });
    c.BindEventCallback("run_slide", [this](Rml::DataModelHandle, Rml::Event& e, const Rml::VariantList& a) {
        m->run_slide(e, a);
    });
    if (m->models.empty()) { // all models share the functions
        c.RegisterTransformFunc("keys", [this](const Rml::VariantList& a) {
            return Rml::Variant(a.empty() ? Rml::String() : m->keys(m->user, a[0].Get<Rml::String>()));
        });
        c.RegisterTransformFunc("typed", [this](const Rml::VariantList& a) {
            const auto* f =
                a.empty() ? nullptr
                          : rmlui_dynamic_cast<Rml::ElementFormControl*>(m->find(a[0].Get<Rml::String>()));
            return Rml::Variant(f ? f->GetValue() : Rml::String());
        });
    }
    const u8* bytes = static_cast<const u8*>(data);
    m->models.push_back({&type, bytes, std::vector<u8>(bytes, bytes + type.size), c.GetModelHandle()});
    return true;
}

bool GameUi::add_font(const std::string& path, std::string* error) {
    std::vector<std::string> complaints;
    m->system.complaints = &complaints;
    const bool ok = Rml::LoadFontFace(path);
    m->system.complaints = nullptr;
    if (!ok) {
        *error = std::format("{}: {}", path, complaints.empty() ? "is no font" : complaints.front());
    }
    return ok;
}

bool GameUi::open(std::string_view name, const std::string& path, std::string* error) {
    std::vector<std::string> complaints;
    m->system.complaints = &complaints;
    Rml::ElementDocument* d = m->context->LoadDocument(path);
    if (d) {
        d->Show(Rml::ModalFlag::None, Rml::FocusFlag::None); // also reads what depends on the data
        m->context->Update();
        d->Hide();
    }
    m->system.complaints = nullptr;
    if (!d || !complaints.empty()) {
        *error = std::format("{}: {}", path, complaints.empty() ? "cannot be read" : complaints.front());
        return false;
    }
    m->screens.push_back({std::string(name), d});
    return true;
}

void GameUi::show(std::string_view name, bool on) {
    for (const Impl::Screen& s : m->screens) {
        if (s.name == name && s.document->IsVisible() != on) {
            if (on) {
                s.document->Show(Rml::ModalFlag::None, Rml::FocusFlag::None);
                if (Rml::Element* first = s.document->QuerySelector("[autofocus]")) {
                    first->Focus();
                }
            } else {
                s.document->Hide();
            }
        }
    }
}

void GameUi::update(u32 width, u32 height, f32 scale) {
    for (Impl::Model& d : m->models) {
        if (std::memcmp(d.seen.data(), d.data, d.seen.size()) == 0) {
            continue;
        }
        for (const reflect::FieldInfo& f : d.type->fields) {
            if (std::memcmp(d.seen.data() + f.offset, d.data + f.offset, usize{f.elem_size} * f.array_len) !=
                0) {
                d.handle.DirtyVariable(f.name);
            }
        }
        std::memcpy(d.seen.data(), d.data, d.seen.size());
    }
    if (const Rml::Vector2i was = m->context->GetDimensions();
        was.x != static_cast<int>(width) ||
        was.y != static_cast<int>(height)) { // the mouse stays over the same thing
        m->mouse.x *= static_cast<f32>(width) / static_cast<f32>(std::max(was.x, 1));
        m->mouse.y *= static_cast<f32>(height) / static_cast<f32>(std::max(was.y, 1));
        m->moved = true;
    }
    m->context->SetDimensions({static_cast<int>(width), static_cast<int>(height)});
    m->context->SetDensityIndependentPixelRatio(
        std::max(0.5f, static_cast<f32>(height) / kDesignHeight * scale));
    m->context->Update();
    if (std::exchange(m->moved, false) && m->inside) {
        m->context->ProcessMouseMove(static_cast<int>(m->mouse.x), static_cast<int>(m->mouse.y), 0);
        m->context->Update();
    }
    // <div follow-mouse="">: what the mouse carries.
    for (const Impl::Screen& s : m->screens) {
        Rml::ElementList followers;
        if (s.document->IsVisible()) {
            s.document->QuerySelectorAll(followers, "[follow-mouse]");
        }
        for (Rml::Element* f : followers) {
            f->SetProperty(Rml::PropertyId::Left, Rml::Property(m->mouse.x, Rml::Unit::PX));
            f->SetProperty(Rml::PropertyId::Top, Rml::Property(m->mouse.y, Rml::Unit::PX));
        }
        if (!followers.empty()) {
            m->context->Update();
        }
    }
    m->renderer.begin(width, height);
    m->context->Render();
}

void GameUi::input(const UiInput& in) {
    const int keys = modifiers(in.shift, in.ctrl, in.alt);
    m->mouse = {in.x, in.y};
    m->inside = true;
    m->context->ProcessMouseMove(static_cast<int>(in.x), static_cast<int>(in.y), keys);
    for (int i = 0; i < 3; ++i) {
        if (in.pressed[i]) {
            m->context->ProcessMouseButtonDown(i, keys);
        }
        if (!in.held[i]) {
            m->context->ProcessMouseButtonUp(i, keys); // no event if it was not down
        }
        m->held[i] = in.held[i];
    }
    if (in.wheel != 0) {
        m->context->ProcessMouseWheel(-in.wheel, keys);
    }
}

void GameUi::leave() {
    m->inside = false;
    std::ranges::fill(m->held, false);
    m->context->ProcessMouseLeave();
}

bool GameUi::hover(std::string_view id, std::string* error) {
    return m->point(id, 0, error);
}

bool GameUi::click(std::string_view id, u32 button, bool shift, std::string* error) {
    const int keys = modifiers(shift, false, false);
    if (!m->point(id, keys, error)) {
        return false;
    }
    m->context->ProcessMouseButtonDown(static_cast<int>(button), keys);
    m->context->ProcessMouseButtonUp(static_cast<int>(button), keys);
    return true;
}

bool GameUi::typing() const {
    return m->field() != nullptr;
}

void GameUi::text(std::string_view utf8) {
    if (typing()) {
        m->context->ProcessTextInput(Rml::String(utf8));
    }
}

void GameUi::key(UiKey key, bool shift, bool ctrl) {
    using namespace Rml::Input;
    constexpr KeyIdentifier kKeys[] = {KI_UNKNOWN, KI_BACK, KI_DELETE, KI_LEFT, KI_RIGHT, KI_UP, KI_DOWN,
                                       KI_HOME,    KI_END,  KI_RETURN, KI_A,    KI_C,     KI_X,  KI_V};
    static_assert(std::size(kKeys) == static_cast<usize>(UiKey::Paste) + 1);
    if (!typing()) {
        return;
    }
    const int mods = modifiers(shift, ctrl, false);
    m->context->ProcessKeyDown(kKeys[static_cast<usize>(key)], mods);
    m->context->ProcessKeyUp(kKeys[static_cast<usize>(key)], mods);
    if (key == UiKey::Enter) {
        m->press_enter();
    }
}

void GameUi::stop_typing() {
    if (Rml::Element* e = m->field()) {
        e->Blur();
    }
}

bool GameUi::type(std::string_view id, std::string_view text, bool enter, std::string* error) {
    Rml::Element* e = m->find(id);
    if (!e || !Impl::is_field(e)) {
        *error = std::format("no visible text field '{}', see ui.read", id);
        return false;
    }
    e->Focus();
    key(UiKey::SelectAll, false, true);
    key(UiKey::Backspace, false, false);
    this->text(text);
    if (enter) {
        key(UiKey::Enter, false, false);
    }
    return true;
}

void GameUi::go(int right, int down) {
    stop_typing();
    std::vector<std::pair<f32, Rml::Element*>> found;
    for (const Impl::Screen& s : m->screens) {
        if (!s.document->IsVisible()) {
            continue;
        }
        Rml::ElementList list;
        s.document->QuerySelectorAll(
            list, "[data-event-click], [data-event-mousedown], [data-event-mouseup], input, textarea");
        for (Rml::Element* e : list) {
            const Rml::Vector2f size = e->GetBox().GetSize(Rml::BoxArea::Border);
            const Rml::Vector2f way = e->GetAbsoluteOffset(Rml::BoxArea::Border) + size * 0.5f - m->mouse;
            const f32 r = static_cast<f32>(right), d = static_cast<f32>(down);
            const f32 ahead = way.x * r + way.y * d, aside = std::abs(way.x * d) + std::abs(way.y * r);
            if (e->IsVisible(true) && size.x > 0 && size.y > 0 && ahead > 2) {
                found.emplace_back(ahead + aside * 2, e); // straight ahead first
            }
        }
    }
    std::ranges::sort(found, {}, &std::pair<f32, Rml::Element*>::first);
    const Rml::Vector2f before = m->mouse;
    for (const auto& [far, e] : found) {
        if (m->reach(e, 0)) {
            return;
        }
    }
    m->mouse = before; // nothing there
}

void GameUi::mouse(f32* x, f32* y) const {
    *x = m->mouse.x;
    *y = m->mouse.y;
}

void GameUi::refresh() {
    for (Impl::Model& d : m->models) {
        d.handle.DirtyAllVariables();
    }
}

std::vector<UiCommand> GameUi::take_commands() {
    return std::exchange(m->commands, {});
}

std::vector<UiItem> GameUi::items() const {
    std::vector<UiItem> out;
    for (const Impl::Screen& s : m->screens) {
        if (s.document->IsVisible()) {
            m->list(s, s.document, &out);
        }
    }
    return out;
}

render::Overlay GameUi::overlay(render::Renderer& renderer) {
    std::string error;
    if (!m->renderer.prepare(renderer, &error)) {
        VF_ERROR("ui", "{}", error);
        return {};
    }
    return {[](VkCommandBuffer cmd, void* user) { static_cast<UiRenderer*>(user)->record(cmd); },
            &m->renderer};
}

void GameUi::release_gpu() {
    m->renderer.release_gpu();
}

} // namespace vf::ui
