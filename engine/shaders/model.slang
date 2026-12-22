// Voxel model in the viewport, Solid shading: palette colour, key + fill light, voxel AO.
// Vertex pulling: 6 vertices per 8-byte quad (docs/architecture/05-rendering.md); no vertex
// buffers. One draw per brick and face group: push.origin_base.w points at the brick's arena range
// (occupancy bits, then quads), firstVertex selects the face group.
import common;

static const uint kOccupancyWords = 1229; // mesh::kOccupancyWords

struct Instance { // render/renderer.cpp, InstanceData: rest -> posed model space
    float4 row[3];
    float4 tint; // colour of a ghost, its opacity
};

// 48 bytes; the int4 first keeps the layout identical in C++ (render/renderer.cpp, ModelPush).
struct Push {
    int4 origin_base; // xyz: brick corner in model voxels (part offset applied); w: arena word offset
    FrameData* frame;
    uint* arena;
    uint* palette;    // RGBA8 per palette index (sRGB)
    Instance* instance;
};
[[vk::push_constant]] Push push;

struct VsOut {
    float4 position : SV_Position;
    float3 local;                       // brick-local position, voxels (0..32)
    nointerpolation uint face : FACE;
    nointerpolation uint color : COLOR;
    float3 world;                       // model voxels, at rest
    nointerpolation float3 normal : NORMAL; // posed
};

static const float3 kNormal[6] = { float3(1, 0, 0), float3(-1, 0, 0), float3(0, 1, 0),
                                   float3(0, -1, 0), float3(0, 0, 1), float3(0, 0, -1) };
static const float3 kU[3] = { float3(0, 1, 0), float3(1, 0, 0), float3(1, 0, 0) };
static const float3 kV[3] = { float3(0, 0, 1), float3(0, 0, 1), float3(0, 1, 0) };
// Is u × v the outward normal? X: Y×Z = +X yes; Y: X×Z = -Y; Z: X×Y = +Z.
static const bool kUVOutward[3] = { true, false, true };

[shader("vertex")]
VsOut vs_main(uint vid : SV_VulkanVertexID) { // includes firstVertex (the face group)
    const uint quad = vid / 6;
    uint corner = vid % 6;
    const uint a = push.arena[uint(push.origin_base.w) + kOccupancyWords + quad * 2];
    const uint b = push.arena[uint(push.origin_base.w) + kOccupancyWords + quad * 2 + 1];
    const float3 p = float3(a & 31, (a >> 5) & 31, (a >> 10) & 31);
    const float w = float(((a >> 15) & 31) + 1);
    const float h = float(((a >> 20) & 31) + 1);
    const uint face = (a >> 25) & 7;
    const uint axis = face >> 1;
    const bool positive = (face & 1) == 0;

    // Two triangles (0,0)(w,0)(w,h) and (0,0)(w,h)(0,h), counter-clockwise seen from outside.
    static const float2 kCcw[6] = { float2(0, 0), float2(1, 0), float2(1, 1), float2(0, 0), float2(1, 1), float2(0, 1) };
    static const float2 kCw[6] = { float2(0, 0), float2(1, 1), float2(1, 0), float2(0, 0), float2(0, 1), float2(1, 1) };
    const bool ccw = positive == kUVOutward[axis];
    const float2 uv = ccw ? kCcw[corner] : kCw[corner];
    float3 local = p + kU[axis] * (uv.x * w) + kV[axis] * (uv.y * h);
    if (positive) {
        local += kNormal[face];
    }
    VsOut o;
    o.local = local;
    o.world = local + float3(push.origin_base.xyz);
    const Instance m = *push.instance;
    const float4 at = float4(o.world, 1.0);
    const float3 posed = float3(dot(m.row[0], at), dot(m.row[1], at), dot(m.row[2], at));
    o.position = mul(push.frame.view_proj, float4(posed, 1.0));
    // Normals go through the cofactors: right for any scale.
    const float3 c0 = cross(m.row[1].xyz, m.row[2].xyz), c1 = cross(m.row[2].xyz, m.row[0].xyz),
                 c2 = cross(m.row[0].xyz, m.row[1].xyz);
    const float3 k = kNormal[face];
    o.normal = normalize(float3(dot(c0, k), dot(c1, k), dot(c2, k)));
    o.face = face;
    o.color = b & 0xFFFF;
    return o;
}

