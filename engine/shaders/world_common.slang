// What the shaders of the world share (world.slang, entity.slang).
module world_common;
import common;

// A pixel that may be left out: holes in leaves, the edge of the far land. By the mask and never by `discard`:
// an integrated AMD card hung in the pass that had it (docs/architecture/05-rendering.md).
public struct Pixel {
    public float4 color : SV_Target;
    public uint mask : SV_Coverage;
};
public Pixel pixel(float4 color, bool gone) {
    Pixel p;
    p.color = color;
    p.mask = gone ? 0 : 1;
    return p;
}

public struct Item { // render/world_meshes.h
    public int3 origin; // of the chunk, relative to WorldFrame.anchor
    public uint kind;   // 0 cubes, 1 lid of the cut, 2 block models, 3 fluids
    public uint* data;  // occupancy bits (only cubes), then quads
    public uint* light; // null: light_value everywhere
    public uint light_value;
    public uint3 pad;
};
public struct StateLook { // render/world_textures.h
    public uint face[6];
    public uint color;
    public uint light;
};
public struct ModelQuad { // render/world_textures.h
    public float3 corner;
    public uint layer;
    public float3 right;
    public uint state;
    public float3 down;
    public uint face;
    public float2 uv, uv_right, uv_down, pad;
};
public struct WorldFrame { // render/renderer.cpp
    public float4x4 view_proj;
    public float4x4 inv_view_proj;
    public float4 eye;     // relative to the anchor; w: 1 = orthographic
    public float4 forward; // w: distance at which haze is strong
    public float4 light;   // towards the sun or the moon, whichever lights the world
    public int4 anchor;    // w: voxels at this height and above are cut away (relative)
    public float4 fog;     // x: metres aside, y: metres up and down at which it hides everything; 0: none; z: metres aside where chunks end
                           // and the far land takes over, w: how wide the change is, 0: at once
    public uint4 options;  // x: AO, y: side of the pictures, z: texels per layer, w: 1 = cut open
    public int4 mark;      // xyz: the marked voxel, relative; w: 1 = there is one
    public float4 cracks;  // x: 0 none .. 1 about to break; y: metres at which plants are gone, 0: never; z: seconds, for waves
    public float4 fluid;   // rgb: of the fluid the eye is in; w: how much of it a metre hides, 0: in the air
    // The sky (render/sky.h).
    public float4 to_sun;  // w: how bright its disc is
    public float4 direct;  // rgb: of the light; w: stars and the moon
    public float4 below, above; // rgb: light from everywhere on faces that look down and up; above.w: brightness of the whole
    public float4 ground, horizon, zenith, dusk; // rgb
    public Item* items;
    public StateLook* states;
    public uint* texels;
    public ModelQuad* quads;
    // Shadows of the sun (render/renderer.cpp, ADR-083).
    public float* shadow_map; // the maps one after another
    public uint2 shadow_pad;
    public float4x4 shadow_proj[3];
    public float4 shadow; // xyz: metres around the eye that each map covers; w: how much round shadows fade
    public uint4 shadow_size; // x: how many maps, 0: none; y: side of one
    // Weather and carried lights (render/air_draw.h, ADR-094). All 0: as if there were none.
    public float4 weather; // x: clouds, y: rain, z: snow that falls, w: lightning, each 0..1
    public float4 ground_look; // x: wet, y: white with snow; what lies under the open sky
    public float4 wind;    // xz: where to, strength 0..1; yw: how far the clouds have gone at the eye, metres, wrapped
    public Air* air;
    public uint2 air_pad;
};
public struct CarriedLight {
    public float4 at;    // relative to the anchor; w: radius
    public float4 color;
    public int4 corner;  // of its grid, relative to the anchor
};
public struct Air { // render/air_draw.cpp
    public float4 drift; // xyz: how far the drops have gone within their box; w: seconds
    public float4 bolt;  // xyz: its foot relative to the anchor, w: 1 = there is one
    public int4 roofs_at; // xz: first column, relative; w: lights
    public float4 eye;    // xyz: within the box of the drops
    public CarriedLight lights[8];
    public float roofs[4096]; // 64 x 64 columns: nothing falls below, relative to the anchor
    public uint reach[65536]; // 8 grids of 32^3 bytes: how much of a light gets to a cell, 0 walls
};
// The lights that are carried around, at a face or (n = 0) in the air.
public float3 carried_light(WorldFrame* f, float3 p, float3 n) {
    float3 sum = float3(0.0);
    if (f.air == nullptr) {
        return sum;
    }
    const uint count = uint(f.air.roofs_at.w);
    for (uint k = 0; k < count; ++k) {
        const CarriedLight l = f.air.lights[k];
        const float3 to = l.at.xyz - p;
        const float away = length(to);
        if (away >= l.at.w) {
            continue;
        }
        // Between the cells around the point; walls do not count.
        const float3 q = p + n * 0.5 - float3(l.corner.xyz) - 0.5;
        const int3 base = int3(floor(q));
        const float3 part = q - float3(base);
        float seen = 0.0, weight = 0.0;
        for (int i = 0; i < 8; ++i) {
            const int3 d = int3(i & 1, (i >> 1) & 1, i >> 2), c = base + d;
            if (all(c >= 0) && all(c < 32)) {
                const uint at = k * 32768 + uint(c.x + 32 * (c.z + 32 * c.y));
                const uint v = f.air.reach[at >> 2] >> ((at & 3) * 8) & 255;
                if (v != 0) {
                    const float3 s = lerp(1.0 - part, part, float3(d));
                    const float w = s.x * s.y * s.z + 1e-4;
                    seen += float(v - 1) / 254.0 * w;
                    weight += w;
                }
            }
        }
        if (weight > 0.0) {
            const float fall = 1.0 - away / l.at.w;
            const float front = any(n != 0.0) ? 0.3 + 0.7 * saturate(dot(n, to / max(away, 0.05))) : 0.8;
            sum += l.color.rgb * (fall * fall * 1.5 * front * seen / weight);
        }
    }
    return sum;
}
public float4 light_of(uint v) { // rgb of lamps, a: sky
    return float4((v >> 4) & 15, (v >> 8) & 15, (v >> 12) & 15, v & 15) / 15.0;
}

