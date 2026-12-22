// Chunks of the voxel world (docs/architecture/05-rendering.md, ADR-053): vertex pulling, one indirect
// draw for everything visible, pictures from a buffer (variant and turn chosen per voxel here, so
// greedy quads stay large), voxel AO, sun and sky, distance haze. Also the sky behind it.
import common;

static const uint kOccupancyWords = 1229; // mesh::kOccupancyWords
static const uint kNoLayer = 0xFFFF;

struct Item { // render/world_meshes.h
    int3 origin; // of the chunk, relative to WorldFrame.anchor
    uint kind;   // 0 cubes, 1 lid of the cut, 2 block models
    uint* data;  // occupancy bits (only cubes), then quads
    uint* light; // null: light_value everywhere
    uint light_value;
    uint3 pad;
};
struct StateLook { // render/world_textures.h
    uint face[6];
    uint color;
    uint light;
};
struct ModelQuad { // render/world_textures.h
    float3 corner;
    uint layer;
    float3 right;
    uint state;
    float3 down;
    uint face;
    float2 uv, uv_right, uv_down, pad;
};
struct WorldFrame { // render/renderer.cpp
    float4x4 view_proj;
    float4x4 inv_view_proj;
    float4 eye;     // relative to the anchor; w: 1 = orthographic
    float4 forward; // w: distance at which haze is strong
    float4 sun;     // towards it
    int4 anchor;    // w: voxels at this height and above are cut away (relative)
    uint4 options;  // x: AO, y: side of the pictures, z: texels per layer, w: 1 = cut open
    Item* items;
    StateLook* states;
    uint* texels;
    ModelQuad* quads;
};
[[vk::push_constant]] ConstantBuffer<WorldFrame*> frame;

static const float3 kNormal[6] = { float3(1, 0, 0), float3(-1, 0, 0), float3(0, 1, 0),
                                   float3(0, -1, 0), float3(0, 0, 1), float3(0, 0, -1) };
static const float3 kU[3] = { float3(0, 1, 0), float3(1, 0, 0), float3(1, 0, 0) };
static const float3 kV[3] = { float3(0, 0, 1), float3(0, 0, 1), float3(0, 1, 0) };
static const bool kUVOutward[3] = { true, false, true };
// The picture as seen from outside: right and down.
static const float3 kRight[6] = { float3(0, 0, -1), float3(0, 0, 1), float3(1, 0, 0),
                                  float3(1, 0, 0), float3(1, 0, 0), float3(-1, 0, 0) };
static const float3 kDown[6] = { float3(0, -1, 0), float3(0, -1, 0), float3(0, 0, 1),
                                 float3(0, 0, -1), float3(0, -1, 0), float3(0, -1, 0) };

struct VsOut {
    float4 position : SV_Position;
    float3 local;
    nointerpolation uint face : FACE;
    nointerpolation uint state : STATE;
    nointerpolation uint item : ITEM;
    nointerpolation uint layer : LAYER; // of a block model
    nointerpolation int3 cell : CELL;
    nointerpolation float3 normal : NORMAL;
    float2 uv : UV;
};

