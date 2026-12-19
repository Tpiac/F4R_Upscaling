Texture2D<float> DepthSource : register(t0);

RWTexture2D<float> LinearDepthTarget : register(u0);

cbuffer DepthLinearizeConstants : register(b0)
{
	uint2 screenExtent;
	uint2 renderExtent;
	float4 depthPlanes;
}

float ViewDistance(float a_rawDepth)
{
	const float denominator = depthPlanes.x - a_rawDepth * depthPlanes.z;
	return depthPlanes.w / denominator;
}

[numthreads(8, 8, 1)] void main(uint3 a_dispatchId : SV_DispatchThreadID) {
	const uint2 targetTexel = a_dispatchId.xy;
	if (targetTexel.x >= screenExtent.x || targetTexel.y >= screenExtent.y)
		return;

	const uint2 sourceTexel = targetTexel * renderExtent / screenExtent;
	const float rawDepth = DepthSource[sourceTexel];

	LinearDepthTarget[targetTexel] = ViewDistance(rawDepth);
}
