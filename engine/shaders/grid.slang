// Floor grid (y = 0) and axes of the viewport: one full-screen triangle, the floor is found by
// intersecting the pixel's ray with the plane. Lines every voxel and every 16 voxels (one block
// at the default voxel size), the X axis red, the Z axis blue (Y is up). Writes depth, so the model
// hides the grid and the grid hides what is below the floor.
import common;

struct Push {
    FrameData* frame;
};
[[vk::push_constant]] Push push;

struct VsOut {
    float4 position : SV_Position;
    float2 ndc;
};

[shader("vertex")]
VsOut vs_main(uint id : SV_VertexID) {
    const float2 uv = float2((id << 1) & 2, id & 2);
    VsOut o;
    o.ndc = uv * 2.0 - 1.0;
    o.position = float4(o.ndc, 0.0, 1.0);
    return o;
}

struct FsOut {
    float4 color : SV_Target;
    float depth : SV_Depth;
};

float grid_line(float2 coord, float spacing) {
    const float2 c = coord / spacing;
    const float2 w = fwidth(c);
    const float2 g = abs(frac(c - 0.5) - 0.5) / max(w, 1e-5);
    return 1.0 - min(min(g.x, g.y), 1.0);
}

[shader("fragment")]
FsOut fs_main(VsOut i) {
    FrameData f = *push.frame;
    const float4 a = mul(f.inv_view_proj, float4(i.ndc, 1.0, 1.0)); // near plane (reverse Z)
    const float4 b = mul(f.inv_view_proj, float4(i.ndc, 0.0, 1.0)); // far plane
    const float3 o = a.xyz / a.w, e = b.xyz / b.w;
    const float3 d = e - o;
    if (abs(d.y) < 1e-6) {
        discard;
    }
    const float t = -o.y / d.y;
    if (t < 0.0 || t > 1.0) {
        discard;
    }
    const float3 p = o + d * t;
    const float4 clip = mul(f.view_proj, float4(p, 1.0));

    // Fade with distance and at grazing angles (lines alias there).
    const float dist = length(p - f.eye.xyz);
    const float fade = saturate(1.0 - dist / 2048.0) * saturate(abs(normalize(d).y) * 4.0);
    const float minor = grid_line(p.xz, 1.0) * 0.18;
    const float major = grid_line(p.xz, 16.0) * 0.45;
    float3 color = float3(0.55, 0.55, 0.57);
    float alpha = max(minor, major) * fade;
    const float2 w = fwidth(p.xz) * 1.5;
    if (abs(p.z) < w.y) { // X axis
        color = float3(0.85, 0.22, 0.25);
        alpha = 0.9 * saturate(fade + 0.3);
    } else if (abs(p.x) < w.x) { // Z axis
        color = float3(0.2, 0.42, 0.9);
        alpha = 0.9 * saturate(fade + 0.3);
    }
    if (alpha < 0.004) {
        discard;
    }
    FsOut r;
    r.color = float4(srgb_to_linear(color), alpha);
    r.depth = clip.z / clip.w;
    return r;
}

// The floor under a lit model: only its shadow (phase 3 E5).
[shader("fragment")]
FsOut fs_floor(VsOut i) {
    FrameData f = *push.frame;
    const float4 a = mul(f.inv_view_proj, float4(i.ndc, 1.0, 1.0));
    const float4 b = mul(f.inv_view_proj, float4(i.ndc, 0.0, 1.0));
    const float3 o = a.xyz / a.w, d = b.xyz / b.w - o;
    const float t = -o.y / d.y;
    if (d.y > -1e-6 || t < 0.0 || t > 1.0) {
        discard;
    }
    const float3 p = o + d * t;
    const float dark = 1.0 - key_light_visible(f, p, float3(0, 1, 0));
    if (dark < 0.004) {
        discard;
    }
    const float4 clip = mul(f.view_proj, float4(p, 1.0));
    FsOut r;
    r.color = float4(0.0, 0.0, 0.0, dark * 0.45);
    r.depth = clip.z / clip.w;
    return r;
}
