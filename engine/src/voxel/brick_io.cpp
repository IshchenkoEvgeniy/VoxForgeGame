#include "voxel/brick_io.h"

#include <algorithm>
#include <format>

namespace vf::voxel {

void write_brick(const Brick& b, ByteWriter& w) {
    u16 u = 0;
    if (b.mode() == Brick::Mode::Uniform && b.uniform_value(&u)) {
        w.put<u8>(0);
        w.put<u16>(u);
        return;
    }
    if (b.mode() == Brick::Mode::Paletted) {
        w.put<u8>(1);
        w.put<u8>(static_cast<u8>(b.bits()));
        w.put<u16>(static_cast<u16>(b.palette().size()));
        w.bytes(b.palette().data(), b.palette().size() * sizeof(u16));
        w.bytes(b.words().data(), b.words().size() * sizeof(u64));
        return;
    }
    w.put<u8>(2);
    w.bytes(b.raw().data(), kBrickVolume * sizeof(u16));
}

bool read_brick(ByteReader& r, Brick* out, u16* scratch, std::string* error) {
    const u8 mode = r.get<u8>();
    if (!r.ok()) {
        *error = "truncated brick";
        return false;
    }
    if (mode == 0) {
        const u16 v = r.get<u16>();
        if (!r.ok()) {
            *error = "truncated uniform brick";
            return false;
        }
        *out = Brick(v);
        return true;
    }
    if (mode == 1) {
        const u32 bits = r.get<u8>();
        const u32 count = r.get<u16>();
        if (!r.ok() || (bits != 1 && bits != 2 && bits != 4 && bits != 8) || count == 0 ||
            count > (1u << bits)) {
            *error = std::format("bad paletted brick header (bits {}, palette {})", bits, count);
            return false;
        }
        u16 palette[256];
        if (!r.bytes(palette, count * sizeof(u16))) {
            *error = "truncated brick palette";
            return false;
        }
        const u32 per_word = 64 / bits;
        const u64 mask = (u64{1} << bits) - 1;
        for (u32 wi = 0; wi < kBrickVolume / per_word; ++wi) {
            const u64 word = r.get<u64>();
            if (!r.ok()) {
                *error = "truncated brick indices";
                return false;
            }
            for (u32 k = 0; k < per_word; ++k) {
                const u32 pi = static_cast<u32>((word >> (k * bits)) & mask);
                if (pi >= count) {
                    *error = std::format("brick index {} outside its palette of {}", pi, count);
                    return false;
                }
                scratch[wi * per_word + k] = palette[pi];
            }
        }
        out->assign(scratch);
        return true;
    }
    if (mode == 2) {
        if (!r.bytes(scratch, kBrickVolume * sizeof(u16))) {
            *error = "truncated raw brick";
            return false;
        }
        out->assign(scratch);
        return true;
    }
    *error = std::format("unknown brick mode {}", mode);
    return false;
}

} // namespace vf::voxel
