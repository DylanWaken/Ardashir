RWByteAddressBuffer Output : register(u0);

struct FArdaTestFillConstants
{
	uint Base;
	uint Count;
};

#ifdef __spirv__
[[vk::push_constant]]
#endif
ConstantBuffer<FArdaTestFillConstants> Constants : register(b0);

[numthreads(16, 1, 1)]
void main(uint3 Id : SV_DispatchThreadID)
{
	if (Id.x < Constants.Count)
	{
		Output.Store(Id.x * 4, Constants.Base + Id.x);
	}
}
