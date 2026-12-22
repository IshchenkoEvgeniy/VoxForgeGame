// What the shaders of the world share (world.slang, entity.slang).
module world_common;
import common;

public struct Item { // render/world_meshes.h
    public int3 origin; // of the chunk, relative to WorldFrame.anchor
    public uint kind;   // 0 cubes, 1 lid of the cut, 2 block models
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
    public uint4 options;  // x: AO, y: side of the pictures, z: texels per layer, w: 1 = cut open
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

public float3 sky(WorldFrame* f, float3 d) {
    const float up = saturate(d.y);
    float3 c = lerp(float3(0.62, 0.74, 0.86), float3(0.16, 0.34, 0.68), pow(up, 0.6));
    c = lerp(c, float3(0.42, 0.47, 0.52), saturate(-d.y * 3.0)); // below the horizon
    const float k = saturate(dot(d, f.sun.xyz));
    return c + float3(1.0, 0.85, 0.6) * (pow(k, 64.0) * 0.25 + smoothstep(0.9994, 0.9997, k) * 4.0);
}
