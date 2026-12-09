[[vk::binding(0, 0)]] Texture2D<float4> uBeautyTex : register(t0, space0);
[[vk::binding(1, 0)]] Texture2D<float>  uDepthTex  : register(t1, space0);
[[vk::binding(2, 0)]] Texture2D<uint>   uIdTex     : register(t2, space0);
[[vk::binding(3, 0)]] Texture2D<float4> uNormalTex : register(t3, space0);

struct VisPush {
    uint mode; // 0 = Beauty, 1 = LinearDepth, 2 = ObjectID, 3 = WorldNormals, 4 = FG Alpha
    float max_depth_m;
    uint width;
    uint height;
};

[[vk::push_constant]]
VisPush pc;

struct PSInput {
    float4 clip_pos : SV_POSITION;
    [[vk::location(0)]] float2 uv : TEXCOORD0;
};

float3 idToColor(uint packed_id) {
    if (packed_id == 0) return float3(0.03, 0.03, 0.04);
    uint sem_id = (packed_id >> 16) & 0xFFFFu;
    if (sem_id == 65530u) return float3(0.06, 0.85, 0.55); // Live Actor Card highlight
    uint h = packed_id * 747796405u + 2891336453u;
    h = ((h >> ((h >> 28u) + 4u)) ^ h) * 277803737u;
    h = (h >> 22u) ^ h;
    return float3(
        0.25 + 0.75 * float((h >> 0)  & 0xFFu) / 255.0,
        0.25 + 0.75 * float((h >> 8)  & 0xFFu) / 255.0,
        0.25 + 0.75 * float((h >> 16) & 0xFFu) / 255.0
    );
}

float4 main(PSInput input) : SV_Target0 {
    int2 pix = int2(
        clamp(int(input.clip_pos.x), 0, int(pc.width) - 1),
        clamp(int(input.clip_pos.y), 0, int(pc.height) - 1)
    );

    if (pc.mode == 0) {
        return uBeautyTex.Load(int3(pix, 0));
    } else if (pc.mode == 1) {
        float d = uDepthTex.Load(int3(pix, 0));
        if (d <= 0.0 || d > pc.max_depth_m * 10.0) {
            return float4(0.02, 0.02, 0.03, 1.0);
        }
        float v = saturate(1.0 - d / max(pc.max_depth_m, 0.1));
        return float4(v, v * 0.92, v * 0.85, 1.0);
    } else if (pc.mode == 2) {
        uint pid = uIdTex.Load(int3(pix, 0));
        return float4(idToColor(pid), 1.0);
    } else if (pc.mode == 3) {
        float4 n = uNormalTex.Load(int3(pix, 0));
        if (dot(n.xyz, n.xyz) < 0.01) {
            return float4(0.02, 0.02, 0.03, 1.0);
        }
        return float4(normalize(n.xyz) * 0.5 + 0.5, 1.0);
    } else {
        float a = uBeautyTex.Load(int3(pix, 0)).a;
        return float4(a, a, a, 1.0);
    }
}