[shader("vertex")]
VsOut vs_main(uint vid : SV_VulkanVertexID, uint iid : SV_VulkanInstanceID) {
    WorldFrame* f = frame;
    const Item item = f.items[iid];
    const uint at = (item.kind != 0 ? 0 : kOccupancyWords) + vid / 6 * 2;
    const uint a = item.data[at], b = item.data[at + 1];
    const float3 p = float3(a & 31, (a >> 5) & 31, (a >> 10) & 31);
    VsOut o;
    o.item = iid;
    if (item.kind == 2) {
        const ModelQuad m = f.quads[b];
        static const float2 kCorners[6] = { float2(0, 0), float2(1, 0), float2(1, 1), float2(0, 0), float2(1, 1), float2(0, 1) };
        const float2 c = kCorners[vid % 6]; // down, right
        o.local = p + m.corner + m.down * c.x + m.right * c.y;
        o.position = mul(f.view_proj, float4(o.local + float3(item.origin), 1.0));
        o.face = m.face;
        o.state = m.state;
        o.layer = m.layer;
        o.cell = int3(p);
        o.normal = normalize(cross(m.down, m.right));
        o.uv = m.uv + m.uv_down * c.x + m.uv_right * c.y;
        return o;
    }
    const float w = float(((a >> 15) & 31) + 1), h = float(((a >> 20) & 31) + 1);
    const uint face = (a >> 25) & 7, axis = face >> 1;
    const bool positive = (face & 1) == 0;
    static const float2 kCcw[6] = { float2(0, 0), float2(1, 0), float2(1, 1), float2(0, 0), float2(1, 1), float2(0, 1) };
    static const float2 kCw[6] = { float2(0, 0), float2(1, 1), float2(1, 0), float2(0, 0), float2(0, 1), float2(1, 1) };
    const float2 uv = positive == kUVOutward[axis] ? kCcw[vid % 6] : kCw[vid % 6];
    o.layer = kNoLayer;
    o.cell = int3(0);
    o.normal = kNormal[face];
    o.uv = float2(0);
    o.local = p + kU[axis] * (uv.x * w) + kV[axis] * (uv.y * h) + (positive ? kNormal[face] : float3(0));
    o.position = mul(f.view_proj, float4(o.local + float3(item.origin), 1.0));
    o.face = face;
    o.state = b & 0xFFFF;
    return o;
}

uint hash(int3 c, uint salt) {
    uint h = uint(c.x) * 73856093u ^ uint(c.y) * 19349663u ^ uint(c.z) * 83492791u ^ salt * 2654435761u;
    h = (h ^ (h >> 15)) * 0x85ebca6bu;
    h = (h ^ (h >> 13)) * 0xc2b2ae35u;
    return h ^ (h >> 16);
}

bool occupied(Item item, int3 padded, int cut) {
    const int3 c = clamp(padded, int3(0), int3(33));
    if (c.y - 1 + item.origin.y >= cut) {
        return false;
    }
    const uint i = uint(c.x + 34 * (c.z + 34 * c.y));
    return ((item.data[i >> 5] >> (i & 31)) & 1) != 0;
}

float ambient_occlusion(Item item, float3 local, uint face, int cut) {
    const uint axis = face >> 1;
    const float3 n = kNormal[face], tu = kU[axis], tv = kV[axis];
    const int3 air = int3(floor(local - n * 0.5 + n)) + 1;
    const float fu = frac(dot(local, tu)), fv = frac(dot(local, tv));
    float ao[4];
    for (int k = 0; k < 4; ++k) {
        const int3 du = int3(tu) * ((k & 1) != 0 ? 1 : -1), dv = int3(tv) * ((k & 2) != 0 ? 1 : -1);
        const bool s1 = occupied(item, air + du, cut), s2 = occupied(item, air + dv, cut),
                   c = occupied(item, air + du + dv, cut);
        ao[k] = (s1 && s2) ? 0.0 : 3.0 - float(int(s1) + int(s2) + int(c));
    }
    return lerp(lerp(ao[0], ao[1], fu), lerp(ao[2], ao[3], fu), fv) / 3.0;
}