// Interpolated positions on a quad edge can land a hair outside the brick: clamping keeps every
// read inside the brick's 34³ occupancy (an out-of-range read would lose the device).
bool occupied(int3 padded) {
    const int3 c = clamp(padded, int3(0), int3(33));
    const uint i = uint(c.x + 34 * (c.z + 34 * c.y));
    return ((push.arena[uint(push.origin_base.w) + (i >> 5)] >> (i & 31)) & 1) != 0;
}

// Vertex-style AO of the 4 corners of the face cell, interpolated (no dependence on quad sizes).
float ambient_occlusion(float3 local, uint face) {
    const uint axis = face >> 1;
    const float3 n = kNormal[face];
    const float3 tu = kU[axis], tv = kV[axis];
    // The empty cell in front of the face, in padded coordinates (+1).
    const float3 inside = local - n * 0.5;
    const int3 air = int3(floor(inside + n)) + 1;
    const float fu = frac(dot(local, tu));
    const float fv = frac(dot(local, tv));
    float ao[4];
    for (int k = 0; k < 4; ++k) {
        const int su = (k & 1) != 0 ? 1 : -1;
        const int sv = (k & 2) != 0 ? 1 : -1;
        const int3 du = int3(tu) * su, dv = int3(tv) * sv;
        const bool s1 = occupied(air + du), s2 = occupied(air + dv), c = occupied(air + du + dv);
        ao[k] = (s1 && s2) ? 0.0 : 3.0 - float(int(s1) + int(s2) + int(c));
    }
    const float bottom = lerp(ao[0], ao[1], fu), top = lerp(ao[2], ao[3], fu);
    return lerp(bottom, top, fv) / 3.0;
}

// Solid shading of one fragment (shared by the opaque and the X-Ray passes).
float3 shade(VsOut i) {
    FrameData f = *push.frame;
    if (f.clip_min.w != 0) {
        const int3 v = int3(floor(i.world - kNormal[i.face] * 0.5));
        if (any(v < f.clip_min.xyz) || any(v > f.clip_max.xyz)) {
            discard;
        }
    }
    const uint rgba = push.palette[i.color];
    const float3 albedo = srgb_to_linear(float3(rgba & 255, (rgba >> 8) & 255, (rgba >> 16) & 255) / 255.0);
    const float3 n = normalize(i.normal);
    const float key = max(dot(n, f.light_dir.xyz), 0.0);
    const float fill = max(dot(n, normalize(float3(-0.6, 0.3, -0.4))), 0.0);
    const float sky = 0.5 + 0.5 * n.y;
    float ao = 1.0;
    if (f.options.x != 0) {
        ao = 0.45 + 0.55 * ambient_occlusion(i.local, i.face);
    }
    const float3 light = 0.75 * key + 0.2 * fill + (0.18 + 0.12 * sky) * ao;
    return albedo * light * lerp(1.0, ao, 0.5);
}

[shader("fragment")]
float4 fs_main(VsOut i) : SV_Target {
    return float4(shade(i), 1.0);
}

// X-Ray: the model see-through, blended without depth writes (order-dependent, a preview).
[shader("fragment")]
float4 fs_xray(VsOut i) : SV_Target {
    return float4(shade(i), 0.45);
}

// Onion skin: another frame of the clip as a flat tinted ghost.
[shader("fragment")]
float4 fs_ghost(VsOut i) : SV_Target {
    shade(i); // only for the clip box
    const float4 t = push.instance.tint;
    const float light = 0.55 + 0.45 * max(dot(normalize(i.normal), push.frame.light_dir.xyz), 0.0);
    return float4(srgb_to_linear(t.rgb) * light, t.a);
}

// Selection highlight: the selection mask meshed like a part and drawn over the model with an
// equal-or-nearer depth test, so only the visible faces of selected voxels are tinted.
[shader("fragment")]
float4 fs_select(VsOut i) : SV_Target {
    FrameData f = *push.frame;
    if (f.clip_min.w != 0) {
        const int3 v = int3(floor(i.world - kNormal[i.face] * 0.5));
        if (any(v < f.clip_min.xyz) || any(v > f.clip_max.xyz)) {
            discard;
        }
    }
    // A thin darker rim along voxel edges keeps the shape readable under the tint.
    const float3 g = abs(frac(i.local) - 0.5);
    const float3 n = abs(kNormal[i.face]);
    const float edge = max(max(g.x * (1 - n.x), g.y * (1 - n.y)), g.z * (1 - n.z));
    const float rim = edge > 0.44 ? 1.0 : 0.0;
    return lerp(float4(1.0, 0.42, 0.05, 0.42), float4(1.0, 0.6, 0.1, 0.85), rim);
}
