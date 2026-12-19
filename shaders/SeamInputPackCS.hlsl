cbuffer SeamInputConstants : register(b0)
{
	float2 SamplingExtent;
};

Texture2D<float4> ColorSource : register(t0);
Texture2D<float4> MaterialSource : register(t1);
Texture2D<float2> MotionSource : register(t2);
Texture2D<float> DepthSource : register(t3);

RWTexture2D<float4> PreparedColor : register(u0);
RWTexture2D<float> TransparencyOutput : register(u1);
RWTexture2D<float2> PreparedMotion : register(u2);
RWTexture2D<float> PreparedDepth : register(u3);

static const uint kNonFiniteExponent = 0x7F800000;
static const float kMaterialClassScale = 255.0;
static const uint kWaterMaterialClassFirst = 2;
static const uint kWaterMaterialClassLast = 3;

bool IsFiniteColor(float4 a_color)
{
	return all((asuint(a_color) & kNonFiniteExponent) != kNonFiniteExponent);
}

bool IsWaterMaterial(float a_alpha)
{
	const uint materialClass = (uint)round(a_alpha * kMaterialClassScale);
	return materialClass == kWaterMaterialClassFirst || materialClass == kWaterMaterialClassLast;
}

float4 RepairNonFiniteColor(int2 a_coord, uint2 a_extent)
{
	const int2 lastTexel = int2(a_extent) - 1;
	float4 accumulatedColor = 0.0;
	float finiteCount = 0.0;
	[loop] for (int ringStep = 1; ringStep <= 16 && finiteCount == 0.0; ringStep *= 2)
	{
		[unroll] for (int ringTap = 0; ringTap < 4; ++ringTap)
		{
			const int axis = ringTap & 1;
			const int direction = ringTap < 2 ? -1 : 1;
			const int2 tapOffset = axis == 0
				? int2(direction * ringStep, 0)
				: int2(0, direction * ringStep);
			const float4 tapColor = ColorSource[clamp(a_coord + tapOffset, 0, lastTexel)];
			if (IsFiniteColor(tapColor))
			{
				accumulatedColor += tapColor;
				finiteCount += 1.0;
			}
		}
	}
	return finiteCount > 0.0 ? accumulatedColor / finiteCount : 0.0;
}

[numthreads(8, 8, 1)]
void main(uint3 a_dispatchId : SV_DispatchThreadID)
{
	const uint2 extent = (uint2)SamplingExtent;
	if (any(a_dispatchId.xy >= extent))
		return;

	const int2 coord = int2(a_dispatchId.xy);

	const float4 color = ColorSource[coord];
	if (IsFiniteColor(color))
	{
		PreparedColor[coord] = color;
	}
	else
	{
		PreparedColor[coord] = RepairNonFiniteColor(coord, extent);
	}

	TransparencyOutput[coord] = IsWaterMaterial(MaterialSource[coord].a) ? 1.0 : 0.0;
	PreparedMotion[coord] = MotionSource[coord];
	PreparedDepth[coord] = DepthSource[coord];
}
