// Entities of the world (docs/architecture/05-rendering.md, ADR-056): voxel models with the light of the
// world, one instanced draw per brick, and their round shadows on the ground.
import common;
import world_common;

static const uint kOccupancyWords = 1229; // mesh::kOccupancyWords

struct Brick { // render/entity_meshes.cpp, one per instance and brick
    float4 row[3];    // model voxels -> metres relative to WorldFrame.anchor
    int3 origin;      // of the brick, model voxels
    uint base;        // its words in the arena
    uint* light;      // of the chunk the entity stands in; null: light_value everywhere
    uint light_value;
    uint palette;     // first colour of the model
    int3 chunk;       // corner of that chunk relative to the anchor
    uint layer;       // render::EntityPart::layer; bit 31: gives no shadow
    uint tint;        // 0xAARRGGBB over the colours, A: how much
    uint3 pad;
};
struct Shadow { // render/entity_meshes.h: a square of the ground
    float3 corner;
    float strength;
    float2 uv; // of the corner; 1 = edge of the shadow
    float size; // uv across the square
    float pad;
};
struct Push {
    WorldFrame* frame;
    Brick* bricks;
    uint* arena;
    uint* palette; // two words per colour: RGBA8, material
    Shadow* shadows;
};
[[vk::push_constant]] Push push;

static const float3 kNormal[6] = { float3(1, 0, 0), float3(-1, 0, 0), float3(0, 1, 0),
                                   float3(0, -1, 0), float3(0, 0, 1), float3(0, 0, -1) };
static const float3 kU[3] = { float3(0, 1, 0), float3(1, 0, 0), float3(1, 0, 0) };
static const float3 kV[3] = { float3(0, 0, 1), float3(0, 0, 1), float3(0, 1, 0) };
static const bool kUVOutward[3] = { true, false, true };

struct VsOut {
    float4 position : SV_Position;
    float3 local;
    nointerpolation uint face : FACE;
    nointerpolation uint color : COLOR;
    nointerpolation uint brick : BRICK;
    nointerpolation float3 normal : NORMAL;
    float3 at : AT; // relative to the anchor
};

[shader("vertex")]
VsOut vs_main(uint vid : SV_VulkanVertexID, uint iid : SV_VulkanInstanceID) {
    const Brick k = push.bricks[iid];
    const uint q = k.base + kOccupancyWords + vid / 6 * 2;
    const uint a = push.arena[q], b = push.arena[q + 1];
    const float3 p = float3(a & 31, (a >> 5) & 31, (a >> 10) & 31);
    const float w = float(((a >> 15) & 31) + 1), h = float(((a >> 20) & 31) + 1);
    const uint face = (a >> 25) & 7, axis = face >> 1;
    const bool positive = (face & 1) == 0;
    static const float2 kCcw[6] = { float2(0, 0), float2(1, 0), float2(1, 1), float2(0, 0), float2(1, 1), float2(0, 1) };
    static const float2 kCw[6] = { float2(0, 0), float2(1, 1), float2(1, 0), float2(0, 0), float2(0, 1), float2(1, 1) };
    const float2 uv = positive == kUVOutward[axis] ? kCcw[vid % 6] : kCw[vid % 6];
    VsOut o;
    o.local = p + kU[axis] * (uv.x * w) + kV[axis] * (uv.y * h) + (positive ? kNormal[face] : float3(0));
    const float4 rest = float4(o.local + float3(k.origin), 1.0);
    o.at = float3(dot(k.row[0], rest), dot(k.row[1], rest), dot(k.row[2], rest));
    // Eyes on a face, a shirt on a chest: both have a face at the same place. The higher layer comes a hair
    // nearer to the eye, along the line of sight, so that nothing moves in the picture. A share of the distance for
    // the precision of the depth, and 0.02 mm for that of the positions: hands are half a metre away.
    const float4 eye = push.frame.eye;
    const float3 nearer = eye.w != 0 ? -push.frame.forward.xyz * 20.0 : eye.xyz - o.at;
    o.position = mul(push.frame.view_proj, float4(o.at + nearer * (float(k.layer & 0x7FFFFFFF) * (4e-6 + 2e-5 / max(length(nearer), 0.01))), 1.0));
    const float3 c0 = cross(k.row[1].xyz, k.row[2].xyz), c1 = cross(k.row[2].xyz, k.row[0].xyz),
                 c2 = cross(k.row[0].xyz, k.row[1].xyz);
    const float3 n = kNormal[face];
    o.normal = normalize(float3(dot(c0, n), dot(c1, n), dot(c2, n)));
    o.face = face;
    o.color = b & 0xFFFF;
    o.brick = iid;
    return o;
}

// Into the shadow maps.
struct CastOut {
    float4 position : SV_Position;
};
[shader("vertex")]
CastOut vs_cast(uint vid : SV_VulkanVertexID, uint iid : SV_VulkanInstanceID) {
    CastOut o;
    o.position = push.bricks[iid].layer >> 31 != 0 ? float4(0.0, 0.0, -1.0, 1.0) : vs_main(vid, iid).position;
    return o;
}
[shader("fragment")]
void fs_cast() {
}

bool occupied(Brick k, int3 padded) {
    const int3 c = clamp(padded, int3(0), int3(33));
    const uint i = uint(c.x + 34 * (c.z + 34 * c.y));
    return ((push.arena[k.base + (i >> 5)] >> (i & 31)) & 1) != 0;
}

