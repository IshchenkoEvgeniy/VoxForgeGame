// Chunks of the voxel world (docs/architecture/05-rendering.md, ADR-053): vertex pulling, one indirect
// draw for everything visible, pictures from a buffer (variant and turn chosen per voxel here, so
// greedy quads stay large), voxel AO, sun and sky, distance haze. Also the sky behind it.
import common;
import world_common;

static const uint kOccupancyWords = 1229; // mesh::kOccupancyWords
static const uint kNoLayer = 0xFFFF;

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
    const uint at = (item.kind != 0 ? 0 : kOccupancyWords) + vid / 4 * 2; // four corners a quad, joined by the index buffer
    const uint a = item.data[at], b = item.data[at + 1];
    const float3 p = float3(a & 31, (a >> 5) & 31, (a >> 10) & 31);
    VsOut o;
    o.item = iid;
    if (item.kind == 2) {
        const ModelQuad m = f.quads[b];
        static const float2 kCorners[4] = { float2(0, 0), float2(1, 0), float2(1, 1), float2(0, 1) };
        const float2 c = kCorners[vid % 4]; // down, right
        o.local = p + m.corner + m.down * c.x + m.right * c.y;
        o.position = mul(f.view_proj, float4(o.local + float3(item.origin), 1.0));
        o.face = m.face;
        o.state = m.state;
        o.layer = m.layer;
        o.cell = int3(p);
        o.normal = normalize(cross(m.down, m.right));
        o.uv = m.uv + m.uv_down * c.x + m.uv_right * c.y;
        // Plants bend with the wind, their upper corners. One gust for all blocks of a column.
        if ((f.wind.x != 0.0 || f.wind.z != 0.0) && (f.states[m.state].light >> 25 & 1) != 0) {
            const float3 q = p + float3(item.origin);
            const float2 along = q.xz + float2(f.anchor.xz & 1023);
            const float gust = sin(f.cracks.z * 2.3 - dot(along, f.wind.xz) * 0.9 + along.x * 0.31 + along.y * 0.47) * 0.5 +
                               sin(f.cracks.z * 5.1 + along.x * 1.7 + along.y * 1.1) * 0.2;
            const float2 bend = f.wind.xz * (0.10 + 0.14 * gust) * saturate(o.local.y - p.y);
            o.position = mul(f.view_proj, float4(o.local + float3(item.origin) + float3(bend.x, 0.0, bend.y), 1.0));
        }
        // Far grass goes plant by plant, not along a line.
        if (f.cracks.y > 0.0 && (f.states[m.state].light >> 25 & 1) != 0) {
            const int3 at = int3(p) + item.origin;
            const float part = 0.7 + 0.3 * float(hash(at + f.anchor.xyz, 5) & 255) / 255.0;
            if (length(float3(at) + 0.5 - f.eye.xyz) > f.cracks.y * part) {
                o.position = float4(0.0, 0.0, -1.0, 1.0); // all corners in one place: nothing to draw
            }
        }
        return o;
    }
    const float w = float(((a >> 15) & 31) + 1), h = float(((a >> 20) & 31) + 1);
    const uint face = (a >> 25) & 7, axis = face >> 1;
    const bool positive = (face & 1) == 0;
    static const float2 kCcw[4] = { float2(0, 0), float2(1, 0), float2(1, 1), float2(0, 1) };
    static const float2 kCw[4] = { float2(0, 0), float2(0, 1), float2(1, 1), float2(1, 0) };
    const float2 uv = positive == kUVOutward[axis] ? kCcw[vid % 4] : kCw[vid % 4];
    o.layer = kNoLayer;
    o.cell = int3(0);
    o.normal = kNormal[face];
    o.uv = float2(0);
    o.local = p + kU[axis] * (uv.x * w) + kV[axis] * (uv.y * h) + (positive ? kNormal[face] : float3(0));
    // Quads of different sizes share no corners, and the sky shone through between them as single pixels:
    // every quad is drawn a third of a pixel larger to all sides.
    const float3 place = o.local + float3(item.origin);
    const float more = length(place - f.eye.xyz) * 0.0004;
    o.position = mul(f.view_proj, float4(place + (kU[axis] * (uv.x * 2.0 - 1.0) + kV[axis] * (uv.y * 2.0 - 1.0)) * more, 1.0));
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

float4 texel(WorldFrame* f, uint layer, uint level, float2 uv) {
    const uint whole = f.options.y, side = max(whole >> level, 1u);
    const uint at = layer * f.options.z + (whole * whole - side * side) / 3 * 4; // the larger levels lie before it
    const uint2 p = min(uint2(uv * float(side)), uint2(side - 1));
    return unpack(f.texels[at + p.y * side + p.x]);
}

