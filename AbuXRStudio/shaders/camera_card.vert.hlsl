struct SceneUBO {
    float4x4 view;
    float4x4 proj;
    float4 cam_pos;
    float4 key_light_dir;
    float4 key_light_color;
    float4 fill_light_dir;
    float4 fill_light_color;
};

[[vk::binding(0, 0)]]
ConstantBuffer<SceneUBO> ubo : register(b0, space0);

struct CardPush {
    float4x4 model;
    uint packed_id;
    uint key_mode;         // 0 = Opaque, 1 = GreenCYC Chroma Preview, 2 = Luma/Dark-BG Matte Preview
    float chroma_thresh;
    float pad;
};

[[vk::push_constant]]
CardPush pc;

struct VSOutput {
    float4 clip_pos : SV_POSITION;
    [[vk::location(0)]] float3 world_normal : TEXCOORD0;
    [[vk::location(1)]] float2 uv : TEXCOORD1;
    [[vk::location(2)]] float linear_depth : TEXCOORD2;
};

static const float2 kQuadPos[6] = {
    float2(-0.5, 0.0), float2( 0.5, 0.0), float2( 0.5, 1.0),
    float2(-0.5, 0.0), float2( 0.5, 1.0), float2(-0.5, 1.0)
};

static const float2 kQuadUV[6] = {
    float2(0.0, 1.0), float2(1.0, 1.0), float2(1.0, 0.0),
    float2(0.0, 1.0), float2(1.0, 0.0), float2(0.0, 0.0)
};

VSOutput main(uint vid : SV_VertexID) {
    VSOutput o;
    float3 local_pos = float3(kQuadPos[vid], 0.0);
    float4 world = mul(pc.model, float4(local_pos, 1.0));
    float4 view_pos = mul(ubo.view, world);
    o.clip_pos = mul(ubo.proj, view_pos);
    o.world_normal = normalize(mul((float3x3)pc.model, float3(0.0, 0.0, 1.0)));
    o.uv = kQuadUV[vid];
    o.linear_depth = max(0.01, -view_pos.z);
    return o;
}
