# NRI (Nox Rendering Interface) & Vulkan 1.4 Backend

Noxiouse enforces a strict **Zero Graphics API Leak** rule: all Vulkan headers (`vulkan/vulkan_raii.hpp`, `vk_mem_alloc.h`), **NVIDIA Streamline** (DLSS / DLSS-RR), and **NVIDIA NRD** (Real-Time Denoisers) are completely encapsulated inside `NoxCore/src/NRI/Vulkan/`. All engine and editor code interacts purely with the clean, modern C++20 `NRI` interfaces in `NoxCore/src/NRI/`.

---

## 1. Core Architectural Pillars of the Vulkan 1.4 Backend

### A. 100% Bindless via `VK_EXT_descriptor_heap`
Traditional Vulkan engines manage complex pools of `VkDescriptorSetLayout` and `VkDescriptorSet` objects. Noxiouse eliminates descriptor sets entirely:
- **Resource & Sampler Heaps ([`DescriptorHeapVK.cpp`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Vulkan/DescriptorHeapVK.cpp))**: Allocates two persistently mapped GPU buffers with `VK_BUFFER_USAGE_2_DESCRIPTOR_HEAP_BIT_EXT`:
  1. **Resource Heap**:
     - **Image Partition (`[0 .. m_bufferHeapOffset)`)**: Starts at byte offset `0` so any `uint32_t` texture slot maps directly to `slot * imageDescriptorSize` (up to `65,536` textures/mips).
     - **Buffer / TLAS Partition**: Holds raw buffer and `VkAccelerationStructureKHR` descriptors.
     - **Hardware Reserved Range**: Reserved at the tail of the buffer for the GPU driver.
  2. **Sampler Heap**: Pre-populated at startup with 7 standard samplers at fixed indices `0..6` (`LinearRepeat`, `LinearClamp`, `NearestClamp`, `Aniso4xClamp`, `Aniso16xRepeat`, `NearestRepeat`, and `ShadowGreaterOrEqual` for Reverse-Z shadow comparison).
- **Push Data (`vkCmdPushDataEXT`)**: Per-draw and per-dispatch constants (up to 256 bytes, containing 64-bit `BufferDeviceAddress` pointers and bindless texture indices) are pushed directly via `CommandBuffer::pushData()` without needing a `VkPipelineLayout`.

### B. Unified Image Layouts (`VK_KHR_unified_image_layouts`)
- Every `TextureVK` image is transitioned from `VK_IMAGE_LAYOUT_UNDEFINED` to `VK_IMAGE_LAYOUT_GENERAL` once when created (or on the async transfer command buffer during initial upload) and **never changes layout again**.
- Pipeline barriers emitted by the Render Graph (`CommandBufferVK::resourceBarriers`) always specify `oldLayout = VK_IMAGE_LAYOUT_GENERAL` and `newLayout = VK_IMAGE_LAYOUT_GENERAL`, synchronizing purely on `VkPipelineStageFlags2` and `VkAccessFlags2`.

### C. Shader Objects (`VK_EXT_shader_object`) & Two-Level Caching
- **Runtime Slang Compiler ([`SlangCompiler.cpp`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Extensions/ShaderCompiler/SlangCompiler.cpp))**: Compiles `.slang` files to `spirv_1_6` with capabilities `spvDescriptorHeapEXT`, `spvShaderClockKHR`, `SPV_EXT_mesh_shader`, `SPV_KHR_ray_tracing`, `SPV_KHR_ray_query`, and `SPV_KHR_compute_shader_derivatives`.
- **Two-Level Disk Cache ([`PipelineVK.cpp`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Vulkan/PipelineVK.cpp))**:
  1. **`.spv` Cache (`cache/shaders/*.spv`)**: Keyed by a 64-bit FNV-1a hash of the shader source, transitive `#include`/`import` tree, entry point, stage, and preprocessor defines.
  2. **`.bin` Driver Binary Cache (`cache/shaders/*_<pipelineCacheUUID>.bin`)**: Saves the compiled `VkShaderEXT` driver binary (`NXSB` header) so subsequent launches skip both Slang and driver compilation.
- **Hot-Reload Crash Protection**: `PipelineVK` caches the last known good binary per stage (`s_lastWorkingBinaries`). If you make a syntax error while live-editing a `.slang` shader, the engine logs the Slang diagnostic and stays running on the previous working shader!

### D. Multi-Queue Execution & 64 KB Sparse Buffer Streaming
- **3 Hardware Queue Families ([`DeviceVK.cpp`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Vulkan/DeviceVK.cpp))**:
  - `Graphics` Queue (Graphics + Compute + Present)
  - `Transfer` Queue (Dedicated DMA engine for lock-free background asset/mip/page uploads)
  - `Compute` Queue (Dedicated Async Compute queue synchronized via `TimelineSemaphoreVK` and `vkQueueSubmit2`)