// Cracks of a breaking block: edges between crooked cells, in the pixels of the pictures. They spread
// from the middle of every face.
float crack(float2 uv, uint face, float amount) {
    const float2 p = (floor(uv * 16.0) + 0.5) / 16.0;
    const float2 q = p * 3.0;
    float first = 9.0, second = 9.0;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            const int2 c = int2(floor(q)) + int2(x, y);
            const uint h = hash(int3(c, int(face)), 77);
            const float2 at = float2(c) + 0.15 + 0.7 * float2(h & 255, h >> 8 & 255) / 255.0;
            const float d = length(at - q);
            second = d < first ? first : min(second, d);
            first = min(first, d);
        }
    }
    const float reach = amount * 0.85 - length(p - 0.5);
    return second - first < 0.09 + 0.10 * amount && reach > 0.0 ? 0.75 : 0.0;
}

// Solid: cubes that nothing shines through, in a world without a cut. No pixel of them is thrown away, so
// the card leaves out what is hidden before it is shaded.
float4 shade<let kSolid : bool>(VsOut i, out bool gone) {
    WorldFrame* f = frame;
    const Item item = f.items[i.item];
    const bool model = !kSolid && item.kind == 2;
    const float3 n = i.normal;
    const int3 inside = model ? i.cell : int3(floor(i.local - n * 0.5));
    const int3 cell = inside + item.origin;
    gone = false;
    const float3 dx = ddx(i.local), dy = ddy(i.local);
    const float2 uvx = ddx(i.uv), uvy = ddy(i.uv);
    if (!kSolid && (cell.y >= f.anchor.w || is_far(f, i.local + float3(item.origin) - f.eye.xyz, i.position))) {
        gone = true;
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
        if (!kSolid && (model || (look.light >> 24 & 1) != 0) && color.a < dither(i.position)) {
            gone = true;
        }
    }
    const float3 at = i.local + float3(item.origin);
    if (f.mark.w != 0 && all(cell == f.mark.xyz)) {
        const float3 p = saturate(at - float3(cell));
        const uint axis = i.face >> 1;
        if (f.cracks.x > 0.0) {
            color.rgb *= 1.0 - crack(float2(dot(p, kU[axis]), dot(p, kV[axis])), i.face, f.cracks.x);
        }
        // The edges of the cube, as thick far away as near by.
        const float line = clamp(length(at - f.eye.xyz) * 0.0028, 0.008, 0.05);
        const float3 rim = float3(min(p, 1.0 - p) < line);
        color.rgb = rim.x + rim.y + rim.z >= 2.0 ? float3(0.004) : model ? color.rgb * 1.25 + 0.01 : color.rgb;
    }
    float ao = 1.0;
    if ((kSolid || item.kind == 0) && f.options.x != 0) {
        ao = 0.45 + 0.55 * ambient_occlusion(item, i.local, i.face, f.anchor.w);
    }
    const float3 ambient = ambient_light(f, n.y);
    const float4 light = kSolid || item.kind == 0 ? smooth_light(item, i.local, i.face) : light_of(light_bits(item, inside));
    float4 level = light * (0.25 + 0.75 * light); // dark falls off faster than linear
    // All channels lose the same per step, so a warm lamp would turn red far away: give back what the
    // brightest one has lost, and let it alone say how bright it is.
    const float strongest = max(light.r, max(light.g, light.b));
    level.rgb = (light.rgb + 1.0 - strongest) * strongest * (0.25 + 0.75 * strongest);
    // The sun reaches only what sees the sky.
    const float3 sun = sun_light(f, at, n, light.a);
    const float3 away = at - f.eye.xyz;
    const float3 d = normalize(away);
    float mirror = 0.0;
    if (f.ground_look.x + f.ground_look.y > 0.0) { // rain and snow lie where the sky is right above
        const float open = smoothstep(0.94, 1.0, light.a) * (model ? 0.6 : 1.0);
        const float up = saturate(n.y);
        const float wet = f.ground_look.x * open * (0.35 + 0.65 * up);
        color.rgb *= 1.0 - 0.42 * wet;
        mirror = wet * up * (0.06 + 0.60 * pow(1.0 - saturate(-d.y), 4.0));
        const float white = f.ground_look.y * open * up;
        const uint grain = hash(int3(floor(float3(at.x, 0.0, at.z) * 16.0)) + f.anchor.xyz * 16, 31);
        color.rgb = lerp(color.rgb, float3(0.80, 0.84, 0.90), saturate(white * 1.25 - float(grain & 255) / 255.0 * 0.35));
    }
    const float dark = f.options.w != 0 ? 0.30 : 0.035; // rooms opened by the cut stay readable
    float3 c = color.rgb * (max(ambient * level.a, float3(dark)) + sun + level.rgb * 1.15 + carried_light(f, at, n)) * ao;
    if (mirror > 0.0) {
        const float3 r = reflect(d, n);
        c = lerp(c, open_sky(f, normalize(float3(r.x, abs(r.y), r.z))) * level.a, mirror * ao);
    }
    if (!kSolid && item.kind == 1) { // cut stone: flat and dark, so that rooms stand out
        c = color.rgb * 0.22;
    }
    const float3 glow = float3(look.light & 255, (look.light >> 8) & 255, (look.light >> 16) & 255) / 15.0;
    c = max(c, color.rgb * glow * 1.2);
    c = lerp(c, sky(f, normalize(float3(d.x, max(d.y, 0.02), d.z))), haze(f, away));
    return float4(c, 1.0);
}