uint light_bits(Item item, int3 local) {
    if (item.light == nullptr) {
        return item.light_value;
    }
    const uint3 c = uint3(clamp(local + 2, int3(0), int3(35))), b = c >> 2, i = c & 3;
    const uint e = item.light[b.x + 9 * (b.z + 9 * b.y)];
    if (e >> 31 != 0) {
        return e & 0xFFFF;
    }
    const uint k = i.x | i.z << 2 | i.y << 4;
    return (item.light[e + (k >> 1)] >> ((k & 1) * 16)) & 0xFFFF;
}
float4 light_of(uint v) { // rgb of lamps, a: sky
    return float4((v >> 4) & 15, (v >> 8) & 15, (v >> 12) & 15, v & 15) / 15.0;
}
// Between the centres of the four cells in front of the face; walls do not count.
float4 smooth_light(Item item, float3 local, uint face) {
    const uint axis = face >> 1;
    const float3 n = kNormal[face], tu = kU[axis], tv = kV[axis];
    const float3 q = local + n * 0.5 - (tu + tv) * 0.5;
    const float fu = frac(dot(q, tu)), fv = frac(dot(q, tv));
    const int3 base = int3(floor(q));
    float4 sum = float4(0);
    float weight = 0;
    for (int k = 0; k < 4; ++k) {
        const int3 c = base + int3(tu) * (k & 1) + int3(tv) * (k >> 1);
        if (!occupied(item, c + 1, 1 << 30)) {
            const float w = ((k & 1) != 0 ? fu : 1.0 - fu) * ((k >> 1) != 0 ? fv : 1.0 - fv) + 1e-3;
            sum += light_of(light_bits(item, c)) * w;
            weight += w;
        }
    }
    return weight > 0 ? sum / weight : float4(0);
}

float4 unpack(uint c) {
    return float4(srgb_to_linear(float3(c & 255, (c >> 8) & 255, (c >> 16) & 255) / 255.0), float(c >> 24) / 255.0);
}

float4 texel(WorldFrame* f, uint layer, uint level, float2 uv) {
    const uint side = max(f.options.y >> level, 1u);
    uint at = layer * f.options.z;
    for (uint i = 0; i < level; ++i) {
        const uint s = f.options.y >> i;
        at += s * s;
    }
    const uint2 p = min(uint2(uv * float(side)), uint2(side - 1));
    return unpack(f.texels[at + p.y * side + p.x]);
}

float3 sky(WorldFrame* f, float3 d) {
    const float up = saturate(d.y);
    float3 c = lerp(float3(0.62, 0.74, 0.86), float3(0.16, 0.34, 0.68), pow(up, 0.6));
    c = lerp(c, float3(0.42, 0.47, 0.52), saturate(-d.y * 3.0)); // below the horizon
    const float k = saturate(dot(d, f.sun.xyz));
    return c + float3(1.0, 0.85, 0.6) * (pow(k, 64.0) * 0.25 + smoothstep(0.9994, 0.9997, k) * 4.0);
}

