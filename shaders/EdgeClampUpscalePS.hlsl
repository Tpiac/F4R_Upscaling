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
	uint width;
	uint height;
	ChainColor.GetDimensions(width, height);
	const float2 allocationSize = float2(width, height);
	const float2 extentScale = ActiveExtent / allocationSize;
	const float2 maxSampleUv = (ActiveExtent - 0.5f) / allocationSize;
	return ChainColor.SampleLevel(LinearClamp, min(a_input.TexCoord * extentScale, maxSampleUv), 0.0f);
}