[shader("fragment")]
Pixel fs_main(VsOut i) {
    bool gone;
    const float4 color = shade<false>(i, gone);
    return pixel(color, gone);
}
[shader("fragment")]
float4 fs_solid(VsOut i) : SV_Target {
    bool gone;
    return shade<true>(i, gone);
}

// Into the shadow maps: cubes, and what has holes in its picture.
[shader("fragment")]
void fs_cast() {
}
[shader("fragment")]
uint fs_cast_holes(VsOut i) : SV_Coverage {
    WorldFrame* f = frame;
    const Item item = f.items[i.item];
    const bool model = item.kind == 2;
    const uint entry = model ? i.layer : f.states[i.state].face[i.face];
    if ((entry & 0xFFFF) == kNoLayer) {
        return 1;
    }
    const int3 cell = (model ? i.cell : int3(floor(i.local - i.normal * 0.5))) + item.origin;
    const uint h = hash(cell + f.anchor.xyz, i.state); // the picture and its turn as in shade()
    float2 uv = model ? clamp(i.uv, 0.0, 0.99999)
                      : frac(float2(dot(i.local, kRight[i.face]), dot(i.local, kDown[i.face])));
    if ((entry & (2u << 24)) != 0) {
        uv = uv.yx;
    }
    const uint turn = (entry & (1u << 24)) != 0 ? (h >> 8) & 3 : 0;
    uv = turn == 1 ? float2(uv.y, 1.0 - uv.x) : turn == 2 ? 1.0 - uv : turn == 3 ? float2(1.0 - uv.y, uv.x) : uv;
    return texel(f, (entry & 0xFFFF) + h % max((entry >> 16) & 255, 1u), 0, uv).a < 0.5 ? 0 : 1;
}

// The surface of water and other fluids (render/fluid_mesh.h).
struct FluidOut {
    float4 position : SV_Position;
    float3 local;
    nointerpolation uint face : FACE;
    nointerpolation uint state : STATE;
    nointerpolation uint item : ITEM;
    nointerpolation float2 flow : FLOW; // downhill along x and z, 0: it stands
    nointerpolation float3 normal : NORMAL;
};

float fluid_height(uint b, uint corner) {
    const uint h = b >> (16 + corner * 4) & 15;
    return h == 15 ? 1.0 : float(h) / 16.0;
}

[shader("vertex")]
FluidOut vs_fluid(uint vid : SV_VulkanVertexID, uint iid : SV_VulkanInstanceID) {
    WorldFrame* f = frame;
    const Item item = f.items[iid];
    const uint at = vid / 4 * 2;
    const uint a = item.data[at], b = item.data[at + 1];
    const float w = float(((a >> 15) & 31) + 1), h = float(((a >> 20) & 31) + 1);
    const uint face = (a >> 25) & 7, axis = face >> 1;
    const bool positive = (face & 1) == 0;
    static const float2 kCcw[4] = { float2(0, 0), float2(1, 0), float2(1, 1), float2(0, 1) };
    static const float2 kCw[4] = { float2(0, 0), float2(0, 1), float2(1, 1), float2(1, 0) };
    const float2 uv = positive == kUVOutward[axis] ? kCcw[vid % 4] : kCw[vid % 4];
    FluidOut o;
    o.item = iid;
    o.face = face;
    o.state = b & 0xFFFF;
    o.local = float3(a & 31, (a >> 5) & 31, (a >> 10) & 31) + kU[axis] * (uv.x * w) + kV[axis] * (uv.y * h) +
              (positive && axis != 1 ? kNormal[face] : float3(0));
    const float4 y = float4(fluid_height(b, 0), fluid_height(b, 1), fluid_height(b, 2), fluid_height(b, 3));
    o.normal = kNormal[face];
    o.flow = float2(y.x + y.z - y.y - y.w, y.x + y.y - y.z - y.w) * 0.5;
    if (axis == 1) {
        if (positive) {
            o.local.y += y[uint(uv.x) + 2 * uint(uv.y)];
            o.normal = normalize(float3(o.flow.x, 1.0, o.flow.y));
        }
    } else if ((axis == 0 ? uv.x : uv.y) > 0.5) {
        const uint x = axis == 0 ? uint(positive) : uint(uv.x), z = axis == 0 ? uint(uv.y) : uint(positive);
        o.local.y += y[x + 2 * z] - 1.0;
    }
    o.position = mul(f.view_proj, float4(o.local + float3(item.origin), 1.0));
    return o;
}

