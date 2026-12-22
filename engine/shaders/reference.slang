// Reference pictures of the model editor: a quad in the model's space, its pixels read from a
// buffer by address (no descriptors, like the rest of the viewport).
import common;

struct Picture { // render/renderer.cpp, PictureData: keep in sync
    float4 corner;  // xyz: the top-left corner
    float4 right;   // xyz: along the whole width
    float4 down;    // xyz: along the whole height
    int2 size;
    float opacity;
    float pad;
};

struct Push {
    FrameData* frame;
    uint* pixels; // RGBA8 (sRGB), row by row
    Picture* picture;
};
[[vk::push_constant]] Push push;

struct VsOut {
    float4 position : SV_Position;
    float2 uv;
};

[shader("vertex")]
VsOut vs_main(uint id : SV_VertexID) {
    static const float2 kUv[6] = { float2(0, 0), float2(1, 0), float2(1, 1), float2(0, 0), float2(1, 1), float2(0, 1) };
    const Picture p = *push.picture;
    VsOut o;
    o.uv = kUv[id % 6];
    o.position = mul(push.frame.view_proj, float4(p.corner.xyz + p.right.xyz * o.uv.x + p.down.xyz * o.uv.y, 1.0));
    return o;
}

[shader("fragment")]
float4 fs_main(VsOut i) : SV_Target {
    const Picture p = *push.picture;
    const int2 at = clamp(int2(i.uv * float2(p.size)), int2(0), p.size - 1);
    const uint c = push.pixels[at.y * p.size.x + at.x];
    const float3 rgb = float3(c & 255, (c >> 8) & 255, (c >> 16) & 255) / 255.0;
    return float4(srgb_to_linear(rgb), float(c >> 24) / 255.0 * p.opacity);
}
