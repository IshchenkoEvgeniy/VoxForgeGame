#pragma once

#include "vf/vf_api.h"

#include "core/json.h"
#include "core/types.h"

#include <string>
#include <vector>

struct yyjson_val;

// Engine-owned copies of type schemas (VfTypeDesc) and everything built on them: JSON
// encode/decode, JSON Schema for tools/AI, layout comparison and field-by-name migration.
// A desc handed in by a game points into the game dll, which may be unloaded at any hot reload,
// so the engine NEVER keeps a VfTypeDesc pointer: it deep-copies into TypeInfo.
namespace vf::reflect {

struct FieldInfo {
    std::string name;
    std::string doc;
    std::string renamed_from;
    std::string registry; // the text names a row of this registry (content tables check it)
    u32 type = 0;         // VF_FIELD_*
    u32 offset = 0;
    u32 array_len = 1;
    u32 elem_size = 0;
    std::vector<u8> default_bytes; // elem_size * array_len, or empty (= zero)
};

struct TypeInfo {
    std::string name;
    std::string doc;
    u32 version = 0;
    u32 size = 0;
    u32 align = 1;
    u32 flags = 0;
    std::vector<FieldInfo> fields;
};

u32 field_elem_size(u32 field_type); // 0 for unknown types
const char* field_type_name(u32 field_type);

// Validates and deep-copies a desc. Errors: unknown field types, fields outside the struct,
// nested structs (not supported yet), overlapping fields.
VfResult type_from_desc(const VfTypeDesc& desc, TypeInfo* out, std::string* error);

// Zero-fills dst (type.size bytes) and applies field defaults.
void init_defaults(const TypeInfo& type, void* dst);

// Strict decoding: unknown keys are errors (typos must not pass silently); missing keys keep
// their defaults. `obj` may be NULL (= all defaults).
bool decode_json(const TypeInfo& type, yyjson_val* obj, void* dst, std::string* error);
// Same, but keys absent from `obj` keep the current values of dst (partial update). dst is left
// unchanged on failure.
bool decode_json_merge(const TypeInfo& type, yyjson_val* obj, void* dst, std::string* error);

void encode_json(const TypeInfo& type, const void* src, JsonWriter& out);
void write_json_schema(const TypeInfo& type, JsonWriter& out);

bool same_layout(const TypeInfo& a, const TypeInfo& b);

// Copies fields that exist in both (matched by name or renamed_from, same type and length);
// everything else gets defaults. Human-readable notes (if not NULL) describe what was dropped/added.
void migrate(const TypeInfo& from, const void* src, const TypeInfo& to, void* dst,
             std::vector<std::string>* notes);

} // namespace vf::reflect
