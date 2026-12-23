#include "reflect/reflect.h"

#include "core/strings.h"

#include <cstring>
#include <format>
#include <limits>
#include <yyjson.h>

namespace vf::reflect {
namespace {

std::string_view to_view(VfStr s) {
    return s.ptr ? std::string_view(s.ptr, s.len) : std::string_view();
}

template <typename T> void store(void* dst, T v) {
    std::memcpy(dst, &v, sizeof(T));
}

template <typename T> T load(const void* src) {
    T v;
    std::memcpy(&v, src, sizeof(T));
    return v;
}

bool decode_int(yyjson_val* v, i64 min, u64 max, u64* out_bits, std::string* error, std::string_view where) {
    if (yyjson_is_uint(v)) {
        const u64 x = yyjson_get_uint(v);
        if (x > max) {
            *error = std::format("{}: {} is out of range (max {})", where, x, max);
            return false;
        }
        *out_bits = x;
        return true;
    }
    if (yyjson_is_sint(v)) {
        const i64 x = yyjson_get_sint(v);
        if (x < min) {
            *error = std::format("{}: {} is out of range (min {})", where, x, min);
            return false;
        }
        *out_bits = static_cast<u64>(x);
        return true;
    }
    *error = std::format("{}: expected an integer", where);
    return false;
}

bool decode_vec3_ints(yyjson_val* v, i32* out, std::string* error, std::string_view where) {
    if (!yyjson_is_arr(v) || yyjson_arr_size(v) != 3) {
        *error = std::format("{}: expected [x, y, z] integers", where);
        return false;
    }
    for (usize i = 0; i < 3; ++i) {
        u64 bits = 0;
        if (!decode_int(yyjson_arr_get(v, i), std::numeric_limits<i32>::min(),
                        static_cast<u64>(std::numeric_limits<i32>::max()), &bits, error, where)) {
            return false;
        }
        out[i] = static_cast<i32>(static_cast<i64>(bits));
    }
    return true;
}

bool decode_element(u32 type, yyjson_val* v, u8* dst, std::string* error, std::string_view where) {
    u64 bits = 0;
    switch (type) {
    case VF_FIELD_BOOL:
        if (!yyjson_is_bool(v)) {
            *error = std::format("{}: expected true/false", where);
            return false;
        }
        *dst = yyjson_get_bool(v) ? 1 : 0;
        return true;
    case VF_FIELD_U8:
        if (!decode_int(v, 0, 0xFF, &bits, error, where))
            return false;
        store(dst, static_cast<u8>(bits));
        return true;
    case VF_FIELD_U16:
        if (!decode_int(v, 0, 0xFFFF, &bits, error, where))
            return false;
        store(dst, static_cast<u16>(bits));
        return true;
    case VF_FIELD_U32:
    case VF_FIELD_VOXEL_STATE:
    case VF_FIELD_REGISTRY_ID:
        if (!decode_int(v, 0, 0xFFFFFFFFull, &bits, error, where))
            return false;
        store(dst, static_cast<u32>(bits));
        return true;
    case VF_FIELD_U64:
    case VF_FIELD_ENTITY:
    case VF_FIELD_TICK:
        if (!decode_int(v, 0, std::numeric_limits<u64>::max(), &bits, error, where))
            return false;
        store(dst, bits);
        return true;
    case VF_FIELD_I8:
        if (!decode_int(v, -128, 127, &bits, error, where))
            return false;
        store(dst, static_cast<i8>(static_cast<i64>(bits)));
        return true;
    case VF_FIELD_I16:
        if (!decode_int(v, -32768, 32767, &bits, error, where))
            return false;
        store(dst, static_cast<i16>(static_cast<i64>(bits)));
        return true;
    case VF_FIELD_I32:
        if (!decode_int(v, std::numeric_limits<i32>::min(), static_cast<u64>(std::numeric_limits<i32>::max()),
                        &bits, error, where))
            return false;
        store(dst, static_cast<i32>(static_cast<i64>(bits)));
        return true;
    case VF_FIELD_I64:
        if (!decode_int(v, std::numeric_limits<i64>::min(), static_cast<u64>(std::numeric_limits<i64>::max()),
                        &bits, error, where))
            return false;
        store(dst, static_cast<i64>(bits));
        return true;
    case VF_FIELD_F32:
    case VF_FIELD_F64:
        if (!yyjson_is_num(v)) {
            *error = std::format("{}: expected a number", where);
            return false;
        }
        if (type == VF_FIELD_F32) {
            store(dst, static_cast<f32>(yyjson_get_num(v)));
        } else {
            store(dst, yyjson_get_num(v));
        }
        return true;
    case VF_FIELD_STRING_ID:
        if (!yyjson_is_str(v)) {
            *error = std::format("{}: expected a string", where);
            return false;
        }
        store(dst, strings::intern(std::string_view(yyjson_get_str(v), yyjson_get_len(v))));
        return true;
    case VF_FIELD_IVEC3: {
        i32 xyz[3];
        if (!decode_vec3_ints(v, xyz, error, where))
            return false;
        std::memcpy(dst, xyz, sizeof(xyz));
        return true;
    }
    case VF_FIELD_VEC3:
    case VF_FIELD_DVEC3: {
        if (!yyjson_is_arr(v) || yyjson_arr_size(v) != 3) {
            *error = std::format("{}: expected [x, y, z] numbers", where);
            return false;
        }
        for (usize i = 0; i < 3; ++i) {
            yyjson_val* c = yyjson_arr_get(v, i);
            if (!yyjson_is_num(c)) {
                *error = std::format("{}: expected [x, y, z] numbers", where);
                return false;
            }
            if (type == VF_FIELD_VEC3) {
                store(dst + i * sizeof(f32), static_cast<f32>(yyjson_get_num(c)));
            } else {
                store(dst + i * sizeof(f64), yyjson_get_num(c));
            }
        }
        return true;
    }
    case VF_FIELD_IBOX: {
        if (!yyjson_is_arr(v) || yyjson_arr_size(v) != 2) {
            *error = std::format("{}: expected [[min x,y,z], [max x,y,z]]", where);
            return false;
        }
        i32 box[6];
        if (!decode_vec3_ints(yyjson_arr_get(v, 0), box, error, where) ||
            !decode_vec3_ints(yyjson_arr_get(v, 1), box + 3, error, where)) {
            return false;
        }
        std::memcpy(dst, box, sizeof(box));
        return true;
    }
    default:
        *error = std::format("{}: unsupported field type {}", where, type);
        return false;
    }
}

void encode_ivec3(const u8* src, JsonWriter& out) {
    out.begin_array();
    for (int i = 0; i < 3; ++i) {
        out.i64(load<i32>(src + i * sizeof(i32)));
    }
    out.end_array();
}

void encode_element(u32 type, const u8* src, JsonWriter& out) {
    switch (type) {
    case VF_FIELD_BOOL:
        out.boolean(*src != 0);
        break;
    case VF_FIELD_U8:
        out.u64(load<u8>(src));
        break;
    case VF_FIELD_U16:
        out.u64(load<u16>(src));
        break;
    case VF_FIELD_U32:
    case VF_FIELD_VOXEL_STATE:
    case VF_FIELD_REGISTRY_ID:
        out.u64(load<u32>(src));
        break;
    case VF_FIELD_U64:
    case VF_FIELD_ENTITY:
    case VF_FIELD_TICK:
        out.u64(load<u64>(src));
        break;
    case VF_FIELD_I8:
        out.i64(load<i8>(src));
        break;
    case VF_FIELD_I16:
        out.i64(load<i16>(src));
        break;
    case VF_FIELD_I32:
        out.i64(load<i32>(src));
        break;
    case VF_FIELD_I64:
        out.i64(load<i64>(src));
        break;
    case VF_FIELD_F32:
        out.f64(load<f32>(src));
        break;
    case VF_FIELD_F64:
        out.f64(load<f64>(src));
        break;
    case VF_FIELD_STRING_ID:
        out.string(strings::get(load<u32>(src)));
        break;
    case VF_FIELD_IVEC3:
        encode_ivec3(src, out);
        break;
    case VF_FIELD_VEC3:
        out.begin_array();
        for (int i = 0; i < 3; ++i)
            out.f64(load<f32>(src + i * sizeof(f32)));
        out.end_array();
        break;
    case VF_FIELD_DVEC3:
        out.begin_array();
        for (int i = 0; i < 3; ++i)
            out.f64(load<f64>(src + i * sizeof(f64)));
        out.end_array();
        break;
    case VF_FIELD_IBOX:
        out.begin_array();
        encode_ivec3(src, out);
        encode_ivec3(src + 3 * sizeof(i32), out);
        out.end_array();
        break;
    default:
        out.null();
        break;
    }
}

void element_schema(u32 type, JsonWriter& out) {
    auto int_schema = [&](i64 min, u64 max, bool has_max) {
        out.begin_object();
        out.key("type");
        out.string("integer");
        out.key("minimum");
        out.i64(min);
        if (has_max) {
            out.key("maximum");
            out.u64(max);
        }
        out.end_object();
    };
    auto vec3 = [&](const char* item) {
        out.begin_object();
        out.key("type");
        out.string("array");
        out.key("items");
        out.begin_object();
        out.key("type");
        out.string(item);
        out.end_object();
        out.key("minItems");
        out.i64(3);
        out.key("maxItems");
        out.i64(3);
        out.end_object();
    };
    switch (type) {
    case VF_FIELD_BOOL:
        out.begin_object();
        out.key("type");
        out.string("boolean");
        out.end_object();
        break;
    case VF_FIELD_U8:
        int_schema(0, 0xFF, true);
        break;
    case VF_FIELD_U16:
        int_schema(0, 0xFFFF, true);
        break;
    case VF_FIELD_U32:
    case VF_FIELD_VOXEL_STATE:
    case VF_FIELD_REGISTRY_ID:
        int_schema(0, 0xFFFFFFFFull, true);
        break;
    case VF_FIELD_U64:
    case VF_FIELD_ENTITY:
    case VF_FIELD_TICK:
        int_schema(0, 0, false);
        break;
    case VF_FIELD_I8:
        int_schema(-128, 127, true);
        break;
    case VF_FIELD_I16:
        int_schema(-32768, 32767, true);
        break;
    case VF_FIELD_I32:
        int_schema(std::numeric_limits<i32>::min(), std::numeric_limits<i32>::max(), true);
        break;
    case VF_FIELD_I64:
        out.begin_object();
        out.key("type");
        out.string("integer");
        out.end_object();
        break;
    case VF_FIELD_F32:
    case VF_FIELD_F64:
        out.begin_object();
        out.key("type");
        out.string("number");
        out.end_object();
        break;
    case VF_FIELD_STRING_ID:
        out.begin_object();
        out.key("type");
        out.string("string");
        out.end_object();
        break;
    case VF_FIELD_IVEC3:
        vec3("integer");
        break;
    case VF_FIELD_VEC3:
    case VF_FIELD_DVEC3:
        vec3("number");
        break;
    case VF_FIELD_IBOX:
        out.begin_object();
        out.key("type");
        out.string("array");
        out.key("description");
        out.string("[[min x, y, z], [max x, y, z]], max exclusive");
        out.key("items");
        vec3("integer");
        out.key("minItems");
        out.i64(2);
        out.key("maxItems");
        out.i64(2);
        out.end_object();
        break;
    default:
        out.begin_object();
        out.end_object();
        break;
    }
}

const FieldInfo* find_field(const TypeInfo& type, std::string_view name) {
    for (const FieldInfo& f : type.fields) {
        if (f.name == name) {
            return &f;
        }
    }
    return nullptr;
}

bool decode_fields(const TypeInfo& type, yyjson_val* obj, void* dst, std::string* error);

} // namespace

u32 field_elem_size(u32 t) {
    switch (t) {
    case VF_FIELD_BOOL:
    case VF_FIELD_U8:
    case VF_FIELD_I8:
        return 1;
    case VF_FIELD_U16:
    case VF_FIELD_I16:
        return 2;
    case VF_FIELD_U32:
    case VF_FIELD_I32:
    case VF_FIELD_F32:
    case VF_FIELD_STRING_ID:
    case VF_FIELD_VOXEL_STATE:
    case VF_FIELD_REGISTRY_ID:
        return 4;
    case VF_FIELD_U64:
    case VF_FIELD_I64:
    case VF_FIELD_F64:
    case VF_FIELD_ENTITY:
    case VF_FIELD_TICK:
        return 8;
    case VF_FIELD_IVEC3:
    case VF_FIELD_VEC3:
        return 12;
    case VF_FIELD_DVEC3:
    case VF_FIELD_IBOX:
        return 24;
    default:
        return 0;
    }
}

const char* field_type_name(u32 t) {
    switch (t) {
    case VF_FIELD_BOOL:
        return "bool";
    case VF_FIELD_U8:
        return "u8";
    case VF_FIELD_U16:
        return "u16";
    case VF_FIELD_U32:
        return "u32";
    case VF_FIELD_U64:
        return "u64";
    case VF_FIELD_I8:
        return "i8";
    case VF_FIELD_I16:
        return "i16";
    case VF_FIELD_I32:
        return "i32";
    case VF_FIELD_I64:
        return "i64";
    case VF_FIELD_F32:
        return "f32";
    case VF_FIELD_F64:
        return "f64";
    case VF_FIELD_ENTITY:
        return "entity";
    case VF_FIELD_STRING_ID:
        return "string";
    case VF_FIELD_IVEC3:
        return "ivec3";
    case VF_FIELD_VEC3:
        return "vec3";
    case VF_FIELD_DVEC3:
        return "dvec3";
    case VF_FIELD_IBOX:
        return "ibox";
    case VF_FIELD_TICK:
        return "tick";
    case VF_FIELD_VOXEL_STATE:
        return "voxel_state";
    case VF_FIELD_REGISTRY_ID:
        return "registry_id";
    case VF_FIELD_STRUCT:
        return "struct";
    default:
        return "unknown";
    }
}

VfResult type_from_desc(const VfTypeDesc& desc, TypeInfo* out, std::string* error) {
    if (desc.struct_size < sizeof(VfTypeDesc)) {
        *error = "VfTypeDesc.struct_size too small";
        return VF_ERR_ABI_MISMATCH;
    }
    TypeInfo t;
    t.name = std::string(to_view(desc.name));
    t.doc = std::string(to_view(desc.doc));
    t.version = desc.version;
    t.size = desc.size;
    t.align = desc.align == 0 ? 1 : desc.align;
    t.flags = desc.flags;
    if (t.name.empty()) {
        *error = "type name must not be empty";
        return VF_ERR_INVALID_ARG;
    }
    if (desc.field_count > 0 && !desc.fields) {
        *error = std::format("type '{}': fields is NULL", t.name);
        return VF_ERR_INVALID_ARG;
    }
    for (u32 i = 0; i < desc.field_count; ++i) {
        const VfFieldDesc& fd = desc.fields[i];
        FieldInfo f;
        f.name = std::string(to_view(fd.name));
        f.doc = std::string(to_view(fd.doc));
        f.renamed_from = std::string(to_view(fd.renamed_from));
        f.registry = std::string(to_view(fd.registry_name));
        f.type = fd.type;
        f.offset = fd.offset;
        f.array_len = fd.array_len == 0 ? 1 : fd.array_len;
        if (fd.type == VF_FIELD_STRUCT) {
            *error =
                std::format("type '{}', field '{}': nested structs are not supported yet", t.name, f.name);
            return VF_ERR_NOT_IMPLEMENTED;
        }
        f.elem_size = field_elem_size(fd.type);
        if (f.elem_size == 0) {
            *error = std::format("type '{}', field '{}': unknown field type {}", t.name, f.name, fd.type);
            return VF_ERR_INVALID_ARG;
        }
        const u64 end = static_cast<u64>(f.offset) + static_cast<u64>(f.elem_size) * f.array_len;
        if (end > t.size) {
            *error = std::format("type '{}', field '{}': bytes {}..{} lie outside the struct (size {})",
                                 t.name, f.name, f.offset, end, t.size);
            return VF_ERR_INVALID_ARG;
        }
        if (f.name.empty() || find_field(t, f.name)) {
            *error = std::format("type '{}': empty or duplicate field name '{}'", t.name, f.name);
            return VF_ERR_INVALID_ARG;
        }
        if (fd.default_value) {
            const auto* p = static_cast<const u8*>(fd.default_value);
            f.default_bytes.assign(p, p + static_cast<usize>(f.elem_size) * f.array_len);
        }
        t.fields.push_back(std::move(f));
    }
    *out = std::move(t);
    return VF_OK;
}

void init_defaults(const TypeInfo& type, void* dst) {
    std::memset(dst, 0, type.size);
    for (const FieldInfo& f : type.fields) {
        if (!f.default_bytes.empty()) {
            std::memcpy(static_cast<u8*>(dst) + f.offset, f.default_bytes.data(), f.default_bytes.size());
        }
    }
}

bool decode_json(const TypeInfo& type, yyjson_val* obj, void* dst, std::string* error) {
    init_defaults(type, dst);
    return decode_json_merge(type, obj, dst, error);
}

bool decode_json_merge(const TypeInfo& type, yyjson_val* obj, void* dst, std::string* error) {
    // Decode into a copy so a failure halfway leaves the destination untouched.
    std::vector<u8> scratch(static_cast<const u8*>(dst), static_cast<const u8*>(dst) + type.size);
    if (!decode_fields(type, obj, scratch.data(), error)) {
        return false;
    }
    if (!scratch.empty()) {
        std::memcpy(dst, scratch.data(), scratch.size());
    }
    return true;
}

namespace {
bool decode_fields(const TypeInfo& type, yyjson_val* obj, void* dst, std::string* error) {
    if (!obj || yyjson_is_null(obj)) {
        return true;
    }
    if (!yyjson_is_obj(obj)) {
        *error = std::format("'{}': arguments must be a JSON object", type.name);
        return false;
    }
    size_t idx, max;
    yyjson_val *k, *v;
    yyjson_obj_foreach(obj, idx, max, k, v) {
        const std::string_view key(yyjson_get_str(k), yyjson_get_len(k));
        const FieldInfo* f = find_field(type, key);
        if (!f) {
            std::string known;
            for (const FieldInfo& fi : type.fields) {
                known += known.empty() ? fi.name : ", " + fi.name;
            }
            *error = std::format("'{}': unknown field '{}' (fields: {})", type.name, key,
                                 known.empty() ? "none" : known);
            return false;
        }
        const std::string where = std::format("'{}'.{}", type.name, f->name);
        u8* base = static_cast<u8*>(dst) + f->offset;
        if (f->array_len == 1) {
            if (!decode_element(f->type, v, base, error, where)) {
                return false;
            }
        } else {
            if (!yyjson_is_arr(v) || yyjson_arr_size(v) > f->array_len) {
                *error = std::format("{}: expected an array of up to {} elements", where, f->array_len);
                return false;
            }
            std::memset(base, 0, static_cast<usize>(f->elem_size) * f->array_len); // the rest: empty
            for (u32 i = 0; i < yyjson_arr_size(v); ++i) {
                if (!decode_element(f->type, yyjson_arr_get(v, i), base + i * f->elem_size, error, where)) {
                    return false;
                }
            }
        }
    }
    return true;
}
} // namespace

void encode_json(const TypeInfo& type, const void* src, JsonWriter& out) {
    out.begin_object();
    for (const FieldInfo& f : type.fields) {
        out.key(f.name);
        const u8* base = static_cast<const u8*>(src) + f.offset;
        if (f.array_len == 1) {
            encode_element(f.type, base, out);
        } else {
            out.begin_array();
            for (u32 i = 0; i < f.array_len; ++i) {
                encode_element(f.type, base + i * f.elem_size, out);
            }
            out.end_array();
        }
    }
    out.end_object();
}

void write_json_schema(const TypeInfo& type, JsonWriter& out) {
    std::vector<u8> defaults(type.size == 0 ? 1 : type.size);
    init_defaults(type, defaults.data());

    out.begin_object();
    out.key("type");
    out.string("object");
    if (!type.doc.empty()) {
        out.key("description");
        out.string(type.doc);
    }
    out.key("properties");
    out.begin_object();
    for (const FieldInfo& f : type.fields) {
        out.key(f.name);
        // Wrap the element schema with description/default via allOf-free merging: write manually.
        JsonWriter elem;
        if (f.array_len == 1) {
            element_schema(f.type, elem);
        } else {
            elem.begin_object();
            elem.key("type");
            elem.string("array");
            elem.key("items");
            element_schema(f.type, elem);
            elem.key("maxItems");
            elem.u64(f.array_len);
            elem.end_object();
        }
        std::string s = elem.take(); // "{...}"
        s.pop_back();                // reopen the object to append description/default
        JsonWriter extra;
        extra.begin_object();
        if (!f.doc.empty()) {
            extra.key("description");
            extra.string(f.doc);
        }
        extra.key("default");
        const u8* base = defaults.data() + f.offset;
        if (f.array_len == 1) {
            encode_element(f.type, base, extra);
        } else {
            extra.begin_array();
            for (u32 i = 0; i < f.array_len; ++i) {
                encode_element(f.type, base + i * f.elem_size, extra);
            }
            extra.end_array();
        }
        extra.end_object();
        const std::string& e = extra.str(); // "{...}"
        if (s.size() > 1) {
            s += ',';
        }
        s.append(e, 1, std::string::npos); // drop '{' of extra, keep its closing '}'
        out.raw(s);
    }
    out.end_object();
    out.key("additionalProperties");
    out.boolean(false);
    out.end_object();
}

bool same_layout(const TypeInfo& a, const TypeInfo& b) {
    if (a.size != b.size || a.fields.size() != b.fields.size()) {
        return false;
    }
    for (usize i = 0; i < a.fields.size(); ++i) {
        const FieldInfo& x = a.fields[i];
        const FieldInfo& y = b.fields[i];
        if (x.name != y.name || x.type != y.type || x.offset != y.offset || x.array_len != y.array_len) {
            return false;
        }
    }
    return true;
}

void migrate(const TypeInfo& from, const void* src, const TypeInfo& to, void* dst,
             std::vector<std::string>* notes) {
    std::vector<std::string> discarded;
    if (!notes) {
        notes = &discarded; // bulk migration reports notes once, for the first value only
    }
    init_defaults(to, dst);
    for (const FieldInfo& t : to.fields) {
        const FieldInfo* f = find_field(from, t.name);
        if (!f && !t.renamed_from.empty()) {
            f = find_field(from, t.renamed_from);
        }
        if (!f) {
            notes->push_back(std::format("new field '{}' set to default", t.name));
            continue;
        }
        if (f->type != t.type || f->array_len != t.array_len) {
            notes->push_back(std::format("field '{}' changed type ({} -> {}), reset to default", t.name,
                                         field_type_name(f->type), field_type_name(t.type)));
            continue;
        }
        std::memcpy(static_cast<u8*>(dst) + t.offset, static_cast<const u8*>(src) + f->offset,
                    static_cast<usize>(t.elem_size) * t.array_len);
    }
    for (const FieldInfo& f : from.fields) {
        bool kept = find_field(to, f.name) != nullptr;
        for (const FieldInfo& t : to.fields) {
            kept |= t.renamed_from == f.name;
        }
        if (!kept) {
            notes->push_back(std::format("field '{}' removed, its value is dropped", f.name));
        }
    }
}

} // namespace vf::reflect
