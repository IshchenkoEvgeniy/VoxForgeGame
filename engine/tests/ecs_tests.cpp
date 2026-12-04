// Tests of engine/src/ecs: component registry, entities, migration on layout change, command
// buffers with provisional ids, deterministic hash.
#include "ecs/command_buffer.h"
#include "ecs/world.h"
#include "test.h"

#include <cstddef>
#include <cstring>
#include <string>
#include <vector>

namespace {

using vf::u32;
using vf::ecs::CommandBuffer;
using vf::ecs::ComponentEntry;
using vf::ecs::World;

constexpr VfStr lit(const char* s) {
    return VfStr{s, std::char_traits<char>::length(s)};
}

VfFieldDesc field(const char* name, u32 type, u32 offset) {
    VfFieldDesc f{};
    f.name = lit(name);
    f.type = type;
    f.offset = offset;
    f.array_len = 1;
    return f;
}

VfTypeDesc type(const char* name, u32 size, u32 align, const VfFieldDesc* fields, u32 count) {
    VfTypeDesc d{};
    d.struct_size = sizeof(VfTypeDesc);
    d.name = lit(name);
    d.version = 1;
    d.size = size;
    d.align = align;
    d.fields = fields;
    d.field_count = count;
    return d;
}

struct Pos {
    float x, y, z;
};
const VfFieldDesc kPosFields[] = {field("x", VF_FIELD_F32, offsetof(Pos, x)),
                                  field("y", VF_FIELD_F32, offsetof(Pos, y)),
                                  field("z", VF_FIELD_F32, offsetof(Pos, z))};
const VfTypeDesc kPos = type("test:pos", sizeof(Pos), alignof(Pos), kPosFields, 3);

// Same name, new layout: a new field first, `z` dropped, `y` renamed to `height`.
struct PosV2 {
    vf::u64 extra;
    float x, height;
};
VfFieldDesc renamed(VfFieldDesc f, const char* from) {
    f.renamed_from = lit(from);
    return f;
}
const VfFieldDesc kPosV2Fields[] = {field("extra", VF_FIELD_U64, offsetof(PosV2, extra)),
                                    field("x", VF_FIELD_F32, offsetof(PosV2, x)),
                                    renamed(field("height", VF_FIELD_F32, offsetof(PosV2, height)), "y")};
const VfTypeDesc kPosV2 = type("test:pos", sizeof(PosV2), alignof(PosV2), kPosV2Fields, 3);

struct Link {
    VfEntity target;
    u32 n;
};
const VfFieldDesc kLinkFields[] = {field("target", VF_FIELD_ENTITY, offsetof(Link, target)),
                                   field("n", VF_FIELD_U32, offsetof(Link, n))};
const VfTypeDesc kLink = type("test:link", sizeof(Link), alignof(Link), kLinkFields, 2);

const VfTypeDesc kTag = type("test:tag", 0, 1, nullptr, 0);

const ComponentEntry* reg(vf::test::Runner& t, World& w, const VfTypeDesc& d) {
    VfComponentId id = 0;
    std::string error;
    VF_CHECK(t, w.register_component(d, &id, &error) == VF_OK);
    return w.component(id);
}

void registry(vf::test::Runner& t) {
    t.begin("ecs: component registry");
    World w;
    const ComponentEntry* pos = reg(t, w, kPos);
    VF_CHECK(t, pos && pos->id == 1 && !pos->tag && pos->type.size == sizeof(Pos));
    VF_CHECK(t, w.find_component("test:pos") == pos);
    VF_CHECK(t, w.find_component("test:none") == nullptr);
    const ComponentEntry* tag = reg(t, w, kTag);
    VF_CHECK(t, tag && tag->tag);

    VfComponentId again = 0;
    std::string error;
    VF_CHECK(t, w.register_component(kPos, &again, &error) == VF_OK && again == pos->id); // hot reload

    const VfTypeDesc bad = type("NoNamespace", sizeof(Pos), alignof(Pos), kPosFields, 3);
    VF_CHECK(t, w.register_component(bad, &again, &error) == VF_ERR_INVALID_ARG);
}

void entities(vf::test::Runner& t) {
    t.begin("ecs: entities, set/get/remove/destroy");
    World w;
    const ComponentEntry* pos = reg(t, w, kPos);
    const ComponentEntry* tag = reg(t, w, kTag);

    const Pos values[3] = {{1, 2, 3}, {4, 5, 6}, {7, 8, 9}};
    const ComponentEntry* comps[] = {pos, tag};
    const void* data[] = {values, nullptr};
    VfEntity e[3] = {};
    w.create_with(3, comps, data, 2, e);
    VF_CHECK(t, w.entity_count() == 3);
    VF_CHECK(t, w.alive(e[0]) && w.alive(e[2]) && e[0] != e[1]);
    VF_CHECK(t, w.has(e[1], *tag) && w.get(e[1], *tag) == nullptr);
    const auto* p = static_cast<const Pos*>(w.get(e[1], *pos));
    VF_CHECK(t, p && p->x == 4 && p->z == 6);

    const Pos changed{10, 11, 12};
    w.set(e[1], *pos, &changed);
    VF_CHECK(t, static_cast<const Pos*>(w.get(e[1], *pos))->y == 11);
    w.remove(e[1], *tag);
    VF_CHECK(t, !w.has(e[1], *tag));

    std::vector<vf::ecs::ComponentValue> list;
    w.components_of(e[0], &list);
    VF_CHECK(t, list.size() == 2 && list[0].component == pos && list[1].component == tag);

    w.destroy(e[0]);
    VF_CHECK(t, !w.alive(e[0]) && w.entity_count() == 2);
    VfEntity reused = 0;
    w.create(1, &reused);
    VF_CHECK(t, reused != e[0] && !w.alive(e[0])); // the old handle stays dead (generation)
    VF_CHECK(t, !w.alive(0) && !w.alive(1));       // null and storage internals are not entities
}

void migration(vf::test::Runner& t) {
    t.begin("ecs: layout change migrates every value by field name");
    World w;
    const ComponentEntry* pos = reg(t, w, kPos);
    const ComponentEntry* tag = reg(t, w, kTag);
    const Pos values[2] = {{1, 2, 3}, {4, 5, 6}};
    const ComponentEntry* comps[] = {pos, tag};
    const void* data[] = {values, nullptr};
    VfEntity e[2] = {};
    w.create_with(2, comps, data, 2, e);

    const ComponentEntry* v2 = reg(t, w, kPosV2);
    VF_CHECK(t, v2 == pos && v2->type.size == sizeof(PosV2)); // same id, new layout
    const auto* p = static_cast<const PosV2*>(w.get(e[1], *v2));
    VF_CHECK(t, p && p->extra == 0 && p->x == 4 && p->height == 5);
    VF_CHECK(t, w.has(e[1], *tag) && w.entity_count() == 2); // other components untouched
}

void command_buffer(vf::test::Runner& t) {
    t.begin("ecs: command buffer resolves provisional ids, also inside entity fields");
    World w;
    const ComponentEntry* link = reg(t, w, kLink);
    const ComponentEntry* pos = reg(t, w, kPos);
    CommandBuffer cb;
    cb.reset(&w, 7, false);

    VfEntity parent = 0;
    const ComponentEntry* none[] = {pos};
    cb.spawn(none, 1, nullptr, 1, &parent); // defaults
    VF_CHECK(t, vf::ecs::is_provisional(parent) && cb.owns(parent) && !w.alive(parent));

    // Two children in one op: the second links to the first (same op) and both know the parent.
    VfEntity kids[2] = {};
    Link links[2] = {{parent, 1}, {0, 2}};
    const ComponentEntry* lc[] = {link};
    const void* ld[] = {links};
    cb.spawn(lc, 1, ld, 2, kids);
    const Link to_first{kids[0], 3};
    cb.set(*link, &kids[1], &to_first, 1);
    VF_CHECK(t, w.entity_count() == 0); // nothing applied before the sync point

    cb.flush();
    VF_CHECK(t, w.entity_count() == 3 && cb.empty());
    VfEntity real[3] = {};
    vf::u32 n = 0;
    const ComponentEntry* with[] = {link};
    w.each_table(with, 1, nullptr, 0, [&](const VfEntity* ents, u32 count, void* const*) {
        for (u32 i = 0; i < count && n < 3; ++i) {
            real[n++] = ents[i];
        }
    });
    VF_CHECK(t, n == 2);
    const auto* l0 = static_cast<const Link*>(w.get(real[0], *link));
    const auto* l1 = static_cast<const Link*>(w.get(real[1], *link));
    VF_CHECK(t, l0 && l1 && w.alive(l0->target) && w.has(l0->target, *pos)); // parent resolved
    VF_CHECK(t, l1->target == real[0] && l1->n == 3);                        // set op resolved

    // Ops on entities that died earlier in the flush are skipped, not crashes.
    cb.destroy(&real[0], 1);
    const Link again{0, 9};
    cb.set(*link, &real[0], &again, 1);
    cb.flush();
    VF_CHECK(t, !w.alive(real[0]) && cb.skipped() == 1);
}

vf::u64 build_and_hash(float tweak) {
    World w;
    VfComponentId id = 0;
    std::string error;
    w.register_component(kPos, &id, &error);
    const ComponentEntry* pos = w.component(id);
    std::vector<Pos> values(100);
    for (u32 i = 0; i < 100; ++i) {
        values[i] = Pos{float(i), float(i) * 2, tweak};
    }
    const ComponentEntry* comps[] = {pos};
    const void* data[] = {values.data()};
    std::vector<VfEntity> e(100);
    w.create_with(100, comps, data, 1, e.data());
    w.destroy(e[10]);
    return w.hash();
}

void hashing(vf::test::Runner& t) {
    t.begin("ecs: world hash is deterministic and sensitive to data");
    const vf::u64 a = build_and_hash(0.5f);
    VF_CHECK(t, a == build_and_hash(0.5f));
    VF_CHECK(t, a != build_and_hash(0.25f));
}

} // namespace

void run_ecs_tests(vf::test::Runner& t) {
    registry(t);
    entities(t);
    migration(t);
    command_buffer(t);
    hashing(t);
}
