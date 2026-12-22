cbuffer MotionViewConstants : register(b0)
{
	float2 RenderExtent;
	float2 Padding;
};

cbuffer ViewDepthConstants : register(b1)
{
	float4 DepthPlanes;
};

Texture2D<float2> MotionInput : register(t1);
Texture2D<float> DepthInput : register(t2);
RWTexture2D<float2> MotionOutput : register(u1);

float ViewDistanceFromDepth(float a_depth)
{
	return DepthPlanes.w / (-a_depth * DepthPlanes.z + DepthPlanes.x);
}

[numthreads(8, 8, 1)]
void main(uint3 a_threadId : SV_DispatchThreadID)
{
	if (any(a_threadId.xy >= uint2(RenderExtent)))
		return;

	float depth = DepthInput[a_threadId.xy];
	float2 motion = MotionInput[a_threadId.xy];
	float centerDistance = ViewDistanceFromDepth(depth);
	float2 accumulatedMotion = 0.0;
	float accumulatedWeight = 0.0;

	for (int y = -2; y <= 2; y++)
	{
		for (int x = -2; x <= 2; x++)
		{
			if (x == 0 && y == 0)
				continue;
			int2 samplePosition = int2(a_threadId.xy) + int2(x, y);
			if (any(samplePosition < 0) || any(samplePosition >= int2(RenderExtent)))
				continue;
			float neighborDistance = ViewDistanceFromDepth(DepthInput[samplePosition]);
			if (neighborDistance < centerDistance)
			{
				float weight = 1.0 / (neighborDistance * neighborDistance + 1.0);
				accumulatedMotion += MotionInput[samplePosition] * weight;
				accumulatedWeight += weight;
			}
		}
	}

	if (accumulatedWeight > 0.0)
		motion = accumulatedMotion / accumulatedWeight;

	MotionOutput[a_threadId.xy] = motion;
}
