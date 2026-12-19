cbuffer DepthResolveConstants : register(b0)
{
	float2 SamplingExtent;
	float2 JitterUv;
};

SamplerState LinearClamp : register(s0);

Texture2D<float4> RefractionSource : register(t0);
Texture2D<float> DepthSource : register(t1);

struct VSOutput
{
	float4 Position : SV_POSITION;
	float2 TexCoord : TEXCOORD0;
};

struct PSOutput
{
	float4 Refraction : SV_Target0;
	float Depth : SV_Depth;
};

PSOutput main(VSOutput a_input)
{
	uint width;
	uint height;
	DepthSource.GetDimensions(width, height);
	const float2 allocation = float2(width, height);
	const float2 sourceScale = SamplingExtent / allocation;
	const float2 maxSourceUv = (SamplingExtent - 0.5) / allocation;

	float2 uv = clamp(a_input.TexCoord * sourceScale, 0.0, maxSourceUv);
	uv = clamp(uv - JitterUv, 0.0, maxSourceUv);

	float depth = DepthSource.SampleLevel(LinearClamp, uv, 0);

	PSOutput output;
	output.Refraction = RefractionSource.SampleLevel(LinearClamp, uv, 0);
	output.Depth = depth;
	return output;
}