- **Sparse Residency Buffers ([`BufferVK.cpp`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Vulkan/BufferVK.cpp))**:
  - When supported by the GPU, `GeometryStreamer`'s cluster page pool is created as a single virtual `VK_BUFFER_CREATE_SPARSE_BINDING_BIT | VK_BUFFER_CREATE_SPARSE_RESIDENCY_BIT` address space without upfront physical VRAM, binding and unbinding 64 KB VMA physical memory pages on demand via `vkQueueBindSparse`.

### E. Integrated NVIDIA Streamline (DLSS / DLSS-RR) & 11 NRD Denoiser Instances
- **NVIDIA Streamline (`DeviceVK::initStreamline`, `evaluateDLSS`)**:
  - Uses manual Vulkan hooking (`slSetVulkanInfo`) to evaluate **DLSS Super Resolution / DLAA** (`ePresetK`/`M`/`L`) and **DLSS Ray Reconstruction** (`ePresetE`) with full Reverse-Z depth, motion vectors, diffuse/specular albedos, normal+roughness, specular hit distance / virtual-image specular motion vectors, and `colorBeforeTransparency`.
  - Automatically binds a dummy empty descriptor set right before `slEvaluateFeature` so NGX's internal compute shaders coexist peacefully with `VK_EXT_descriptor_heap`.
- **NVIDIA NRD (`DeviceVK::initNRD`, `evaluateNRD*`)**:
  - Maintains **11 independent NRD denoiser identifiers** so every ray-traced feature has isolated temporal history:
    - `0`: `SIGMA_SHADOW` (Ray-traced directional soft shadows)
    - `1–2`: `REBLUR_SPECULAR` & `RELAX_SPECULAR` (RT Reflections)
    - `3–4`: `REBLUR_DIFFUSE` & `RELAX_DIFFUSE` (ReSTIR GI)
    - `5–6`: `REBLUR_DIFFUSE_SPECULAR` & `RELAX_DIFFUSE_SPECULAR` (ReSTIR DI)
    - `7–8`: `REBLUR_DIFFUSE` & `RELAX_DIFFUSE` (ReSTIR PT)
    - `9–10`: `REBLUR_DIFFUSE_SPECULAR` & `RELAX_DIFFUSE_SPECULAR` (Hardware Path Tracer)

---

## 2. File-by-File Reference: `NoxCore/src/NRI/`

