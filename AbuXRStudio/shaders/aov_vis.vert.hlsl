struct VSOutput {
    float4 clip_pos : SV_POSITION;
    [[vk::location(0)]] float2 uv : TEXCOORD0;
};

VSOutput main(uint vid : SV_VertexID) {
    VSOutput o;
    float2 uv = float2((vid << 1) & 2, vid & 2);
    o.uv = uv;
    o.clip_pos = float4(uv * 2.0 - 1.0, 0.0, 1.0);
    return o;
}
