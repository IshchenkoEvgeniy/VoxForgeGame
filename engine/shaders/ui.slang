// The interface of a game (ui/game_ui_render.cpp): triangles of RmlUi. Vertices, indices and pictures are
// read through buffer addresses. Colours come premultiplied in sRGB; the target is sRGB, so they are made
// linear here and blended as premultiplied.
import common;

struct Vertex {
    float x, y;
    uint color; // RGBA8, premultiplied
    float u, v;
};

struct Push {
    float4 columns[4]; // of the transform
    Vertex* vertices;
    uint* indices;
    uint* texels; // RGBA8, premultiplied, row by row; null: plain colour
    float2 offset;
    float2 screen; // pixels
    uint2 size;    // of the picture
    uint sharp;    // 1: texels stay squares at any size, only their edges are smoothed
};
[[vk::push_constant]] Push push;

struct VsOut {
    float4 pos : SV_Position;
    [[vk::location(0)]] float4 color : COLOR;
    [[vk::location(1)]] float2 uv : TEXCOORD;
};

float4 unpack(uint c) {
    return float4(c & 255, c >> 8 & 255, c >> 16 & 255, c >> 24) / 255.0;
}

[shader("vertex")]
VsOut vs_main(uint id : SV_VertexID) {
    Vertex v = push.vertices[push.indices[id]];
    float4 p = push.columns[0] * (v.x + push.offset.x) + push.columns[1] * (v.y + push.offset.y) + push.columns[3];
    VsOut o;
    o.pos = float4(p.xy / push.screen * 2.0 - p.w, 0, p.w);
    o.color = unpack(v.color);
    o.uv = float2(v.u, v.v);
    return o;
}

float4 texel(int2 at) {
    at = clamp(at, int2(0), int2(push.size) - 1);
    return unpack(push.texels[at.y * push.size.x + at.x]);
}

[shader("fragment")]
float4 fs_main(VsOut i) : SV_Target {
    float4 c = i.color;
    if (push.size.x != 0) {
        float2 at = i.uv * float2(push.size);
        if (push.sharp != 0) {
            float2 edge = floor(at + 0.5);
            at = edge + clamp((at - edge) / clamp(fwidth(at), 1e-4, 1.0), -0.5, 0.5);
        }
        at -= 0.5;
        int2 base = int2(floor(at));
        float2 f = at - floor(at);
        c *= lerp(lerp(texel(base), texel(base + int2(1, 0)), f.x),
                  lerp(texel(base + int2(0, 1)), texel(base + int2(1, 1)), f.x), f.y);
    }
    if (c.a <= 0) {
        discard;
    }
    return float4(srgb_to_linear(saturate(c.rgb / c.a)) * c.a, c.a);
}
