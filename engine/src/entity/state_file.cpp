#include "entity/state_file.h"

#include "core/bytes.h"
#include "core/compress.h"
#include "core/strings.h"
#include "world/voxel_registry.h"

#include <algorithm>
#include <format>
#include <unordered_map>

namespace vf::entity {
namespace {

constexpr u32 kMagic = 0x54534656; // "VFST"
constexpr usize kHeaderBytes = 2 * sizeof(u32);
constexpr usize kMaxStateBytes = usize{1} << 30;
constexpr u32 kMaxTypeBytes = 1u << 24;

bool is_text(u32 field_type) { // written as an index of a text
    return field_type == VF_FIELD_STRING_ID || field_type == VF_FIELD_VOXEL_STATE;
}

void put_text(ByteWriter& w, std::string_view s) {
    w.put(static_cast<u32>(s.size()));
    w.bytes(s.data(), s.size());
}

std::string get_text(ByteReader& r) {
    const u32 n = r.get<u32>();
    std::string s(std::min<usize>(n, r.remaining()), '\0'); // a damaged length allocates nothing big
    if (!r.bytes(s.data(), n)) {
        s.clear();
    }
    return s;
}

class Texts {
  public:
    u32 index(std::string_view s) {
        const auto [it, inserted] = m_index.try_emplace(std::string(s), static_cast<u32>(m_all.size()));
        if (inserted) {
            m_all.push_back(it->first);
        }
        return it->second;
    }
    const std::vector<std::string>& all() const { return m_all; }

  private:
    std::unordered_map<std::string, u32> m_index;
    std::vector<std::string> m_all;
};

// Ids of texts and voxel states repeat a lot: each is looked up once.
struct Encoder {
    const world::VoxelRegistry& registry;
    Texts texts;
    std::unordered_map<u64, u32> known; // field type and id -> text

    u32 text_of(u32 field_type, u32 id) {
        const auto [it, inserted] = known.try_emplace(u64{field_type} << 32 | id, 0);
        if (inserted) {
            it->second = field_type == VF_FIELD_STRING_ID ? texts.index(strings::get(id))
                         : id < registry.state_count()
                             ? texts.index(registry.state_name(static_cast<world::VoxelState>(id)))
                             : texts.index("");
        }
        return it->second;
    }
    void value(const reflect::TypeInfo& type, const u8* bytes, ByteWriter& w) {
        for (const reflect::FieldInfo& f : type.fields) {
            const u8* at = bytes + f.offset;
            if (!is_text(f.type)) {
                w.bytes(at, usize{f.elem_size} * f.array_len);
                continue;
            }
            for (u32 i = 0; i < f.array_len; ++i) {
                u32 id;
                std::memcpy(&id, at + usize{i} * sizeof(id), sizeof(id));
                w.put(text_of(f.type, id));
            }
        }
    }
};

struct Decoder {
    const world::VoxelRegistry& registry;
    std::vector<std::string>* missing;
    std::vector<std::string> texts;
    std::vector<u32> strings, states; // by text, resolved on first use
    static constexpr u32 kUnknown = 0xFFFF'FFFFu;

