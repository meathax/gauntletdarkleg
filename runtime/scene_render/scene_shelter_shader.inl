R"HLSL(
    // Tail of the shared b1 frame buffer. See weather::Shelter.
    float4 wx_grid;
    float4 wx_top[3600];
};
bool wx_exposed(float3 world) {
    float2 uv = (world.xz - wx_grid.xy) * wx_grid.z;
    if (wx_grid.w < 0.5 || any(uv < 0.0) || any(uv >= 120.0)) return false;
    uint cell = uint(uv.y) * 120u + uint(uv.x);
    return world.y + 0.06 >= wx_top[cell >> 2u][cell & 3u];
}
)HLSL"