// Smooth noise 0..1 of a plane; `p` in cells from `base`, so it stays exact far from the origin.
float ripple(float2 p, int2 base, uint salt) {
    const int2 c = int2(floor(p));
    float2 t = p - float2(c);
    t = t * t * (3.0 - 2.0 * t);
    const int3 at = int3(c.x + base.x, 0, c.y + base.y);
    const float a = float(hash(at, salt) & 255), b = float(hash(at + int3(1, 0, 0), salt) & 255),
                d = float(hash(at + int3(0, 0, 1), salt) & 255), e = float(hash(at + int3(1, 0, 1), salt) & 255);
    return lerp(lerp(a, b, t.x), lerp(d, e, t.x), t.y) / 255.0;
}

float waves(float2 p, int2 base, float2 drift, float time) {
    return ripple(p + drift + float2(time * 0.35, time * 0.2), base, 21) * 0.6 +
           ripple(p * 2.0 + drift * 2.0 - float2(time * 0.5, -time * 0.4), base * 2, 22) * 0.4;
}

[shader("fragment")]
Pixel fs_fluid(FluidOut i) {
    WorldFrame* f = frame;
    const Item item = f.items[i.item];
    const float3 at = i.local + float3(item.origin), away = at - f.eye.xyz;
    const int3 inside = int3(floor(i.local - kNormal[i.face] * 0.01));
    bool gone = inside.y + item.origin.y >= f.anchor.w || is_far(f, away, i.position);
    const bool top = i.face == 2;
    // Walls are seen from outside, or all of them from within.
    if (!top && f.fluid.w == 0 && dot(kNormal[i.face], away) > 0) {
        gone = true;
    }
    const StateLook look = f.states[i.state];
    const bool clear = (look.light >> 24 & 1) != 0;
    const float time = f.cracks.z * (clear ? 1.0 : 0.25);
    // The plane of the face, and how the pattern moves in it: downhill, or down the walls.
    const uint axis = i.face >> 1;
    const float2 plane = axis == 1 ? at.xz : axis == 0 ? float2(at.z, at.y) : float2(at.x, at.y);
    const int2 base = axis == 1 ? f.anchor.xz : axis == 0 ? int2(f.anchor.z, f.anchor.y) : f.anchor.xy;
    const float steep = length(i.flow);
    const float2 drift = axis != 1 ? float2(0.0, time * 2.0) : steep > 0.01 ? -i.flow / steep * time * 1.2 : float2(0.0);
    const float2 p = (floor(plane * 16.0) + 0.5) / 16.0; // in the pixels of the blocks
    const float distance = length(away);
    const float calm = exp(-distance / 60.0); // far waves are smaller than a pixel
    const float wave = waves(p, base, drift, time);
    const float2 slope = float2(waves(p + float2(0.25, 0.0), base, drift, time),
                                waves(p + float2(0.0, 0.25), base, drift, time)) - wave;
    float3 n = i.normal;
    n = normalize(top ? n - float3(slope.x, 0.0, slope.y) * 0.55 * calm : n);
    const float3 d = normalize(away);
    n = dot(n, d) > 0.0 ? -n : n;

    float3 color = unpack(look.color).rgb;
    const uint entry = look.face[i.face];
    if ((entry & 0xFFFF) != kNoLayer) {
        const float size = float(f.options.y);
        const float2 grain = float2(length(ddx(plane)), length(ddy(plane))) * size;
        const uint level = uint(clamp(log2(max(grain.x, grain.y)), 0.0, log2(size)));
        color = texel(f, entry & 0xFFFF, level, frac(plane + drift)).rgb;
    }
    color *= lerp(1.0, 0.72 + 0.56 * wave, 0.35 + 0.65 * calm);
    const float4 light = light_of(light_bits(item, top ? inside + int3(0, 1, 0) : inside + int3(kNormal[i.face])));
    const float4 level = light * (0.25 + 0.75 * light);
    const float3 ambient = ambient_light(f, n.y);
    const float sunny = smoothstep(0.86, 1.0, light.a);
    const float3 sun = sun_light(f, at, n, light.a);
    float3 c = color * (max(ambient * level.a, float3(f.options.w != 0 ? 0.30 : 0.035)) + sun + level.rgb * 1.15 + carried_light(f, at, float3(0.0)));
    const float3 glow = float3(look.light & 255, (look.light >> 8) & 255, (look.light >> 16) & 255) / 15.0;
    if (any(glow > 0.0)) { // lava: bright cracks in a darker crust
        c = max(c * 0.4, color * max(glow.r, max(glow.g, glow.b)) * lerp(0.35, 2.2, wave * wave));
    }
    float alpha = 1.0;
    if (clear) {
        const float fresnel = 0.04 + 0.96 * pow(1.0 - saturate(-dot(n, d)), 5.0);
        const bool from_below = f.fluid.w > 0;
        const float3 r = reflect(d, n);
        const float3 mirror = open_sky(f, normalize(float3(r.x, abs(r.y), r.z))) * level.a;
        const float shine = from_below ? 0.0 : fresnel;
        c = lerp(c, mirror, shine);
        alpha = from_below ? 0.45 : lerp(0.66, 0.96, fresnel);
        const float edge = steep > 0.01 || axis != 1 ? smoothstep(0.66, 0.9, wave) * 0.22 : 0.0; // foam of streams
        c += edge * (0.3 + sunny) * level.a * f.above.w;
    }
    c = lerp(c, sky(f, normalize(float3(d.x, max(d.y, 0.02), d.z))), haze(f, away));
    const float cover = max(alpha, haze(f, away));
    return pixel(float4(c, cover), gone);
}

