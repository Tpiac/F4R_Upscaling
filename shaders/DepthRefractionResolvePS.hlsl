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
	uint allocationWidth;
	uint allocationHeight;
	DepthSource.GetDimensions(allocationWidth, allocationHeight);
	const float2 allocation = float2(allocationWidth, allocationHeight);
	const float2 uvScale = SamplingExtent / allocation;
	const float2 uvLimit = (SamplingExtent - 0.5) / allocation;

	const float2 clampedUv = clamp(a_input.TexCoord * uvScale, 0.0, uvLimit);
	const float2 jitterFreeUv = clamp(clampedUv - JitterUv, 0.0, uvLimit);

	const float depth = DepthSource.SampleLevel(LinearClamp, jitterFreeUv, 0);

	PSOutput output;
	output.Refraction = RefractionSource.SampleLevel(LinearClamp, jitterFreeUv, 0);
	output.Depth = depth;
	return output;
}
