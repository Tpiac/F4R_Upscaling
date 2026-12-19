cbuffer EdgeClampConstants : register(b0)
{
	float2 ActiveExtent;
	float2 Padding;
};

Texture2D<float4> ChainColor : register(t0);
SamplerState LinearClamp : register(s0);

struct UpscaleVSOut
{
	float4 Position : SV_POSITION;
	float2 TexCoord : TEXCOORD0;
};

float4 main(UpscaleVSOut a_input) : SV_TARGET
{
	uint allocationWidth;
	uint allocationHeight;
	ChainColor.GetDimensions(allocationWidth, allocationHeight);
	const float2 allocation = float2(allocationWidth, allocationHeight);
	const float2 uvScale = ActiveExtent / allocation;
	const float2 uvLimit = (ActiveExtent - 0.5f) / allocation;

	const float2 scaledUv = a_input.TexCoord * uvScale;
	const float2 clampedUv = min(scaledUv, uvLimit);
	return ChainColor.SampleLevel(LinearClamp, clampedUv, 0.0f);
}