// Particles (render/particle_draw.h): squares towards the camera.
struct Particle {
    float3 pos;
    float size;
    uint color, state, piece, light_value;
    uint* light;
    int3 chunk;
    uint glow;
    uint2 pad;
};
struct ParticlePush {
    WorldFrame* frame;
    Particle* particles;
};
[[vk::push_constant]] ConstantBuffer<ParticlePush> particle_push;

struct ParticleOut {
    float4 position : SV_Position;
    float3 at;
    float2 uv;
    nointerpolation uint id : ID;
    nointerpolation float3 lit : LIT;
};

[shader("vertex")]
ParticleOut vs_particle(uint vid : SV_VulkanVertexID, uint iid : SV_VulkanInstanceID) {
    WorldFrame* f = particle_push.frame;
    const Particle p = particle_push.particles[iid];
    static const float2 kCorners[6] = { float2(0, 0), float2(0, 1), float2(1, 1), float2(0, 0), float2(1, 1), float2(1, 0) };
    const float2 c = kCorners[vid];
    const float3 ahead = f.forward.xyz;
    const float3 right = normalize(cross(ahead, abs(ahead.y) > 0.99 ? float3(0, 0, 1) : float3(0, 1, 0)));
    const float3 up = cross(right, ahead);
    ParticleOut o;
    o.at = p.pos + (right * (c.x - 0.5) + up * (0.5 - c.y)) * p.size;
    o.position = mul(f.view_proj, float4(o.at, 1.0));
    o.uv = c;
    o.id = iid;
    Item item;
    item.light = p.light;
    item.light_value = p.light_value;
    const float4 light = light_of(light_bits(item, int3(floor(p.pos)) - p.chunk));
    const float4 level = light * (0.25 + 0.75 * light);
    o.lit = p.glow != 0 ? float3(1.3)
                        : max(ambient_light(f, 0.5) * level.a, float3(0.035)) +
                              f.direct.rgb * 0.59 * smoothstep(0.86, 1.0, light.a) + level.rgb * 1.15 + carried_light(f, p.pos, float3(0.0));
    return o;
}

[shader("fragment")]
Pixel fs_particle(ParticleOut i) {
    WorldFrame* f = particle_push.frame;
    const Particle p = particle_push.particles[i.id];
    float4 color = unpack(p.color);
    const uint entry = p.state != 0 ? f.states[p.state].face[0] : kNoLayer;
    if ((entry & 0xFFFF) != kNoLayer) { // a quarter of the picture in both directions
        const float2 uv = (float2(p.piece & 3, p.piece >> 2 & 3) + clamp(i.uv, 0.0, 0.999)) / 4.0;
        const float4 t = texel(f, (entry & 0xFFFF) + (p.piece >> 4) % max((entry >> 16) & 255, 1u), 0, uv);
        color = float4(t.rgb, t.a < 0.5 ? -1.0 : color.a);
    }
    const float3 away = i.at - f.eye.xyz, d = normalize(away);
    const float3 c = lerp(color.rgb * i.lit, sky(f, normalize(float3(d.x, max(d.y, 0.02), d.z))), haze(f, away));
    return pixel(float4(c, 1.0), color.a < dither(i.position));
}

