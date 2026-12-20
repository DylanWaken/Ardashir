/** @file ArdaD3D12AgilityExport.cpp
 * Exports Direct3D 12 Agility SDK 1.620.2 selector symbols directly from host executables.
 * The Windows D3D12 loader inspects the process executable's export table when resolving
 * the application-local D3D12Core.dll, even when the D3D12 runtime itself lives in a DLL.
 */
#include <cstdint>

extern "C"
{
	__declspec(dllexport) extern const uint32_t D3D12SDKVersion = 620;
	__declspec(dllexport) extern const char* D3D12SDKPath = ".\\D3D12\\";
}