[shader("fragment")]
float4 fs_main(VsOut i) : SV_Target {
    WorldFrame* f = frame;
    const Item item = f.items[i.item];
    const bool model = item.kind == 2;
    const float3 n = i.normal;
    const int3 inside = model ? i.cell : int3(floor(i.local - n * 0.5));
    const int3 cell = inside + item.origin;
    const float3 dx = ddx(i.local), dy = ddy(i.local);
    const float2 uvx = ddx(i.uv), uvy = ddy(i.uv);
    if (cell.y >= f.anchor.w) {
        discard;
    }
    const StateLook look = f.states[i.state];
    const uint entry = model ? i.layer : look.face[i.face];
    const uint h = hash(cell + f.anchor.xyz, i.state);
    float4 color;
    if ((entry & 0xFFFF) == kNoLayer) {
        color = unpack(look.color);
        color.rgb *= 0.92 + 0.16 * float(h & 255) / 255.0;
    } else {
        float2 uv = model ? clamp(i.uv, 0.0, 0.99999)
                          : frac(float2(dot(i.local, kRight[i.face]), dot(i.local, kDown[i.face])));
        if ((entry & (2u << 24)) != 0) { // the block lies on its side
            uv = uv.yx;
        }
        const uint turn = (entry & (1u << 24)) != 0 ? (h >> 8) & 3 : 0;
        uv = turn == 1 ? float2(uv.y, 1.0 - uv.x) : turn == 2 ? 1.0 - uv : turn == 3 ? float2(1.0 - uv.y, uv.x) : uv;
        const uint layer = (entry & 0xFFFF) + h % max((entry >> 16) & 255, 1u);
        // Texels per pixel, between the wide and the narrow side of the footprint.
        const float size = float(f.options.y);
        const float2 g = (model ? float2(length(uvx), length(uvy)) : float2(length(dx), length(dy))) * size;
        const float lod = clamp(log2(max(sqrt(g.x * g.y), max(g.x, g.y) * 0.35)), 0.0, log2(size));
        const uint level = uint(lod);
        color = texel(f, layer, level, uv);
        if (frac(lod) > 0.0 && level < uint(log2(size) + 0.5)) {
            color = lerp(color, texel(f, layer, level + 1, uv), frac(lod));
        }
        // Glass and far leaves: some of the pixels, in a fixed pattern on the screen.
        static const float kDither[16] = { 0.03, 0.53, 0.16, 0.66, 0.78, 0.28, 0.91, 0.41,
                                           0.22, 0.72, 0.09, 0.59, 0.97, 0.47, 0.84, 0.34 };
        const uint2 px = uint2(i.position.xy) & 3;
        if ((model || (look.light >> 24 & 1) != 0) && color.a < kDither[px.y * 4 + px.x]) {
            discard;
        }
    }
    const float3 at = i.local + float3(item.origin);
    float ao = 1.0;
    if (item.kind == 0 && f.options.x != 0) {
        ao = 0.45 + 0.55 * ambient_occlusion(item, i.local, i.face, f.anchor.w);
    }
    const float3 ambient = lerp(float3(0.30, 0.28, 0.26), float3(0.46, 0.53, 0.64), n.y * 0.5 + 0.5);
    const float4 light = item.kind == 0 ? smooth_light(item, i.local, i.face) : light_of(light_bits(item, inside));
    float4 level = light * (0.25 + 0.75 * light); // dark falls off faster than linear
    // All channels lose the same per step, so a warm lamp would turn red far away: give back what the
    // brightest one has lost, and let it alone say how bright it is.
    const float strongest = max(light.r, max(light.g, light.b));
    level.rgb = (light.rgb + 1.0 - strongest) * strongest * (0.25 + 0.75 * strongest);
    // The sun reaches only what sees the sky.
    const float3 sun = float3(1.0, 0.93, 0.8) * 0.85 * saturate(dot(n, f.sun.xyz)) * smoothstep(0.86, 1.0, light.a);
    const float dark = f.options.w != 0 ? 0.30 : 0.035; // rooms opened by the cut stay readable
    float3 c = color.rgb * (max(ambient * level.a, float3(dark)) + sun + level.rgb * 1.15) * ao;
    if (item.kind == 1) { // cut stone: flat and dark, so that rooms stand out
        c = color.rgb * 0.22;
    }
    const float3 glow = float3(look.light & 255, (look.light >> 8) & 255, (look.light >> 16) & 255) / 15.0;
    c = max(c, color.rgb * glow * 1.2);
    const float3 away = at - f.eye.xyz;
    const float distance = f.eye.w != 0 ? 0.0 : length(away) / f.forward.w;
    const float haze = 1.0 - exp(-distance * distance * 1.5);
    const float3 d = normalize(away);
    c = lerp(c, sky(f, normalize(float3(d.x, max(d.y, 0.02), d.z))), haze);
    return float4(c, 1.0);
}

struct SkyOut {
    float4 position : SV_Position;
    float2 ndc;
};
[shader("vertex")]
SkyOut vs_sky(uint vid : SV_VulkanVertexID) {
    SkyOut o;
    o.ndc = float2(vid == 1 ? 3.0 : -1.0, vid == 2 ? 3.0 : -1.0);
    o.position = float4(o.ndc, 0.0, 1.0);
    return o;
}
[shader("fragment")]
float4 fs_sky(SkyOut i) : SV_Target {
    WorldFrame* f = frame;
    const float4 a = mul(f.inv_view_proj, float4(i.ndc, 1.0, 1.0)), b = mul(f.inv_view_proj, float4(i.ndc, 0.0, 1.0));
    const float3 d = f.eye.w != 0 ? f.forward.xyz : normalize(b.xyz / b.w - a.xyz / a.w);
    return float4(sky(f, d), 1.0);
}