// What comes from the whole sky to a face; `up`: y of its normal.
public float3 ambient_light(WorldFrame* f, float up) {
    return lerp(f.below.rgb, f.above.rgb, up * 0.5 + 0.5);
}
// Of the sun or the moon. It reaches only what sees the sky; `open`: how much of the sky, light_of().a.
public float3 direct_light(WorldFrame* f, float3 n, float open) {
    return f.direct.rgb * saturate(dot(n, f.light.xyz)) * smoothstep(0.86, 1.0, open);
}

// How much of the sun the shadow maps let through to a point, 0..1. `known`: how far that counts, it fades
// towards the end of the last map.
float sun_visible(WorldFrame* f, float3 p, float3 n, float away, out float known) {
    known = 0.0;
    const uint count = f.shadow_size.x, side = f.shadow_size.y;
    const float3 reach = f.shadow.xyz;
    const uint i = away < reach.x * 0.95 ? 0 : away < reach.y * 0.95 ? 1 : 2;
    const float far = i == 0 ? reach.x : i == 1 ? reach.y : reach.z;
    if (i >= count || away >= far * 0.95) {
        return 1.0;
    }
    known = i + 1 == count ? 1.0 - smoothstep(0.75, 0.95, away / far) : 1.0;
    // Off the face by as much as the samples lie aside: a face never shades itself.
    const float4 q = float4(p + n * (2.0 * far / float(side) * 2.2 + 0.01), 1.0);
    const float3 c = i == 0 ? mul(f.shadow_proj[0], q).xyz : i == 1 ? mul(f.shadow_proj[1], q).xyz : mul(f.shadow_proj[2], q).xyz;
    const float2 at = (c.xy * 0.5 + 0.5) * float(side) - 0.5;
    const float2 base = floor(at + 0.5), part = at + 0.5 - base;
    // 2 x 2 samples wide, sliding. The sphere of `far` lies inside of the map.
    const uint2 t = uint2(clamp(base, 1.0, float(side - 2)));
    const uint first = i * side * side + t.y * side + t.x;
    float sum = 0.0;
    for (int y = -1; y <= 1; ++y) {
        const uint row = uint(int(first) + y * int(side));
        const float w = y < 0 ? 1.0 - part.y : y > 0 ? part.y : 1.0;
        const float3 depth = float3(f.shadow_map[row - 1], f.shadow_map[row], f.shadow_map[row + 1]);
        sum += dot(float3(c.z >= depth), float3(1.0 - part.x, 1.0, part.x)) * w;
    }
    return sum / 4.0;
}
// How far shadow maps say what is in the sun here.
public float shadows_known(WorldFrame* f, float away) {
    return f.shadow_size.x == 0 ? 0.0 : 1.0 - smoothstep(0.75, 0.95, away / f.shadow[f.shadow_size.x - 1]);
}
// direct_light with the shadows at a point relative to the anchor. Where they are known, the sun also comes in
// from the side: under trees and through windows, but not deep into caves.
public float3 sun_light(WorldFrame* f, float3 p, float3 n, float open) {
    const float front = saturate(dot(n, f.light.xyz));
    if (front <= 0.0 || open <= 0.2) {
        return float3(0.0);
    }
    float part = smoothstep(0.86, 1.0, open);
    if (f.shadow_size.x != 0) {
        float known;
        const float seen = sun_visible(f, p, n, length(p - f.eye.xyz), known);
        part = lerp(part, smoothstep(0.2, 0.5, open) * seen, known);
    }
    return f.direct.rgb * front * part;
}

public float4 unpack(uint c) {
    return float4(srgb_to_linear(float3(c & 255, (c >> 8) & 255, (c >> 16) & 255) / 255.0), float(c >> 24) / 255.0);
}

static const float kDither[16] = { 0.03, 0.53, 0.16, 0.66, 0.78, 0.28, 0.91, 0.41,
                                   0.22, 0.72, 0.09, 0.59, 0.97, 0.47, 0.84, 0.34 };
