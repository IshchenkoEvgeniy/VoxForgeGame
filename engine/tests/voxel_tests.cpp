// Native tests of voxel/: paletted bricks and sparse volumes.
#include "test.h"
#include "voxel/volume.h"

#include <vector>

using namespace vf;
using namespace vf::voxel;

namespace {

// Deterministic LCG: tests must not depend on the platform's std::rand.
struct Lcg {
    u64 s;
    u32 next() {
        s = s * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<u32>(s >> 33);
    }
};

void brick_tests(test::Runner& t) {
    t.begin("voxel: brick widths and reference content");
    {
        Brick b;
        VF_CHECK(t, b.mode() == Brick::Mode::Uniform && b.empty() && b.memory_bytes() == sizeof(Brick));
        std::vector<u16> ref(kBrickVolume, 0);
        Lcg rng{7};
        // Values from a growing range push the width through 1, 2, 4, 8 and raw16.
        const u32 limits[] = {2, 4, 16, 256, 2000};
        const u32 widths[] = {1, 2, 4, 8, 16};
        for (u32 step = 0; step < 5; ++step) {
            for (u32 k = 0; k < 20000; ++k) {
                const u32 idx = rng.next() % kBrickVolume;
                const u16 v = static_cast<u16>(rng.next() % limits[step]);
                const u16 old = b.exchange(idx, v);
                VF_CHECK(t, old == ref[idx]);
                ref[idx] = v;
            }
            VF_CHECK(t, b.bits() == widths[step]);
        }
        bool same = true;
        u32 nonzero = 0;
        for (u32 i = 0; i < kBrickVolume; ++i) {
            same = same && b.get(i) == ref[i];
            nonzero += ref[i] != 0;
        }
        VF_CHECK(t, same);
        VF_CHECK(t, b.count_nonzero() == nonzero);
        std::vector<u16> decoded(kBrickVolume);
        b.decode(decoded.data());
        VF_CHECK(t, decoded == ref);
    }

    t.begin("voxel: brick fill, uniform collapse, compact");
    {
        Brick b;
        b.fill({0, 0, 0, 31, 31, 31}, 5);
        VF_CHECK(t, b.mode() == Brick::Mode::Uniform && b.count_nonzero() == kBrickVolume);
        b.fill({0, 0, 0, 3, 3, 3}, 0);
        VF_CHECK(t, b.mode() == Brick::Mode::Paletted && b.bits() == 1);
        VF_CHECK(t, b.count_nonzero() == kBrickVolume - 64);
        VF_CHECK(t, b.get(local_index(3, 3, 3)) == 0 && b.get(local_index(4, 3, 3)) == 5);
        // Writing the last odd voxel back collapses the brick to uniform immediately.
        b.fill({0, 0, 0, 3, 3, 3}, 5);
        VF_CHECK(t, b.mode() == Brick::Mode::Uniform);
        for (u32 i = 0; i < 64; ++i) {
            b.set(i, static_cast<u16>(i + 1)); // 64 values + background
        }
        VF_CHECK(t, b.bits() == 8);
        for (u32 i = 0; i < 64; ++i) {
            b.set(i, 5);
        }
        u16 v = 0;
        VF_CHECK(t, b.uniform_value(&v) && v == 5 && b.mode() == Brick::Mode::Uniform);
        // Compact narrows the width: 3 live values after many erased ones fit 2 bits.
        Brick c;
        for (u32 i = 0; i < 200; ++i) {
            c.set(i, static_cast<u16>(i + 1));
        }
        for (u32 i = 3; i < 200; ++i) {
            c.set(i, 0);
        }
        VF_CHECK(t, c.bits() == 8 && c.distinct_values() == 4);
        c.compact();
        VF_CHECK(t, c.bits() == 2 && c.distinct_values() == 4 && c.get(2) == 3 && c.get(3) == 0);
        VF_CHECK(t, c.palette() == std::vector<u16>({0, 1, 2, 3}));
    }

    t.begin("voxel: canonical form and hash do not depend on history");
    {
        Brick a, b;
        for (u32 i = 0; i < 1000; ++i) {
            a.set(i * 7 % kBrickVolume, static_cast<u16>(1 + i % 3));
        }
        // Same content, other history: through raw16 and back.
        for (u32 i = 0; i < 400; ++i) {
            b.set(kBrickVolume - 1 - i, static_cast<u16>(100 + i));
        }
        for (u32 i = 0; i < 400; ++i) {
            b.set(kBrickVolume - 1 - i, 0);
        }
        for (u32 i = 1000; i-- > 0;) {
            b.set(i * 7 % kBrickVolume, static_cast<u16>(1 + i % 3));
        }
        VF_CHECK(t, b.mode() == Brick::Mode::Raw16);
        std::vector<u16> scratch(kBrickVolume);
        VF_CHECK(t, a.hash(0, scratch.data()) == b.hash(0, scratch.data()));
        a.compact();
        b.compact();
        VF_CHECK(t, a.bits() == b.bits() && a.palette() == b.palette() && a.words() == b.words());
        VF_CHECK(t, a.hash(0, scratch.data()) == b.hash(0, scratch.data()));
        Brick c = a;
        c.set(5, 9);
        VF_CHECK(t, c.hash(0, scratch.data()) != a.hash(0, scratch.data()));
        // A raw brick that is uniform in fact hashes like a uniform brick.
        Brick u(4);
        std::vector<u16> many(kBrickVolume, 4);
        for (u32 i = 0; i < 300; ++i) {
            many[i] = static_cast<u16>(1000 + i);
        }
        Brick r;
        r.assign(many.data());
        VF_CHECK(t, r.mode() == Brick::Mode::Raw16);
        for (u32 i = 0; i < 300; ++i) {
            r.set(i, 4);
        }
        VF_CHECK(t, r.mode() == Brick::Mode::Raw16 && r.hash(0, scratch.data()) == u.hash(0, scratch.data()));
    }
}

void volume_tests(test::Runner& t) {
    t.begin("voxel: brick keys round-trip, negative coordinates");
    {
        const IVec3 samples[] = {{0, 0, 0}, {-1, -1, -1}, {5, -7, 3}, {-(1 << 20), (1 << 20) - 1, 0}};
        bool ok = true;
        for (const IVec3 b : samples) {
            ok = ok && brick_from_key(brick_key(b)) == b;
        }
        VF_CHECK(t, ok);
        VF_CHECK(t, brick_of({-1, 31, 32}) == (IVec3{-1, 0, 1}));
        VF_CHECK(t, brick_key({0, 0, 5}) < brick_key({0, 1, 0})); // Y-major order
    }

    t.begin("voxel: volume set/get/fill/count/bounds");
    {
        Volume v;
        VF_CHECK(t, v.count() == 0 && v.bounds().empty() && v.get({-100, 3, 9}) == 0);
        VF_CHECK(t, v.set({-1, -1, -1}, 3) == 0 && v.get({-1, -1, -1}) == 3 && v.count() == 1);
        VF_CHECK(t, v.bounds() == IBox::point({-1, -1, -1}));
        v.fill_box({{-10, 0, 0}, {40, 4, 2}}, 2); // spans 3 bricks in X
        VF_CHECK(t, v.count() == 1 + 51u * 5 * 3 && v.brick_count() == 4);
        VF_CHECK(t, v.bounds() == (IBox{{-10, -1, -1}, {40, 4, 2}}));
        VF_CHECK(t, v.get({40, 4, 2}) == 2 && v.get({41, 4, 2}) == 0);
        // Erasing removes bricks: empty bricks are never stored.
        v.fill_box({{-64, -64, -64}, {63, 63, 63}}, 0);
        VF_CHECK(t, v.count() == 0 && v.brick_count() == 0 && v.memory_bytes() == 0);
        // Erasing in empty space creates nothing.
        v.set({500, 500, 500}, 0);
        VF_CHECK(t, v.brick_count() == 0);
        // A full brick is uniform and costs a few bytes.
        v.fill_box({{0, 0, 0}, {31, 31, 31}}, 7);
        VF_CHECK(t, v.brick_count() == 1 && v.find_brick({0, 0, 0})->mode() == Brick::Mode::Uniform);
    }

    t.begin("voxel: read_box layout (X, then Z, then Y)");
    {
        Volume v;
        v.set({1, 0, 0}, 1);
        v.set({0, 0, 1}, 2);
        v.set({0, 1, 0}, 3);
        v.set({33, 1, 1}, 4);
        std::vector<u16> out(2 * 2 * 2, 99);
        v.read_box({{0, 0, 0}, {1, 1, 1}}, out.data());
        VF_CHECK(t, out == std::vector<u16>({0, 1, 2, 0, 3, 0, 0, 0}));
        std::vector<u16> wide(40 * 2 * 2, 99);
        v.read_box({{-3, 0, 0}, {36, 1, 1}}, wide.data());
        // (33,1,1): y=1 → layer 1 (80), z=1 → row 1 (40), x=33 → 36.
        VF_CHECK(t, wide[80 + 40 + 36] == 4 && wide[0] == 0 && wide[4] == 1);
    }

    t.begin("voxel: volume hash is content-only; journal restores");
    {
        Volume a, b;
        a.fill_box({{-5, -5, -5}, {40, 10, 3}}, 1);
        a.set({0, 0, 0}, 2);
        b.set({0, 0, 0}, 2);
        b.fill_box({{-5, -5, -5}, {40, 10, 3}}, 1);
        b.set({0, 0, 0}, 2);
        b.set({100, 100, 100}, 5);
        b.set({100, 100, 100}, 0);
        VF_CHECK(t, a.hash() == b.hash() && a.count() == b.count());
        b.compact();
        VF_CHECK(t, a.hash() == b.hash());
        b.set({1, 1, 1}, 3);
        VF_CHECK(t, a.hash() != b.hash());

        const u64 before = a.hash();
        BrickJournal j;
        a.attach_journal(&j);
        a.fill_box({{0, 0, 0}, {70, 2, 2}}, 9); // touches 3 bricks, one of them new
        a.set({0, 0, 0}, 4);                    // same brick again: recorded once
        a.attach_journal(nullptr);
        VF_CHECK(t, j.entries.size() == 3 && j.entries[0].existed && !j.entries[2].existed);
        VF_CHECK(t, a.hash() != before);
        for (auto it = j.entries.rbegin(); it != j.entries.rend(); ++it) {
            a.put_brick(brick_from_key(it->key), it->existed ? it->before : Brick{});
        }
        VF_CHECK(t, a.hash() == before && a.count() == b.count());
    }
}

} // namespace

void run_voxel_tests(test::Runner& t) {
    brick_tests(t);
    volume_tests(t);
}
