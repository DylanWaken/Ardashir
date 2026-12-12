# ArdaBackend

ArdaBackend defines the rendering hardware interface used to create GPU
resources, record commands, and submit work. Start with the
[Inside ArdaBackend](../../../Docs/stories/02-backend-architecture.html) to explore the facade and provider design. Include `ArdaBackend.h` for the facade API and the headers for the
provider features you use.

`Public/ArdaBackend.h` declares process configuration, backend and provider
registration, adapter and device selection, initialization, presentation startup,
and shutdown. The lifecycle implementation lives in `Private/ArdaBackend.cpp`.

`Public` contains `ArdaBackend.h`, `RHI`, `NativeCompute`, and `FileOperations`.
`Private` mirrors the public categories for implementation and internal state.
Find backend tests and their shader fixtures in `Tests`.

Vulkan and D3D12 graphics modules and CUDA, CiG, and NVAPI compute providers are
implemented in `ArdaBackendImpls`. Graphics modules implement the contracts in
`RHI/Providers`. Native compute providers implement `IArdaNativeComputeProvider`
and register with the facade in `NativeCompute/ArdaNativeCompute.h`.

| Directory | Responsibility |
| --- | --- |
| `ArdaBackend.h` and `Private/ArdaBackend.cpp` | Process lifecycle, backend and external-provider registration, configuration, device selection and presentation startup. |
| `RHI/Context` | Resource lifetime tracking, shader compiler, pipeline cache and allocator contexts. |
| `RHI/Device` | Adapter identities, device interfaces and implementation, and device diagnostics. |
| `RHI/Providers` | Module, provider device, command list and translated object contracts. |
| `RHI/Resources` | Abstract resource and reference ownership, buffer/texture/view/sampler/framebuffer/acceleration structure categories and resource creation. |
| `RHI/Pipelines` | Individual graphics, compute, meshlet, ray tracing and work graph pipelines; fixed function states, resolution and persistent pipeline caches. |
| `RHI/Shaders` | Shader types and parameter structures, compiler invocation, registered shader maps/artifacts, binding layouts/sets, bindless descriptor tables and shader tables. |
| `RHI/Memory` | GPU allocation, heaps, memory requirements/planning, residency and sparse tiling. |
| `RHI/Interop` | Opaque native handles, external device and resource descriptions, and resource imports. |
| `RHI/Scheduling` | Command lists, resource transitions and copies, queues, fences, queries and presentation. |
| `RHI/Config` | Device configuration, feature requirements and capability hierarchy, result types, assertions and logging. |
| `NativeCompute` | The operand contract shared by native provider variants and shader fallbacks. |
| `FileOperations` | Shared path checks, binary/text reads, temporary-file lifetime, atomic replacement and multi-file cache publication. |

Use category paths such as `RHI/Resources/ArdaRHIBuffer.h`,
`RHI/Shaders/ArdaRHIBindingLayout.h`, and `RHI/Scheduling/ArdaRHICommandList.h`.
There are no forwarding headers at the root of `RHI` or former category paths.
The abstract resource contract is defined in `RHI/Resources/ArdaRHIResource.h`;
individual resource categories own their descriptions and interfaces.

Register operands through the versioned C-ABI external plugin contract in
`NativeCompute/ArdaNativeComputePluginAbi.h` (`LoadPlugin`, `RegisterPlugin`,
`UnloadPlugin`) or programmatically via `FArdaNativeOperand`. Core Ardashir never
discovers `nvcc`, `hipcc`, or NVRTC at build or runtime: external plugin DLLs/shared
libraries package their own multi-architecture binaries (for example `sm_86`, `sm_89`,
`sm_120`, PTX, HSACO, or NVAPI DXIL), own fastest-kernel selection based on device
architecture and runtime input dimensions (`mSelectKernel`), declare human-readable
names and functionality tags (`FindOperandsByFunctionality`), and may supply
precompiled compute shader fallbacks (`spirv` / `dxil`) executed directly by the
graphics RHI.

`FArdaNativeComputeRegistry` probes providers dynamically per device (invalidating
cached probes on `RegisterProvider` / `UnregisterProvider`), publishes dynamic
`native-compute.*` device features via `IArdaRHIDevice::GetFeatures()`, and prepares
default or custom graphics-to-native and native-to-graphics conversions around
dispatch. When no supported native compute provider can run an operand and no
compatible compute/graphics shader fallback exists, `ArdaDependencyGraph::Compile()`
rejects the graph strictly at compile time (including on cached revision hits after
`UnloadPlugin`). See the
[Native Compute & External Plugins walkthrough](../../../Docs/stories/04-native-compute-and-unreal.html#native-compute-routes)
for plugin ABI layout, multi-arch selection, and kernel library deployment.

The [CUDA public headers](../ArdaBackendImpls/Cuda/Public) define the optional CUDA
provider extension SPI (`QueryExtension(ArdaCudaDeviceExtensionId)`) and typed kernel
execution APIs. The [NVAPI](../ArdaBackendImpls/NVAPI/Public) provider registers its
D3D12 compute PSO hook through the generic `IArdaComputePipelineExtensionHandler` SPI
(`RHI/Pipelines/ArdaRHIComputePipeline.h`) so `ArdaBackendD3D12` has zero compile-time
dependency on NVAPI. Custom shader compilers plug in via `IArdaShaderCompiler`
(`RHI/Shaders/ArdaShaderCompiler.h`), and platform windows bridge to all backends
through `IArdaWindowSurface::GetNativeWindowDesc()` (`FArdaNativeWindowDesc`).

Public headers must compile independently, without private implementation or
native provider include directories, and stay safe under `bUseRTTI = false` (resources
expose non-RTTI `AsBuffer()` / `AsTexture()` discriminators). Add dependencies to the
header that uses them rather than relying on `ArdaBackend.h` to supply transitive
declarations.

Use EASTL for backend containers, strings, ownership and utility types where it
provides the required operation. Keep standard filesystem, stream and operating
system synchronization facilities at those integration boundaries.

`ArdaBackendPublicHeaders` checks every public C++ header in isolation.
`ArdaBackendPrivateHeaders` independently checks internal headers with their
declared module dependencies.
`ArdaBackendTests`, `ArdaRHITests`, `ArdaNativeComputeTests`, and `ArdaGraphTests`
exercise backend behavior, external plugin DLL loading/unloading, multi-arch kernel
selection, shader fallbacks, and downstream graph integration.