// A fixed pattern on the screen, 0..1.
public float dither(float4 position) {
    const uint2 px = uint2(position.xy) & 3;
    return kDither[px.y * 4 + px.x];
}
// Of a pixel in the strip where chunks change into the far land: does it belong to the far land?
public bool is_far(WorldFrame* f, float3 away, float4 position) {
    return f.fog.w > 0 && (length(away.xz) - f.fog.z + f.fog.w) / f.fog.w > dither(position);
}

// How much of the sky covers something at `away` from the eye: a light haze everywhere, and the fog that
// closes before the edge of the loaded world.
public float haze(WorldFrame* f, float3 away) {
    if (f.fluid.w > 0) {
        return 1.0 - exp(-length(away) * f.fluid.w);
    }
    if (f.eye.w != 0) {
        return 0.0;
    }
    const float distance = length(away) / f.forward.w;
    const float edge = f.fog.x > 0 ? max(smoothstep(0.45, 0.97, length(away.xz) / f.fog.x),
                                         smoothstep(0.6, 0.97, abs(away.y) / f.fog.y)) : 0.0;
    return max(1.0 - exp(-distance * distance * 1.5), edge);
}

public float3 sky(WorldFrame* f, float3 d) {
    if (f.fluid.w > 0) {
        return f.fluid.rgb;
    }
    return open_sky(f, d);
}
public float3 open_sky(WorldFrame* f, float3 d) {
    const float up = saturate(d.y);
    const float side = dot(d, f.to_sun.xyz);
    float3 c = lerp(f.horizon.rgb, f.zenith.rgb, pow(up, 0.6));
    c = lerp(c, f.dusk.rgb, pow(saturate(side * 0.5 + 0.5), 3.0) * pow(1.0 - up, 5.0) * saturate(dot(f.dusk.rgb, float3(1.0))) * 0.85);
    c = lerp(c, f.ground.rgb, saturate(-d.y * 3.0)); // below the horizon
    const float k = saturate(side);
    return c + float3(1.0, 0.85, 0.6) * (pow(k, 64.0) * 0.25 + smoothstep(0.9994, 0.9997, k) * 4.0) * f.to_sun.w;
}
// The moon and the stars; only where nothing stands before the sky.
public float3 night_sky(WorldFrame* f, float3 d) {
    if (f.direct.w <= 0.0 || f.fluid.w > 0) {
        return float3(0.0);
    }
    const float3 m = -f.to_sun.xyz;
    const float3 right = normalize(cross(float3(0.0, 0.0, 1.0), m)), over = cross(m, right);
    const float2 at = float2(dot(d, right), dot(d, over)) / 0.042; // -1..1 over the disc
    const float k = dot(d, m), disc = k > 0.0 ? 1.0 - smoothstep(0.94, 1.0, length(at)) : 0.0;
    float dark = 0.0; // seas
    dark = max(dark, 1.0 - smoothstep(0.20, 0.42, length(at - float2(-0.30, 0.28))));
    dark = max(dark, 1.0 - smoothstep(0.16, 0.34, length(at - float2(0.34, 0.10))));
    dark = max(dark, 1.0 - smoothstep(0.10, 0.30, length(at - float2(-0.02, -0.46))));
    float3 c = float3(0.80, 0.84, 0.90) * (1.0 - 0.35 * dark) * disc + float3(0.10, 0.13, 0.20) * pow(saturate(k), 90.0) * 0.5;
    // A star in some cells of a cube around the eye. They go with the sky, from east to west.
    const float3 q = float3(dot(d, right), dot(d, over), dot(d, m));
    const float3 a = abs(q);
    const float most = max(a.x, max(a.y, a.z));
    const uint side = most == a.x ? (q.x > 0 ? 0 : 1) : most == a.y ? (q.y > 0 ? 2 : 3) : (q.z > 0 ? 4 : 5);
    const float2 uv = (side < 2 ? q.yz : side < 4 ? q.xz : q.xy) / most * 48.0;
    const int2 cell = int2(floor(uv));
    uint h = uint(cell.x + 64) * 0x9E3779B1u ^ uint(cell.y + 64) * 0x85EBCA77u ^ (side + 1) * 0xC2B2AE3Du;
    h = (h ^ (h >> 15)) * 0x2C1B3C6Du;
    h = (h ^ (h >> 12)) * 0x297A2D39u;
    h ^= h >> 15;
    if ((h & 7) == 0) {
        const float2 middle = 0.2 + 0.6 * float2(float(h >> 3 & 255), float(h >> 11 & 255)) / 255.0;
        const float size = float(h >> 19 & 255) / 255.0;
        const float near = 1.0 - smoothstep(0.03, 0.05 + 0.05 * size, length(uv - float2(cell) - middle));
        const float3 tint = lerp(float3(0.75, 0.85, 1.0), float3(1.0, 0.9, 0.75), float(h >> 27) / 31.0);
        c += tint * near * (0.15 + 0.75 * size * size) * (1.0 - disc);
    }
    return c * f.direct.w * smoothstep(-0.02, 0.12, d.y);
}