float ambient_occlusion(Brick k, float3 local, uint face) {
    const uint axis = face >> 1;
    const float3 n = kNormal[face], tu = kU[axis], tv = kV[axis];
    const int3 air = int3(floor(local + n * 0.5)) + 1;
    const float fu = frac(dot(local, tu)), fv = frac(dot(local, tv));
    float ao[4];
    for (int i = 0; i < 4; ++i) {
        const int3 du = int3(tu) * ((i & 1) != 0 ? 1 : -1), dv = int3(tv) * ((i & 2) != 0 ? 1 : -1);
        const bool s1 = occupied(k, air + du), s2 = occupied(k, air + dv), c = occupied(k, air + du + dv);
        ao[i] = (s1 && s2) ? 0.0 : 3.0 - float(int(s1) + int(s2) + int(c));
    }
    return lerp(lerp(ao[0], ao[1], fu), lerp(ao[2], ao[3], fu), fv) / 3.0;
}

uint light_bits(Brick k, int3 local) { // as in world.slang
    const uint3 c = uint3(clamp(local + 2, int3(0), int3(35))), b = c >> 2, i = c & 3;
    const uint e = k.light[b.x + 9 * (b.z + 9 * b.y)];
    if (e >> 31 != 0) {
        return e & 0xFFFF;
    }
    const uint n = i.x | i.z << 2 | i.y << 4;
    return (k.light[e + (n >> 1)] >> ((n & 1) * 16)) & 0xFFFF;
}
// Between the eight cells around the point. Cells without any light are walls as a rule and do not
// count: the feet of a figure would be black otherwise.
float4 light_at(Brick k, float3 at) {
    if (k.light == nullptr) {
        return light_of(k.light_value);
    }
    const float3 q = at - float3(k.chunk) - 0.5;
    const int3 base = int3(floor(q));
    const float3 f = q - float3(base);
    float4 sum = float4(0);
    float weight = 0;
    for (int i = 0; i < 8; ++i) {
        const int3 d = int3(i & 1, (i >> 1) & 1, i >> 2);
        const uint bits = light_bits(k, base + d);
        if (bits != 0) {
            const float3 s = lerp(1.0 - f, f, float3(d));
            const float w = s.x * s.y * s.z + 1e-3;
            sum += light_of(bits) * w;
            weight += w;
        }
    }
    return weight > 0 ? sum / weight : float4(0);
}

[shader("fragment")]
Pixel fs_main(VsOut i) {
    WorldFrame* f = push.frame;
    const Brick k = push.bricks[i.brick];
    const uint entry = (k.palette + i.color) * 2;
    float4 color = unpack(push.palette[entry]);
    const float tinted = float(k.tint >> 24) / 255.0;
    const float3 tint = unpack((k.tint >> 16 & 255) | (k.tint & 0xFF00) | (k.tint & 255) << 16).rgb;
    color.rgb = lerp(color.rgb, tint, tinted);
    const uint material = push.palette[entry + 1];
    const float3 n = i.normal;
    const float ao = f.options.x != 0 ? 0.45 + 0.55 * ambient_occlusion(k, i.local, i.face) : 1.0;
    const float3 ambient = ambient_light(f, n.y);
    const float4 light = light_at(k, i.at + n * 0.3);
    float4 level = light * (0.25 + 0.75 * light);
    const float strongest = max(light.r, max(light.g, light.b));
    level.rgb = (light.rgb + 1.0 - strongest) * strongest * (0.25 + 0.75 * strongest);
    const float3 sun = sun_light(f, i.at, n, light.a);
    const float dark = f.options.w != 0 ? 0.30 : 0.035;
    float3 c = color.rgb * (max(ambient * level.a, float3(dark)) + sun + level.rgb * 1.15 + carried_light(f, i.at, n)) * ao;
    if ((material & 255) == 2) { // model::Material::Emissive
        c = max(c, color.rgb * min(float(material >> 16) / 256.0, 1.0) * 1.2);
    }
    const float3 away = i.at - f.eye.xyz;
    const float3 d = normalize(away);
    c = lerp(c, sky(f, normalize(float3(d.x, max(d.y, 0.02), d.z))), haze(f, away));
    return pixel(float4(c, 1.0), i.at.y >= float(f.anchor.w));
}

struct ShadowOut {
    float4 position : SV_Position;
    float2 uv;
    nointerpolation float strength;
    float away : AWAY;
};
[shader("vertex")]
ShadowOut vs_shadow(uint vid : SV_VulkanVertexID) {
    const Shadow s = push.shadows[vid / 6];
    static const float2 kCorners[6] = { float2(0, 0), float2(0, 1), float2(1, 1), float2(0, 0), float2(1, 1), float2(1, 0) };
    const float2 c = kCorners[vid % 6];
    ShadowOut o;
    const float3 at = s.corner + float3(c.x, 0.0, c.y);
    o.position = mul(push.frame.view_proj, float4(at, 1.0));
    o.away = length(at - push.frame.eye.xyz);
    o.uv = s.uv + c * s.size;
    o.strength = s.strength;
    return o;
}
[shader("fragment")]
float4 fs_shadow(ShadowOut i) : SV_Target {
    // Where the sun gives a real one, only a hint of contact with the ground stays.
    const float real = shadows_known(push.frame, i.away) * push.frame.shadow.w;
    return float4(0.0, 0.0, 0.0, i.strength * (1.0 - 0.7 * real) * (1.0 - smoothstep(0.35, 1.0, length(i.uv))));
}