// The land beyond the chunks (render/far_land.h): cells as columns, a top and the walls that are seen.
struct FarTile {
    int3 origin; // relative to the anchor
    int step;
    uint* quads;
    uint2 pad;
};
struct FarFrame {
    FarTile* tiles;
    uint2 pad;
    int2 corner;
    int2 pad2;
    uint mask[288]; // 96 x 96 columns of chunks
};
struct FarPush {
    WorldFrame* frame;
    FarFrame* far;
};
[[vk::push_constant]] ConstantBuffer<FarPush> far_push;

struct FarOut {
    float4 position : SV_Position;
    float3 at;
    nointerpolation float3 normal : NORMAL;
    nointerpolation float3 color : COLOR;
};

[shader("vertex")]
FarOut vs_far(uint vid : SV_VulkanVertexID, uint iid : SV_VulkanInstanceID) {
    WorldFrame* f = far_push.frame;
    const FarTile t = far_push.far.tiles[iid];
    const uint i = vid / 4 * 3;
    const uint a = t.quads[i], b = t.quads[i + 1], c = t.quads[i + 2]; // render/far_land.h, Quad
    const uint face = (a >> 24) & 7, axis = face >> 1;
    const bool positive = (face & 1) == 0;
    static const float2 kCcw[4] = { float2(0, 0), float2(1, 0), float2(1, 1), float2(0, 1) };
    static const float2 kCw[4] = { float2(0, 0), float2(0, 1), float2(1, 1), float2(1, 0) };
    const float2 uv = positive == kUVOutward[axis] ? kCcw[vid % 4] : kCw[vid % 4];
    const float2 size = float2(float(a >> 27 | (c >> 24) << 5), float(b >> 16));
    float3 p = float3(float(int(a & 4095) - 32), float(int(b << 16) >> 16), float(int((a >> 12) & 4095) - 32));
    p += kU[axis] * uv.x * size.x + kV[axis] * uv.y * size.y;
    FarOut o;
    o.at = p + float3(t.origin);
    // Joined faces share no corners: a bit larger, as in vs_main.
    const float more = length(o.at - f.eye.xyz) * 0.0004;
    const float3 wide = o.at + (kU[axis] * (uv.x * 2.0 - 1.0) + kV[axis] * (uv.y * 2.0 - 1.0)) * more;
    o.position = mul(f.view_proj, float4(wide, 1.0));
    o.normal = kNormal[face];
    o.color = unpack(c).rgb;
    return o;
}

[shader("fragment")]
Pixel fs_far(FarOut i) {
    WorldFrame* f = far_push.frame;
    FarFrame* far = far_push.far;
    bool gone = false;
    const int2 c = int2(floor(i.at.xz - i.normal.xz * 0.5)) - far.corner >> 5;
    if (all(c >= 0) && all(c < 96)) {
        const uint bit = uint(c.x + c.y * 96);
        if (((far.mask[bit >> 5] >> (bit & 31)) & 1) != 0 && !is_far(f, i.at - f.eye.xyz, i.position)) {
            gone = true; // the chunks themselves are there
        }
    }
    const float3 ambient = ambient_light(f, i.normal.y);
    const float3 sun = direct_light(f, i.normal, 1.0);
    const float3 away = i.at - f.eye.xyz;
    const float3 d = normalize(away);
    // Blocks differ a little from each other; far off they are smaller than a pixel.
    const uint h = hash(int3(floor(i.at - i.normal * 0.5)) + f.anchor.xyz, 9);
    const float grain = (float(h & 255) / 255.0 - 0.5) * 0.24 * saturate(1.0 - length(away) / 1024.0);
    float3 color = i.color * (1.0 + grain);
    if (f.ground_look.x + f.ground_look.y > 0.0) {
        const float up = saturate(i.normal.y);
        color *= 1.0 - 0.42 * f.ground_look.x * (0.35 + 0.65 * up);
        color = lerp(color, float3(0.80, 0.84, 0.90), f.ground_look.y * up);
    }
    const float3 lit = color * (ambient + sun);
    const float3 seen = lerp(lit, sky(f, normalize(float3(d.x, max(d.y, 0.02), d.z))), haze(f, away));
    return pixel(float4(seen, 1.0), gone);
}

// Boxes around chunks and tiles, only to ask whether any of their pixels would be seen (render/occlusion.h).
struct HullBox {
    float4 lo, hi;
};
struct HullPush {
    WorldFrame* frame;
    HullBox* boxes;
};
[[vk::push_constant]] ConstantBuffer<HullPush> hull_push;

[shader("vertex")]
float4 vs_hull(uint vid : SV_VulkanVertexID, uint iid : SV_VulkanInstanceID) : SV_Position {
    static const uint kCorners[36] = { 0, 1, 3, 0, 3, 2, 4, 5, 7, 4, 7, 6, 0, 1, 5, 0, 5, 4,
                                       2, 3, 7, 2, 7, 6, 0, 2, 6, 0, 6, 4, 1, 3, 7, 1, 7, 5 };
    const uint c = kCorners[vid];
    const HullBox b = hull_push.boxes[iid];
    const float3 p = lerp(b.lo.xyz, b.hi.xyz, float3(c & 1, (c >> 1) & 1, c >> 2));
    return mul(hull_push.frame.view_proj, float4(p, 1.0));
}