| File | Plain-English Summary & Key Types |
| :--- | :--- |
| [`NRI.h`](https://github.com/VanKalanchoe/NoxRHI/blob/main/include/NRI/NRI.h) | Umbrella header that includes every public NRI header so engine code only needs `#include "NRI/NRI.h"`. |
| [`NRITypes.h`](https://github.com/VanKalanchoe/NoxRHI/blob/main/include/NRI/NRITypes.h) | Defines all API-agnostic graphics enums and structs: `BackendType`, `QueueType` (`Graphics`, `Transfer`, `Compute`), `TimelinePoint`, `ImageFormat` (including BC1/3/4/5/7 & depth formats), `TextureUsage`, `BufferUsage`, `PipelineStageFlags`, `AccessFlags`, `TextureBarrierDesc`, `BufferBarrierDesc`, `RenderingInfo`, `DLSSMode`, `DLSSPreset`, `DLSSInputs`, `NRDCommonSettings`, and `NRDSignalInput`. |
| [`Device.h`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Device.h) | Pure abstract factory and GPU manager interface (`NRI::Device`). Declares resource creation (`createBuffer`, `createTexture2D`, `createGraphicsPipeline`, `createComputePipeline`, `createRayTracingPipeline`, `createAccelerationStructure`, etc.), multi-queue submission, Sparse Buffer page binding (`updateSparseBuffer`), Streamline DLSS evaluation, and NRD denoiser dispatch. |
| [`Device.cpp`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Device.cpp) | Implements `NRI::Device::create()`, instantiating `DeviceVK` when `BackendType::Vulkan` is requested. |
| [`CommandAllocator.h`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/CommandAllocator.h) | Abstract command pool (`NRI::CommandAllocator`) supporting bulk pool reset (`CommandBufferReset::WithAllocator`) for worker threads or individual command buffer reset. |
| [`CommandBuffer.h`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/CommandBuffer.h) | Abstract command recording interface (`NRI::CommandBuffer`): dynamic rendering (`beginRendering`/`endRendering`), dynamic states, `bindPipeline`, `bindDescriptorHeaps`, `pushData` (with templated `pushConstants<T>`), classic draws, mesh shader dispatches (`drawMeshTasksEXT`, `drawMeshTasksIndirectEXT`, `drawMeshTasksIndirectCountEXT`), compute dispatches, hardware ray tracing (`traceRaysKHR`, `buildAccelerationStructuresKHR`), transfers, and `resourceBarriers`. |
| [`TimelineSemaphore.h`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/TimelineSemaphore.h) | Abstract monotonically increasing GPU/CPU timeline counter (`getValue()`, `wait(uint64_t)`). |
| [`Buffer.h`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Buffer.h) | Abstract GPU buffer (`NRI::Buffer`) supporting persistent CPU mapping (`map`/`unmap`/`uploadData`), 64-bit `getDeviceAddress()`, cross-queue sharing, and 64 KB sparse page ranges (`SparseBufferRange`). |
| [`Texture.h`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Texture.h) | Abstract 2D/Cube/Array texture (`NRI::Texture2D`) supporting mip generation, partial tile uploads (`TextureUploadRegion` for virtual texturing), GPU-to-CPU readback, blits. |
| [`Sampler.h`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Sampler.h) | Defines `SamplerDesc` (`Filter`, `AddressMode`, `MipmapMode`, `maxAnisotropy`, `CompareOp`) for registering custom samplers in the sampler heap. |
| [`DescriptorHeap.h`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/DescriptorHeap.h) | Abstract bindless descriptor heap (`NRI::DescriptorHeap`) with `DefaultSamplerSlot` constants (`LinearRepeat = 0` .. `ShadowLinear = 6`) and registration methods for textures, storage mips, buffers, TLASes, and samplers. |
| [`Pipeline.h`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Pipeline.h) | Defines `ShaderStageDesc`, `GraphicsPipelineDesc` (supporting both vertex and task+mesh pipelines), `ComputePipelineDesc`, and `RayTracingPipelineDesc`, plus `NRI::Pipeline`. |
| [`AccelerationStructure.h`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/AccelerationStructure.h) | Defines BLAS/TLAS geometry descriptors (`AccelerationStructureTriangles`, `AccelerationStructureInstances`, `AccelerationStructureBuildDesc`) and `NRI::AccelerationStructure`. |
| [`ShaderBindingTable.h`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/ShaderBindingTable.h) | Helper struct `ShaderBindingTableRegions` computing aligned GPU device address regions for RayGen, Miss, Hit, and Callable shader groups. |
| [`Swapchain.h`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Swapchain.h) | Abstract window swapchain (`acquireNextImage`, `present`, `recreate`, `setVSync`, `MAX_FRAMES_IN_FLIGHT = 2`). |
| [`QueryPool.h`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/QueryPool.h) | Abstract GPU query pool used for non-blocking readback of `AccelerationStructureCompactedSize`. |
| [`GpuProfiler.h`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/GpuProfiler.h) | Lock-free multi-threaded GPU timestamp and mesh/fragment pipeline statistics profiler interface (`allocateQueryPair`, `writeTimestamp`, `beginStatistics`/`endStatistics`, `calibrate`). |
| [`ShaderCompiler.h`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Extensions/ShaderCompiler/ShaderCompiler.h) | Abstract interface for compiling shader source files into SPIR-V bytecode. |
| [`SlangCompiler.h`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Extensions/ShaderCompiler/SlangCompiler.h) | Declares `SlangCompiler : public ShaderCompiler`, including lazy session creation (for `/DELAYLOAD:slang.dll`) and transitive dependency hashing (`sourceHash`). |
| [`SlangCompiler.cpp`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Extensions/ShaderCompiler/SlangCompiler.cpp) | Implements Slang-to-SPIR-V 1.6 compilation, recursive `#include` and `import` file timestamp/content hashing for instant `.spv` cache invalidation, and detailed line-numbered compiler error reporting. |

---

## 3. File-by-File Reference: `NoxCore/src/NRI/Vulkan/`

| File | Plain-English Summary & Technical Highlights |
| :--- | :--- |
| [`VulkanCommon.h`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Vulkan/VulkanCommon.h) | Configures `VULKAN_HPP_DISPATCH_LOADER_DYNAMIC` and includes `vulkan/vulkan_raii.hpp`. Strictly isolated to the `NRI/Vulkan/` directory. |
| [`DeviceVK.h`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Vulkan/DeviceVK.h) & [`DeviceVK.cpp`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Vulkan/DeviceVK.cpp) | Core Vulkan 1.4 backend implementation: initializes Streamline (`slInit` with DLSS-SR and DLSS-RR), enables Vulkan 1.4 + `descriptor_heap` + `unified_image_layouts` + `shader_object` + `mesh_shader` + ray tracing, manages Graphics/Transfer/Compute queues (`submit2`), executes `vkQueueBindSparse` page updates, and manages all 11 NRD denoiser instances. |
| [`MemoryAllocatorVK.h`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Vulkan/MemoryAllocatorVK.h) & [`MemoryAllocatorVK.cpp`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Vulkan/MemoryAllocatorVK.cpp) | Integrates Vulkan Memory Allocator (`vk_mem_alloc_raii.hpp`) with `VK_KHR_maintenance5` (`BufferUsageFlags2`), `VK_EXT_memory_budget` VRAM tracking, 64 KB sparse page allocation (`allocateSparsePage`), and allocation ID leak debugging (`setLeakID`). |
| [`BufferVK.h`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Vulkan/BufferVK.h) & [`BufferVK.cpp`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Vulkan/BufferVK.cpp) | Implements `NRI::Buffer` with persistent host mapping, 64-bit `vkGetBufferDeviceAddress`, and `prepareSparseBinds` for committing/releasing 64 KB physical pages on sparse residency buffers. |
| [`TextureVK.h`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Vulkan/TextureVK.h) & [`TextureVK.cpp`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Vulkan/TextureVK.cpp) | Implements `NRI::Texture2D` in permanent `VK_IMAGE_LAYOUT_GENERAL`, supporting async transfer-queue uploads, virtual texture tile region uploads, cubemap/array mip uploads, mipmap generation, readbacks. |
| [`DescriptorHeapVK.h`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Vulkan/DescriptorHeapVK.h) & [`DescriptorHeapVK.cpp`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Vulkan/DescriptorHeapVK.cpp) | Implements `VK_EXT_descriptor_heap` via `writeResourceDescriptorsEXT` and `writeSamplerDescriptorsEXT`, with free-list slot recycling (`m_freeImageSlots`) and automatic cube-to-2DArray view wrapping for storage mips. |
| [`CommandAllocatorVK.h`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Vulkan/CommandAllocatorVK.h) & [`CommandAllocatorVK.cpp`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Vulkan/CommandAllocatorVK.cpp) | Wraps `vk::raii::CommandPool` for Graphics, Transfer, or Compute queues. |
| [`CommandBufferVK.h`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Vulkan/CommandBufferVK.h) & [`CommandBufferVK.cpp`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Vulkan/CommandBufferVK.cpp) | Implements all GPU command recording: dynamic rendering (`beginRendering`), `bindShadersEXT` / `bindPipeline`, `bindResourceHeapEXT` / `bindSamplerHeapEXT`, `pushDataInfoEXT`, mesh shader draws, BLAS/TLAS builds & compaction, `traceRaysKHR`, and `pipelineBarrier2`. |
| [`PipelineVK.h`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Vulkan/PipelineVK.h) & [`PipelineVK.cpp`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Vulkan/PipelineVK.cpp) | Compiles Graphics, Compute, and Ray Tracing pipelines using `VK_EXT_shader_object` (`createShadersEXT`) or `eDescriptorHeapEXT` `vk::Pipeline`s, backed by the two-level `.spv` + `.bin` disk cache and hot-reload fallback. |
| [`AccelerationStructureVK.h`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Vulkan/AccelerationStructureVK.h) & [`AccelerationStructureVK.cpp`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Vulkan/AccelerationStructureVK.cpp) | Wraps `vk::raii::AccelerationStructureKHR` (BLAS/TLAS) and exposes its 64-bit GPU device address. |
| [`QueryPoolVK.h`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Vulkan/QueryPoolVK.h) & [`QueryPoolVK.cpp`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Vulkan/QueryPoolVK.cpp) | Wraps `vk::raii::QueryPool` for non-blocking 64-bit availability readback of compacted BLAS sizes. |
| [`GpuProfilerVK.h`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Vulkan/GpuProfilerVK.h) & [`GpuProfilerVK.cpp`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Vulkan/GpuProfilerVK.cpp) | Triple-buffered GPU timestamp and task/mesh/fragment invocation query pools with `VK_EXT_calibrated_timestamps` CPU/GPU clock alignment and atomic query allocation for parallel worker threads. |
| [`TimelineSemaphoreVK.h`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Vulkan/TimelineSemaphoreVK.h) & [`TimelineSemaphoreVK.cpp`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Vulkan/TimelineSemaphoreVK.cpp) | Wraps `vk::raii::Semaphore` configured with `vk::SemaphoreType::eTimeline`. |
| [`SwapchainVK.h`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Vulkan/SwapchainVK.h) & [`SwapchainVK.cpp`](https://github.com/VanKalanchoe/NoxRHI/blob/main/src/Core/Vulkan/SwapchainVK.cpp) | Manages `vk::raii::SwapchainKHR`, `eImmediate`/`eMailbox`/`eFifo` present modes, per-frame fences/semaphores, and Streamline `slPresent` routing. |
