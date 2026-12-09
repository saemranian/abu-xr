struct PSInput {
    float4 clip_pos : SV_POSITION;
    [[vk::location(0)]] float4 color : COLOR0;
};

float4 main(PSInput input) : SV_Target0 {
    return input.color;
}