[shader("fragment")]
float4 fs_hull() : SV_Target {
    return float4(0.0);
}

// Clouds (ADR-094): one layer, drawn only behind everything. A lattice of 256 cells that repeats after 40960 m.
float puff(float2 p, int salt) {
    const int2 c = int2(floor(p));
    float2 t = p - float2(c);
    t = t * t * (3.0 - 2.0 * t);
    const float a = float(hash(int3(c.x & 255, salt, c.y & 255), 61) & 255),
                b = float(hash(int3((c.x + 1) & 255, salt, c.y & 255), 61) & 255),
                d = float(hash(int3(c.x & 255, salt, (c.y + 1) & 255), 61) & 255),
                e = float(hash(int3((c.x + 1) & 255, salt, (c.y + 1) & 255), 61) & 255);
    return lerp(lerp(a, b, t.x), lerp(d, e, t.x), t.y) / 255.0;
}
float3 clouds(WorldFrame* f, float3 d, float3 behind) {
    if (f.weather.x <= 0.0 || d.y <= 0.02) {
        return behind;
    }
    const float2 p = (d.xz / d.y * 260.0 - f.wind.yw) / 160.0;
    float n = 0.0, part = 0.5;
    for (int k = 0; k < 5; ++k) {
        n += puff(p * float(1 << k), k) * part;
        part *= 0.5;
    }
    const float bare = lerp(0.80, 0.12, f.weather.x);
    const float thick = smoothstep(bare, bare + 0.22, n);
    const float deep = smoothstep(bare + 0.05, bare + 0.60, n);
    const float3 lit = f.above.rgb * 1.25 + f.direct.rgb * 0.75 * (1.0 - f.weather.x * 0.5);
    const float3 dark = f.above.rgb * lerp(1.05, 0.55, f.weather.x);
    const float3 c = lerp(lit, dark, deep) + f.weather.w * float3(0.5, 0.55, 0.7) * deep;
    return lerp(behind, c, thick * 0.94 * smoothstep(0.02, 0.22, d.y));
}
float3 bolt(WorldFrame* f, float3 d, float3 behind) {
    if (f.weather.w <= 0.0 || f.air == nullptr || f.air.bolt.w <= 0.0) {
        return behind;
    }
    const float3 to = f.air.bolt.xyz - f.eye.xyz;
    const float away = max(length(to.xz), 1.0);
    const float2 ahead = to.xz / away;
    const float along = dot(d.xz, ahead);
    if (along <= 0.05) {
        return behind;
    }
    const float t = away / along, y = d.y * t - to.y;
    if (y < 0.0 || y > 220.0) {
        return behind;
    }
    const float2 seed = float2(f.air.bolt.w * 91.0, 0.5);
    const float bent = (puff(float2(y / 26.0, 0.0) + seed, 11) - 0.5) * 34.0 + (puff(float2(y / 7.0, 9.0) + seed, 12) - 0.5) * 9.0 +
                       (puff(float2(y / 2.0, 17.0) + seed, 13) - 0.5) * 2.5;
    const float root = saturate(y / 20.0); // it meets the ground where it struck
    const float aside = abs(dot(d.xz, float2(-ahead.y, ahead.x)) * t - bent * root);
    const float thin = 0.25 + away * 0.0016;
    return behind + float3(0.80, 0.87, 1.0) * (smoothstep(thin * 2.0, thin, aside) * 3.0 + 0.5 * exp(-aside / (thin * 9.0))) * f.weather.w;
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
    float3 c = sky(f, d) + night_sky(f, d);
    if (f.fluid.w == 0 && f.eye.w == 0) {
        c = clouds(f, d, c);
        c = bolt(f, d, c);
    }
    return float4(c, 1.0);
}

// Rain and snow (render/air_draw.h): the place of every drop follows from its number and the time, in a box that
// goes with the eye. The first ones fall, the last quarter of the rain splashes on the ground.
struct DropPush {
    WorldFrame* frame;
    uint drops, splashes, flakes;
};
[[vk::push_constant]] ConstantBuffer<DropPush> drop_push;
struct DropOut {
    float4 position : SV_Position;
    float2 uv;
    float3 at;
    nointerpolation float alpha : ALPHA;
    nointerpolation uint kind : KIND; // 0 rain, 1 splash, 2 snow
};
static const float3 kDropBox = float3(40.0, 24.0, 40.0); // render/air_draw.cpp

