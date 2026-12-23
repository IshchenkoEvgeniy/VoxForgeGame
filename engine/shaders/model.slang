// Voxel model in the viewport, Solid shading: palette colour, key + fill light, voxel AO.
// Vertex pulling: 6 vertices per 8-byte quad (docs/architecture/05-rendering.md); no vertex
// buffers. One draw per brick and face group: push.origin_base.w points at the brick's arena range
// (occupancy bits, then quads), firstVertex selects the face group.
import common;

static const uint kOccupancyWords = 1229; // mesh::kOccupancyWords

struct Instance { // render/renderer.cpp, InstanceData: rest -> posed model space
    float4 row[3];
    float4 tint; // colour of a ghost, its opacity; w < 0: no ghost, -w is the layer of the part
};

// 48 bytes; the int4 first keeps the layout identical in C++ (render/renderer.cpp, ModelPush).
struct Push {
    int4 origin_base; // xyz: brick corner in model voxels (part offset applied); w: arena word offset
    FrameData* frame;
    uint* arena;
    uint* palette;    // RGBA8 per palette index (sRGB), then the materials (see Surface)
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
    float3 posed : POSED;                   // model voxels, posed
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
    // Of two parts with a face at the same place the later one is seen, as in the world (entity.slang).
    const float4 eye = push.frame.eye;
    const float3 nearer = eye.w != 0 ? -push.frame.camera_forward.xyz * 200.0 : eye.xyz - posed;
    o.position = mul(push.frame.view_proj, float4(posed + nearer * (max(-m.tint.w, 0.0) * (4e-6 + 5e-4 / max(length(nearer), 0.1))), 1.0));
    o.posed = posed;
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

// ---- materials (studio and sun shading) ----

static const uint kMaterials = 65536; // offset of the materials in the palette buffer
static const uint kDiffuse = 0, kMetal = 1, kEmissive = 2, kGlass = 3; // model::Material

struct Surface { // material:8 | roughness:8 | emission * 256:16
    float3 albedo;
    float alpha;
    uint material;
    float roughness;
    float emission;
};
Surface surface(uint color) {
    const uint c = push.palette[color], m = push.palette[kMaterials + color];
    Surface s;
    s.albedo = srgb_to_linear(float3(c & 255, (c >> 8) & 255, (c >> 16) & 255) / 255.0);
    s.alpha = float(c >> 24) / 255.0;
    s.material = m & 255;
    s.roughness = clamp(float((m >> 8) & 255) / 255.0, 0.08, 1.0);
    s.emission = float(m >> 16) / 256.0;
    return s;
}

void clip_box(VsOut i, FrameData f) {
    if (f.clip_min.w != 0) {
        const int3 v = int3(floor(i.world - kNormal[i.face] * 0.5));
        if (any(v < f.clip_min.xyz) || any(v > f.clip_max.xyz)) {
            discard;
        }
    }
}

// What a mirror would see: a studio (dark room, bright ceiling, a soft box at the key light and a
// strip behind the model) or the sky. Roughness blurs it.
float3 environment(FrameData f, float3 r, float roughness) {
    const float up = r.y;
    const bool sun = f.lighting.x > 1.5;
    const float soft = 0.12 + 0.8 * roughness;
    const float horizon = smoothstep(-soft, soft, up);
    float3 low = sun ? float3(0.30, 0.27, 0.23) : float3(0.26, 0.26, 0.28);
    float3 high = sun ? lerp(float3(0.75, 0.85, 1.0), float3(0.25, 0.45, 0.85), saturate(up)) : float3(0.42, 0.43, 0.46) + 0.45 * saturate(up);
    float3 e = lerp(low, high, horizon);
    const float k = dot(r, f.light_dir.xyz);
    const float size = sun ? 0.985 : 0.86;
    const float box = smoothstep(size - 0.5 * roughness - 0.02, size + 0.02, k);
    e += box * lerp(sun ? 9.0 : 2.6, 0.35, sqrt(roughness)) * (sun ? float3(1.0, 0.95, 0.85) : float3(1.0));
    if (!sun) {
        const float3 back = normalize(f.camera_forward.xyz * 0.8 + float3(0, 0.45, 0) - f.light_dir.xyz * 0.5);
        e += smoothstep(0.80 - 0.4 * roughness, 0.96, dot(r, back)) * 1.1 * (1.0 - 0.7 * roughness);
    }
    return e;
}

// Keeps hues: the brightest channel is bent towards 1, very bright colours turn to white.
float3 tone(float3 c) {
    const float m = max(c.r, max(c.g, c.b));
    if (m <= 0.75) {
        return c;
    }
    const float t = 0.75 + 0.25 * (1.0 - exp(-(m - 0.75) / 0.25));
    return lerp(c * (t / m), float3(t), min(saturate((m - 1.0) * 0.06), 0.7));
}

float3 lit(VsOut i, FrameData f, Surface s, out float fresnel) {
    const float3 n = normalize(i.normal);
    const float3 v = f.eye.w != 0 ? -f.camera_forward.xyz : normalize(f.eye.xyz - i.posed);
    const float3 l = f.light_dir.xyz;
    const float nv = max(dot(n, v), 1e-3), nl = saturate(dot(n, l));
    const bool sun = f.lighting.x > 1.5;
    const float shadow = nl > 0 ? key_light_visible(f, i.posed, n) : 0.0;
    float ao = 1.0;
    if (f.options.x != 0) {
        ao = 0.35 + 0.65 * ambient_occlusion(i.local, i.face);
    }
    if (f.lighting.x > 2.5) { // as world.slang lights a block under the open sky
        fresnel = 0.0;
        const float open = f.options.x != 0 ? 0.45 + 0.55 * ambient_occlusion(i.local, i.face) : 1.0;
        const float3 ambient = lerp(float3(0.30, 0.28, 0.26), float3(0.46, 0.53, 0.64), n.y * 0.5 + 0.5);
        const float3 c = s.albedo * (ambient + float3(1.0, 0.93, 0.8) * 0.85 * nl) * open;
        return s.material == kEmissive ? max(c, s.albedo * min(s.emission, 1.0) * 1.2) : c;
    }
    const float3 key = (sun ? float3(1.0, 0.94, 0.82) * 0.95 : float3(1.0, 0.98, 0.95) * 0.78) * shadow;

    const bool metal = s.material == kMetal;
    const float3 f0 = metal ? s.albedo : float3(0.04);
    const float schlick = pow(1.0 - nv, 5.0);
    const float3 fr = f0 + (max(float3(1.0 - s.roughness), f0) - f0) * schlick;
    fresnel = fr.g;

    // Diffuse: key light, a fill from the other side, light from around.
    const float3 side = normalize(cross(f.camera_forward.xyz, float3(0, 1, 0)) * 0.8 + float3(0, 0.25, 0) - f.camera_forward.xyz * 0.4);
    const float fill = sun ? 0.0 : 0.16 * saturate(dot(n, side));
    const float sky = 0.5 + 0.5 * n.y;
    const float3 around = sun ? lerp(float3(0.17, 0.15, 0.13), float3(0.27, 0.32, 0.42), sky) : lerp(float3(0.17), float3(0.34), sky);
    float3 c = s.albedo * (metal ? 0.0 : 1.0) * (key * nl + fill * ao + around * ao);

    // Highlight of the key light (GGX) and the mirrored surroundings.
    const float3 h = normalize(l + v);
    const float a = s.roughness * s.roughness, a2 = a * a;
    const float nh = saturate(dot(n, h));
    const float d = a2 / max(3.14159 * pow(nh * nh * (a2 - 1.0) + 1.0, 2.0), 1e-5);
    const float g = 0.25 / lerp(max(nl, nv), 1.0, a);
    c += min(d * g, 6.0) * fr * key * nl;
    c += environment(f, reflect(-v, n), s.roughness) * fr * (metal ? 1.0 : 1.0 - 0.7 * s.roughness) * lerp(1.0, ao, 0.8);
    if (s.material == kEmissive) {
        c += s.albedo * (0.35 + s.emission);
    }
    return tone(c);
}

[shader("fragment")]
float4 fs_studio(VsOut i) : SV_Target {
    FrameData f = *push.frame;
    clip_box(i, f);
    const Surface s = surface(i.color);
    if (s.material == kGlass) {
        discard; // drawn after everything else, see fs_glass
    }
    float fresnel;
    return float4(lit(i, f, s, fresnel), 1.0);
}

[shader("fragment")]
float4 fs_glass(VsOut i) : SV_Target {
    FrameData f = *push.frame;
    clip_box(i, f);
    const Surface s = surface(i.color);
    if (s.material != kGlass) {
        discard;
    }
    float fresnel;
    const float3 c = lit(i, f, s, fresnel);
    // Glass that was never made transparent still looks like glass (the glTF export does the same).
    const float a = s.alpha > 0.999 ? 0.4 : s.alpha;
    return float4(c, saturate(a + fresnel * 1.5));
}

// The shadow map: depth only; glass lets the light through.
[shader("fragment")]
void fs_shadow(VsOut i) {
    clip_box(i, *push.frame);
    if ((push.palette[kMaterials + i.color] & 255) == kGlass) {
        discard;
    }
}

// The small picture the glow is blurred from: glowing voxels, everything else black.
[shader("fragment")]
float4 fs_glow(VsOut i) : SV_Target {
    clip_box(i, *push.frame);
    const Surface s = surface(i.color);
    if (s.material == kGlass) {
        discard;
    }
    return float4(s.material == kEmissive ? s.albedo * min(s.emission, 16.0) : float3(0.0), 1.0);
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
