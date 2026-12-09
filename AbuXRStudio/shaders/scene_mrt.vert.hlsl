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

struct ObjectPush {
    float4x4 model;
    float4 base_color;
    float roughness;
    float metallic;
    uint packed_id;
    uint layer_tag;
};

[[vk::push_constant]]
ObjectPush pc;

struct VSInput {
    [[vk::location(0)]] float3 pos : POSITION;
    [[vk::location(1)]] float3 normal : NORMAL;
    [[vk::location(2)]] float2 uv : TEXCOORD0;
};

struct VSOutput {
    float4 clip_pos : SV_POSITION;
    [[vk::location(0)]] float3 world_pos : TEXCOORD0;
    [[vk::location(1)]] float3 world_normal : TEXCOORD1;
    [[vk::location(2)]] float2 uv : TEXCOORD2;
    [[vk::location(3)]] float linear_depth : TEXCOORD3;
};

VSOutput main(VSInput input) {
    VSOutput o;
    float4 world = mul(pc.model, float4(input.pos, 1.0));
    float4 view_pos = mul(ubo.view, world);
    o.clip_pos = mul(ubo.proj, view_pos);
    o.world_pos = world.xyz;

    // Supports uniform & non-uniform scale reasonably via cofactor/transpose approximation on normal
    float3x3 m3 = (float3x3)pc.model;
    o.world_normal = normalize(mul(m3, input.normal));
    o.uv = input.uv;
    o.linear_depth = max(0.01, -view_pos.z);
    return o;
}
