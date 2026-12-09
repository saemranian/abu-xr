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

struct GizmoPush {
    float4x4 model;
    float4 color;
};

[[vk::push_constant]]
GizmoPush pc;

struct VSInput {
    [[vk::location(0)]] float3 pos : POSITION;
    [[vk::location(1)]] float3 color : NORMAL;
};

struct VSOutput {
    float4 clip_pos : SV_POSITION;
    [[vk::location(0)]] float4 color : COLOR0;
};

VSOutput main(VSInput input) {
    VSOutput o;
    float4 world = mul(pc.model, float4(input.pos, 1.0));
    float4 view_pos = mul(ubo.view, world);
    o.clip_pos = mul(ubo.proj, view_pos);
    o.color = float4(input.color * pc.color.rgb, pc.color.a);
    return o;
}
