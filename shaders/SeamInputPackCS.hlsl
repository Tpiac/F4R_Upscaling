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

static const uint kExponentMask = 0x7F800000;
static const float kMaterialClassScale = 255.0;
static const uint kWaterMaterialClassFirst = 2;
static const uint kWaterMaterialClassLast = 3;

bool IsFiniteColor(float4 a_color)
{
	return all((asuint(a_color) & kExponentMask) != kExponentMask);
}

bool IsWaterMaterial(float a_alpha)
{
	const uint materialClass = (uint)round(a_alpha * kMaterialClassScale);
	return materialClass == kWaterMaterialClassFirst || materialClass == kWaterMaterialClassLast;
}

float4 RepairNonFiniteColor(int2 a_coord, uint2 a_extent)
{
	const int2 maxCoord = int2(a_extent) - 1;
	float4 sum = 0.0;
	float count = 0.0;
	[loop] for (int radius = 1; radius <= 16 && count == 0.0; radius *= 2)
	{
		[unroll] for (int tap = 0; tap < 4; ++tap)
		{
			const int2 offset = int2(
				(tap & 1) ? 0 : (tap == 0 ? -radius : radius),
				(tap & 1) ? (tap == 1 ? -radius : radius) : 0);
			const float4 neighbor = ColorSource[clamp(a_coord + offset, 0, maxCoord)];
			if (IsFiniteColor(neighbor))
			{
				sum += neighbor;
				count += 1.0;
			}
		}
	}
	return count > 0.0 ? sum / count : 0.0;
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
