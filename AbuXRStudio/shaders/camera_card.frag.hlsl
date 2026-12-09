[[vk::binding(1, 0)]]
Texture2D<float4> uCameraTex : register(t1, space0);

[[vk::binding(2, 0)]]
SamplerState uCameraSamp : register(s2, space0);

struct CardPush {
    float4x4 model;
    uint packed_id;
    uint key_mode;         // 0 = Opaque, 1 = GreenCYC Chroma, 2 = Dark-BG Preview Matte
    float chroma_thresh;
    float pad;
};

[[vk::push_constant]]
CardPush pc;

struct PSInput {
    float4 clip_pos : SV_POSITION;
    [[vk::location(0)]] float3 world_normal : TEXCOORD0;
    [[vk::location(1)]] float2 uv : TEXCOORD1;
    [[vk::location(2)]] float linear_depth : TEXCOORD2;
};

struct PSOutput {
    float4 beauty       : SV_Target0;
    float  linear_depth : SV_Target1;
    uint   object_id    : SV_Target2;
    float4 world_normal : SV_Target3;
};

PSOutput main(PSInput input) {
    float4 tex = uCameraTex.Sample(uCameraSamp, input.uv);
    float alpha = tex.a;

    if (pc.key_mode == 1) {
        // Simple Green CYC preview keyer (hardware Ultimatte/MatAnyone-E replaces this in Phase 3)
        float green_excess = tex.g - max(tex.r, tex.b);
        alpha = 1.0 - smoothstep(pc.chroma_thresh * 0.5, pc.chroma_thresh, green_excess);
        // Subtle green spill clamp
        tex.g = min(tex.g, max(tex.r, tex.b) + 0.02);
    } else if (pc.key_mode == 2) {
        // Synthetic / dark studio backdrop matte preview (strips low-chroma dark backdrop)
        float chroma = max(tex.r, max(tex.g, tex.b)) - min(tex.r, min(tex.g, tex.b));
        float luma = dot(tex.rgb, float3(0.299, 0.587, 0.114));
        float fg_score = luma + chroma * 1.5;
        alpha = smoothstep(0.22, 0.34, fg_score);
    }

    if (alpha < 0.05) {
        discard;
    }

    PSOutput o;
    o.beauty = float4(tex.rgb, alpha);
    o.linear_depth = input.linear_depth;
    o.object_id = pc.packed_id;
    o.world_normal = float4(normalize(input.world_normal), 0.5);
    return o;
}
