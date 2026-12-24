// What the shaders of the world share (world.slang, entity.slang).
module world_common;
import common;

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
    public float4 sun;     // towards it
    public int4 anchor;    // w: voxels at this height and above are cut away (relative)
    public float4 fog;     // x: metres aside, y: metres up and down at which it hides everything; 0: none; z: metres aside where chunks end
                           // and the far land takes over, w: how wide the change is, 0: at once
    public uint4 options;  // x: AO, y: side of the pictures, z: texels per layer, w: 1 = cut open
    public int4 mark;      // xyz: the marked voxel, relative; w: 1 = there is one
    public float4 cracks;  // x: 0 none .. 1 about to break; y: metres at which plants are gone, 0: never; z: seconds, for waves
    public float4 fluid;   // rgb: of the fluid the eye is in; w: how much of it a metre hides, 0: in the air
    public Item* items;
    public StateLook* states;
    public uint* texels;
    public ModelQuad* quads;
};
public float4 light_of(uint v) { // rgb of lamps, a: sky
    return float4((v >> 4) & 15, (v >> 8) & 15, (v >> 12) & 15, v & 15) / 15.0;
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
    float3 c = lerp(float3(0.62, 0.74, 0.86), float3(0.16, 0.34, 0.68), pow(up, 0.6));
    c = lerp(c, float3(0.42, 0.47, 0.52), saturate(-d.y * 3.0)); // below the horizon
    const float k = saturate(dot(d, f.sun.xyz));
    return c + float3(1.0, 0.85, 0.6) * (pow(k, 64.0) * 0.25 + smoothstep(0.9994, 0.9997, k) * 4.0);
}
