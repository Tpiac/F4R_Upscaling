cbuffer NearestExtentConstants : register(b0)
{
	float2 SamplingExtent;
};

Texture2D<float2> MotionSource : register(t0);
Texture2D<float4> MaterialSource : register(t1);
Texture2D<float4> VatsSource : register(t2);

struct VSOutput
{
	float4 Position : SV_POSITION;
	float2 TexCoord : TEXCOORD0;
};

struct PSOutput
{
	float2 Motion : SV_Target0;
	float4 Material : SV_Target1;
	float4 Vats : SV_Target2;
};

PSOutput main(VSOutput a_input)
{
	uint sourceWidth;
	uint sourceHeight;
	MotionSource.GetDimensions(sourceWidth, sourceHeight);
	const float2 sourceSize = float2(sourceWidth, sourceHeight);
	const float2 uvToSource = SamplingExtent / sourceSize;
	const uint2 lastTexel = uint2(SamplingExtent) - 1;

	const uint2 sourceTexel = min(uint2(a_input.Position.xy * uvToSource), lastTexel);

	PSOutput output;
	output.Motion = MotionSource[sourceTexel];
	output.Material = MaterialSource[sourceTexel];
	output.Vats = VatsSource[sourceTexel];
	return output;
}