    bool resolve(u32 field_type, u32 text, u32* id) {
        if (text >= texts.size()) {
            return false;
        }
        u32& slot = (field_type == VF_FIELD_STRING_ID ? strings : states)[text];
        if (slot == kUnknown) {
            if (field_type == VF_FIELD_STRING_ID) {
                slot = strings::intern(texts[text]);
            } else {
                world::VoxelState s = world::kAir;
                bool exact = false;
                if (!texts[text].empty() && !registry.find_saved_state(texts[text], &s, &exact)) {
                    missing->push_back(texts[text]);
                    s = world::kAir;
                }
                slot = s;
            }
        }
        *id = slot;
        return true;
    }
    bool value(const reflect::TypeInfo& type, ByteReader& r, std::vector<u8>* out) {
        if (type.size > r.remaining()) {
            return false;
        }
        const usize start = out->size();
        out->resize(start + type.size);
        (void)r.bytes(out->data() + start, type.size); // the layout in memory is the one of the file
        for (const reflect::FieldInfo& f : type.fields) {
            for (u32 i = 0; is_text(f.type) && i < f.array_len; ++i) {
                u8* at = out->data() + start + f.offset + usize{i} * sizeof(u32);
                u32 id;
                std::memcpy(&id, at, sizeof(id));
                if (!resolve(f.type, id, &id)) {
                    return false;
                }
                std::memcpy(at, &id, sizeof(id));
            }
        }
        return true;
    }
};

bool read_type(ByteReader& r, reflect::TypeInfo* t) {
    t->name = get_text(r);
    const u32 fields = r.get<u32>();
    for (u32 i = 0; i < fields && r.ok(); ++i) {
        reflect::FieldInfo f;
        f.name = get_text(r);
        f.type = r.get<u32>();
        f.array_len = r.get<u32>();
        f.elem_size = reflect::field_elem_size(f.type);
        f.offset = t->size;
        const u64 size = u64{f.elem_size} * f.array_len;
        if (size == 0 || t->size + size > kMaxTypeBytes) {
            return false;
        }
        t->size += static_cast<u32>(size);
        t->fields.push_back(std::move(f));
    }
    return r.ok() && !t->name.empty();
}

} // namespace

std::string encode_state(const WorldState& state, const world::VoxelRegistry& registry) {
    Encoder enc{registry, {}, {}};
    ByteWriter body;
    body.put(static_cast<u32>(state.types.size()));
    for (const auto& t : state.types) {
        put_text(body, t->name);
        body.put(static_cast<u32>(t->fields.size()));
        for (const reflect::FieldInfo& f : t->fields) {
            put_text(body, f.name);
            body.put(f.type);
            body.put(f.array_len);
        }
    }
    body.put(state.next_number);
    const auto put_entity = [&](const StoredEntity& e) {
        body.put(e.number);
        body.put(e.since);
        body.put(static_cast<u32>(e.values.size()));
        for (const StoredEntity::Value& v : e.values) {
            body.put(v.type);
            enc.value(*state.types[v.type], e.bytes.data() + v.offset, body);
        }
    };
    const auto put_all = [&](const std::vector<StoredEntity>& list) {
        body.put(static_cast<u32>(list.size()));
        for (const StoredEntity& e : list) {
            put_entity(e);
        }
    };
    put_entity(state.resources);
    put_all(state.awake);
    body.put(static_cast<u32>(state.asleep.size()));
    for (const auto& [key, list] : state.asleep) {
        body.put(key);
        put_all(*list);
    }
    ByteWriter all;
    all.put(static_cast<u32>(enc.texts.all().size()));
    for (const std::string& s : enc.texts.all()) {
        put_text(all, s);
    }
    all.bytes(body.buffer().data(), body.size());
    ByteWriter file;
    file.put(kMagic);
    file.put(kStateVersion);
    const std::string packed = compress::zstd_compress(all.buffer(), compress::kLevelDefault);
    file.bytes(packed.data(), packed.size());
    return file.take();
}

bool decode_state(std::string_view data, const world::VoxelRegistry& registry, WorldState* out,
                  std::vector<std::string>* missing, std::string* error) {
    ByteReader head(data);
    if (head.get<u32>() != kMagic) {
        *error = "not a state file";
        return false;
    }
    const u32 version = head.get<u32>();
    if (version < 1 || version > kStateVersion) {
        *error = std::format("state format {} (this engine reads 1..{})", version, kStateVersion);
        return false;
    }
    std::string body;
    if (!compress::zstd_decompress(data.substr(kHeaderBytes), kMaxStateBytes, &body, error)) {
        return false;
    }
    const auto damaged = [&] {
        *error = "damaged state file";
        return false;
    };
    ByteReader r(body);
    WorldState s;
    Decoder dec{registry, missing, {}, {}, {}};
    for (u32 left = r.get<u32>(); left > 0 && r.ok(); --left) {
        dec.texts.push_back(get_text(r));
    }
    dec.strings.assign(dec.texts.size(), Decoder::kUnknown);
    dec.states = dec.strings;
    for (u32 left = r.get<u32>(); left > 0 && r.ok(); --left) {
        auto t = std::make_shared<reflect::TypeInfo>();
        if (!read_type(r, t.get())) {
            return damaged();
        }
        s.types.push_back(std::move(t));
    }
    s.next_number = r.get<u64>();
    const auto get_entity = [&](StoredEntity* e) {
        e->number = r.get<u64>();
        e->since = version >= 2 ? r.get<u64>() : 0;
        for (u32 left = r.get<u32>(); left > 0; --left) {
            const u32 type = r.get<u32>();
            if (!r.ok() || type >= s.types.size()) {
                return false;
            }
            e->values.push_back({type, static_cast<u32>(e->bytes.size())});
            if (!dec.value(*s.types[type], r, &e->bytes)) {
                return false;
            }
        }
        return r.ok();
    };
    const auto get_all = [&](std::vector<StoredEntity>* list) {
        for (u32 left = r.get<u32>(); left > 0; --left) {
            if (!get_entity(&list->emplace_back())) {
                return false;
            }
        }
        return r.ok();
    };
    if (!get_entity(&s.resources) || !get_all(&s.awake)) {
        return damaged();
    }
    for (u32 left = r.get<u32>(); left > 0; --left) {
        const u64 key = r.get<u64>();
        auto list = std::make_shared<std::vector<StoredEntity>>();
        if (!get_all(list.get())) {
            return damaged();
        }
        s.asleep.emplace_back(key, std::move(list));
    }
    if (!r.ok() || r.remaining() != 0) {
        return damaged();
    }
    *out = std::move(s);
    return true;
}

} // namespace vf::entity
