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

struct PSInput {
    float4 clip_pos : SV_POSITION;
    [[vk::location(0)]] float3 world_pos : TEXCOORD0;
    [[vk::location(1)]] float3 world_normal : TEXCOORD1;
    [[vk::location(2)]] float2 uv : TEXCOORD2;
    [[vk::location(3)]] float linear_depth : TEXCOORD3;
};

struct PSOutput {
    float4 beauty       : SV_Target0; // RGBA8_UNORM
    float  linear_depth : SV_Target1; // R32_SFLOAT
    uint   object_id    : SV_Target2; // R32_UINT
    float4 world_normal : SV_Target3; // RGBA16_SFLOAT
};

PSOutput main(PSInput input) {
    PSOutput o;
    float3 N = normalize(input.world_normal);
    float3 V = normalize(ubo.cam_pos.xyz - input.world_pos);

    float3 L1 = normalize(ubo.key_light_dir.xyz);
    float3 L2 = normalize(ubo.fill_light_dir.xyz);

    float ndl1 = max(dot(N, L1), 0.0);
    float ndl2 = max(dot(N, L2), 0.0);

    // Subtle procedural grid on ShadowCatcher (layer_tag == 2) or Reflector (layer_tag == 3)
    float3 albedo = pc.base_color.rgb;
    if (pc.layer_tag == 2 || pc.layer_tag == 3) {
        float2 g = abs(frac(input.world_pos.xz - 0.5) - 0.5) / max(fwidth(input.world_pos.xz), 0.002);
        float line_m = 1.0 - min(min(g.x, g.y), 1.0);
        albedo = lerp(albedo, albedo * 1.35 + float3(0.02, 0.06, 0.05), line_m * 0.45);
    }

    // Specular Blinn-Phong highlight
    float3 H1 = normalize(L1 + V);
    float shininess = lerp(128.0, 6.0, clamp(pc.roughness, 0.0, 1.0));
    float spec1 = pow(max(dot(N, H1), 0.0), shininess) * (1.0 - pc.roughness * 0.7);

    float3 ambient = albedo * 0.20;
    float3 diffuse = albedo * (ndl1 * ubo.key_light_color.rgb * ubo.key_light_color.a +
                               ndl2 * ubo.fill_light_color.rgb * ubo.fill_light_color.a);
    float3 spec_col = lerp(float3(0.04, 0.04, 0.04), albedo, pc.metallic);
    float3 lit = ambient + diffuse + spec_col * spec1 * ubo.key_light_color.rgb;

    // Simple ACES filmic shoulder for crisp preview
    lit = (lit * (2.51 * lit + 0.03)) / (lit * (2.43 * lit + 0.59) + 0.14);
    lit = pow(saturate(lit), 1.0 / 2.2);

    o.beauty = float4(lit, 1.0);
    o.linear_depth = input.linear_depth;
    o.object_id = pc.packed_id;
    o.world_normal = float4(N, clamp(pc.roughness, 0.0, 1.0));
    return o;
}
