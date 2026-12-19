cbuffer NearestExtentConstants : register(b0)
{
	float2 SamplingExtent;
};

Texture2D<uint2> StencilSource : register(t0);

struct VSOutput
{
	float4 Position : SV_POSITION;
	float2 TexCoord : TEXCOORD0;
};

void main(VSOutput a_input)
{
	uint sourceWidth;
	uint sourceHeight;
	StencilSource.GetDimensions(sourceWidth, sourceHeight);
	const float2 sourceSize = float2(sourceWidth, sourceHeight);
	const float2 uvToSource = SamplingExtent / sourceSize;

	const uint2 sourceTexel = min(uint2(a_input.Position.xy * uvToSource), uint2(SamplingExtent) - 1);
	if (StencilSource[sourceTexel].g != 255)
		discard;
}
