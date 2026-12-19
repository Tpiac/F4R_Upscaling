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

static const float kFarBlendStart = 80.0;
static const float kFarBlendEnd = 250.0;
static const float kNearSampleDistanceScale = 0.0005;
static const float kFarSampleDistanceScale = 0.0004;
static const float kFarSampleWeight = 0.45;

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
	float farBlend = smoothstep(kFarBlendStart, kFarBlendEnd, centerDistance);

	if (farBlend > 0.0)
	{
		const float nearThreshold = 0.97;
		const float farThreshold = 0.985;

		float2 accumulatedMotion = 0.0;
		float accumulatedWeight = 0.0;

		for (int y = -1; y <= 1; y++)
		{
			for (int x = -1; x <= 1; x++)
			{
				if (x == 0 && y == 0)
					continue;
				int2 samplePosition = int2(a_threadId.xy) + int2(x, y);
				if (any(samplePosition < 0) || any(samplePosition >= int2(RenderExtent)))
					continue;
				float neighborDistance = ViewDistanceFromDepth(DepthInput[samplePosition]);
				if (neighborDistance < centerDistance * nearThreshold)
				{
					float weight = 1.0 / (neighborDistance * neighborDistance * kNearSampleDistanceScale + 1.0);
					float2 neighborMotion = MotionInput[samplePosition];
					accumulatedMotion += neighborMotion * weight;
					accumulatedWeight += weight;
				}
			}
		}

		if (accumulatedWeight == 0.0)
		{
			for (int y = -2; y <= 2; y++)
			{
				for (int x = -2; x <= 2; x++)
				{
					if (abs(x) <= 1 && abs(y) <= 1)
						continue;
					int2 samplePosition = int2(a_threadId.xy) + int2(x, y);
					if (any(samplePosition < 0) || any(samplePosition >= int2(RenderExtent)))
						continue;
					float neighborDistance = ViewDistanceFromDepth(DepthInput[samplePosition]);
					if (neighborDistance < centerDistance * farThreshold)
					{
						float weight = 1.0 / (neighborDistance * neighborDistance * kFarSampleDistanceScale + 1.0);
						float2 neighborMotion = MotionInput[samplePosition];
						weight *= kFarSampleWeight;
						accumulatedMotion += neighborMotion * weight;
						accumulatedWeight += weight;
					}
				}
			}
		}

		if (accumulatedWeight > 0.0)
		{
			float2 blendedMotion = accumulatedMotion / accumulatedWeight;
			motion = lerp(motion, blendedMotion, farBlend);
		}
	}

	MotionOutput[a_threadId.xy] = motion;
}
