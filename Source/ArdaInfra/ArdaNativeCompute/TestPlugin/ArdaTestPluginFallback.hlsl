struct FArdaTestPluginFillConstants
{
	uint Base;
	uint Count;
};

#ifdef __spirv__
[[vk::push_constant]]
#endif
ConstantBuffer<FArdaTestPluginFillConstants> Params : register(b0);
RWByteAddressBuffer Output : register(u0);

[numthreads(16, 1, 1)]
void main(uint3 DispatchThreadId: SV_DispatchThreadID)
{
	if (DispatchThreadId.x < Params.Count)
	{
		Output.Store(DispatchThreadId.x * 4, Params.Base + DispatchThreadId.x);
	}
}