[shader("vertex")]
DropOut vs_drop(uint vid : SV_VulkanVertexID, uint iid : SV_VulkanInstanceID) {
    WorldFrame* f = drop_push.frame;
    Air* air = f.air;
    static const float2 kCorners[6] = { float2(0, 0), float2(0, 1), float2(1, 1), float2(0, 0), float2(1, 1), float2(1, 0) };
    const float2 c = kCorners[vid];
    DropOut o;
    o.uv = c;
    o.kind = iid < drop_push.drops ? 0 : iid < drop_push.drops + drop_push.splashes ? 1 : 2;
    const uint h0 = hash(int3(int(iid), 1, 0), 51), h1 = hash(int3(int(iid), 2, 0), 52);
    float3 q = float3(h0 & 0xFFFF, h0 >> 16, h1 & 0xFFFF) / 65536.0 * kDropBox;
    const float luck = float(h1 >> 16) / 65536.0, time = air.drift.w;
    float3 middle;
    float life = 0.0;
    if (o.kind == 1) { // a new place each time
        const float turn = time * 3.0 + luck * 64.0;
        life = frac(turn);
        const uint h = hash(int3(int(iid), int(floor(turn)), 3), 53);
        q = float3(h & 0xFFFF, 0.0, h >> 16) / 65536.0 * kDropBox;
        middle = f.eye.xyz + (frac((q - air.eye.xyz) / kDropBox) - 0.5) * kDropBox;
    } else {
        const float fall = o.kind == 0 ? 18.0 : 1.5;
        float3 gone = float3(air.drift.x, -time * fall, air.drift.z);
        if (o.kind == 2) {
            gone.xz += float2(sin(time * (0.7 + luck) + luck * 40.0), cos(time * (0.9 + luck * 0.5) + luck * 70.0)) * 0.5;
        }
        middle = f.eye.xyz + (frac((q + gone - air.eye.xyz) / kDropBox) - 0.5) * kDropBox;
    }
    const int2 column = int2(floor(middle.xz)) - air.roofs_at.xz;
    const float roof = all(column >= 0) && all(column < 64) ? air.roofs[column.x + 64 * column.y] : 1e9;
    const float3 to = middle - f.eye.xyz;
    const float away = length(to);
    const float3 d = to / max(away, 0.01);
    float3 at;
    o.alpha = smoothstep(20.0, 12.0, away) * smoothstep(0.3, 1.2, away);
    if (o.kind == 0) {
        const float3 way = normalize(float3(f.wind.x * 9.0, -18.0, f.wind.z * 9.0));
        const float3 side = normalize(cross(way, d));
        at = middle - way * 0.75 * (1.0 - c.y) + side * (c.x - 0.5) * (0.012 + 0.0012 * away);
        at.y = max(at.y, roof);
        o.alpha *= 0.42;
    } else {
        const float3 right = normalize(cross(d, abs(d.y) > 0.99 ? float3(0, 0, 1) : float3(0, 1, 0))), up = cross(right, d);
        const float size = o.kind == 1 ? 0.05 + 0.13 * life : 0.04 + 0.035 * luck;
        middle.y = o.kind == 1 ? roof + 0.03 : middle.y;
        at = middle + (o.kind == 1 ? float3(1, 0, 0) * (c.x - 0.5) + float3(0, 0, 1) * (c.y - 0.5)
                                   : right * (c.x - 0.5) + up * (0.5 - c.y)) * size;
        o.alpha *= o.kind == 1 ? 0.55 * (1.0 - life) : 0.95;
    }
    o.at = at;
    o.position = mul(f.view_proj, float4(at, 1.0));
    if (middle.y < roof || roof > 1e8 || int(floor(roof)) > f.anchor.w || abs(middle.y - f.eye.y) > kDropBox.y) {
        o.position = float4(0.0, 0.0, -1.0, 1.0); // under a roof
    }
    return o;
}
[shader("fragment")]
Pixel fs_drop(DropOut i) {
    WorldFrame* f = drop_push.frame;
    const float2 q = i.uv * 2.0 - 1.0;
    const float r = length(q);
    const float shape = i.kind == 0 ? saturate(1.0 - abs(q.x)) * saturate((1.0 - abs(q.y)) * 3.0)
                      : i.kind == 1 ? smoothstep(1.0, 0.8, r) * smoothstep(0.35, 0.7, r)
                                    : smoothstep(1.0, 0.5, r);
    const float3 lit = ambient_light(f, 0.5) + f.direct.rgb * 0.4 + carried_light(f, i.at, float3(0.0));
    const float3 color = i.kind == 2 ? float3(0.95, 0.97, 1.0) * lit : float3(0.80, 0.88, 1.0) * (lit * 0.9 + 0.01);
    return pixel(float4(color, saturate(i.alpha * shape)), f.fluid.w > 0);
}
