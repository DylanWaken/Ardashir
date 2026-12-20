# Ardashir

*ARithmetic and DAta-driven SHading and Inferencing Runtime*

A modular C++17 runtime for cross-API graphics (**Direct3D 12** & **Vulkan 1.4**), **dynamically loaded native GPU compute**, **dependency-graph scheduling**, and **CPU tracing**.

- **Docs:** [Live Site](https://dylanwaken.github.io/Ardashir/) · [Local Docs](Docs/index.html) · [ArdaInfra Quickstart](Docs/ArdaInfra/index.html) · [Native Compute](Docs/ArdaNativeCompute/index.html) · [ArdaRDG](Docs/ArdaRDG/index.html)

## Modules

| Module | Path | Role |
| --- | --- | --- |
| **ArdaBackend** | [`Source/ArdaInfra/ArdaBackend`](Source/ArdaInfra/ArdaBackend) | Unified cross-API RHI (devices, resources, shaders, pipelines, commands, presentation) and dynamic **Graphics Runtime Extension** registry (`FArdaGraphicsRuntimeRegistry`). |
| **ArdaBackendImpls** | [`Source/ArdaInfra/ArdaBackendImpls`](Source/ArdaInfra/ArdaBackendImpls) | Dynamically loaded **Vulkan 1.4** (`ArdaVulkanRuntimeExtension`) and **Direct3D 12** (`ArdaD3D12RuntimeExtension`) Graphics Runtime Extensions plus pure-RHI CUDA host interop. |
| **ArdaNativeCompute** | [`Source/ArdaInfra/ArdaNativeCompute`](Source/ArdaInfra/ArdaNativeCompute) | Modular native compute with dynamically loaded **Runtime Extensions** (CUDA, CiG, NVAPI) and **Kernel Extensions**, unified by single-source-of-truth operands (`FArdaComputeOperand`) and optional SPIR-V/DXIL shader fallbacks. |
| **ArdaDependencyGraph** | [`Source/ArdaInfra/ArdaDependencyGraph`](Source/ArdaInfra/ArdaDependencyGraph) | Persistent GPU dependency graphs compiled by **ArdaInductor** (hazards, barriers, batching, async queues, VRAM aliasing, self-contained v4 `.ardagpu` model packages). |
| **ArdaGraph** & **ArdaMath** | [`Source/ArdaInfra`](Source/ArdaInfra) | Generic directed graph containers and Eigen-based CPU graphics math. |
| **ArdaTrace** | [`Source/ArdaTrace`](Source/ArdaTrace) | Low-overhead CPU scopes/counters exported as Unreal Insights `.utrace` captures. |
| **ArdashirUnreal** | [`Integrations/Unreal/ArdashirUnreal`](Integrations/Unreal/ArdashirUnreal/README.md) | Unreal Engine RHI adapter running Ardashir graphs on the engine's existing GPU device. |

## Quick Build & Test

**Requirements:** CMake 3.24+, C++17 compiler (MSVC / GCC / Clang), Python 3.8+, and Git submodules. Pinned GLFW, DXC, Vulkan-Headers, and D3D12 Agility SDK are fetched automatically.

```sh
git submodule update --init --recursive
```

**Windows (Visual Studio / Ninja):**
```powershell
cmake -S . -B build
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

**Linux (Vulkan + Ninja):**
```sh
cmake -S . -B build-linux -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-linux --parallel
ctest --test-dir build-linux --output-on-failure
```

**Common CMake options:**
- `-DARDASHIR_ENABLE_CUDA=ON` — enable CUDA host interop and dynamic CUDA / CiG Runtime Extension (optional `-DARDASHIR_CUDA_INCLUDE_DIR=...`; no `nvcc` required for the core build).
- `-DARDASHIR_BACKEND_D3D12=OFF` / `-DARDASHIR_BACKEND_VULKAN=OFF` — toggle building the dynamic D3D12 / Vulkan Graphics Runtime Extensions (`GraphicsExtensions/Runtimes/`).
- `-DARDASHIR_ENABLE_GPU_VALIDATION=OFF` — build tests/examples without validation layers (optional SDK helper: `python SetupGraphicsSDK.py`).
- `-DARDASHIR_BUILD_TESTS=OFF` — skip GoogleTest targets.

## Unified Runtime Extensions (Graphics & Native Compute)

Graphics runtimes (`native-vulkan`, `native-d3d12`, `unreal-rhi`) and native compute runtimes (`cuda`, `cuda-in-graphics`, `nvapi`, plus Kernel Extensions) share one unified dynamic extension registry pattern—auto-discovered from `<exe_dir>/{GraphicsExtensions,ComputeExtensions}/Runtimes` or loaded explicitly:

```cpp
// Graphics Runtime Extensions (Vulkan / D3D12 auto-discovered from GraphicsExtensions/Runtimes/):
auto& Graphics = arda::GetArdaGraphicsRuntimeRegistry();
Graphics.LoadRuntimeExtension("GraphicsExtensions/Runtimes/ArdaVulkanRuntimeExtension.dll");
arda::ConfigureBackend(arda::ArdaGraphicsRuntimeVulkanId);
arda::InitializeBackend();

// Compute Runtime & Kernel Extensions (CUDA / CiG / NVAPI auto-discovered from ComputeExtensions/Runtimes/):
auto& Compute = arda::GetArdaNativeCompute();
Compute.LoadRuntime("ComputeExtensions/Runtimes/ArdaCudaRuntimeExtension.dll");
Compute.LoadKernel("MyKernels.dll");
Compute.RegisterOperandFromKernel("my.fill.v1"); // Single source of truth: runtime + kernel + ABI

auto Invocation = arda::FArdaComputeInvocation::Create()
    .BindBuffer(OutputBuffer)
    .SetParameters(Params)
    .SetGrid(NumBlocks).SetBlock(256);

Compute.Record("my.fill.v1", *CommandList, Invocation);
```

See [Graphics Runtime Extensions](Docs/ArdaBackend/backend-modules.html), [ArdaNativeCompute Guide](Docs/ArdaNativeCompute/index.html), and [Runtime & Kernel Extensions](Docs/ArdaNativeCompute/providers.html) for authoring custom extensions.

## Examples & Profiling

Examples live in [`Source/ArdaTests`](Source/ArdaTests) with one-command Windows launchers in [`Scripts/Examples`](Scripts/Examples):

- **RHITest** — minimal D3D12 / Vulkan triangle (`RHITest --backend d3d12|vulkan --frames 1 --hidden`).
- **ARDGExample** — dual-backend render-graph terrain (`python Scripts/Examples/RunARDGExample.py`).
- **CornellBox** — hardware ray-traced path tracer (`python Scripts/Examples/RunCornellBox.py`).
- **PixelSort** — dynamic CUDA Kernel Extension + HLSL fallback graph example (`python Scripts/Examples/RunPixelSort.py`).
- **CiGOperand** — minimal dynamic CUDA-in-Graphics direct + graph sample (`Source/ArdaTests/Examples/CiGOperand`).

For CPU profiling, bracket code with `arda::StartTraceCapture("frame.utrace")` / `ARDA_NAMED_SCOPE_TIMER("Pass")` / `arda::StopTraceCapture()` and open `frame.utrace` directly in **Unreal Insights**.

## Conventions

All public types live in namespace `arda` and follow `FArda` / `IArda` / `EArda` / `TArda` naming ([Coding Conventions](Conventions/ArdaCodingConventions.md)). Format and verify source style with:

```sh
python Scripts/FormatCode.py --check
python Scripts/CheckTypeNames.py
```
