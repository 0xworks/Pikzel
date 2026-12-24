# Renderer Foundation

This document describes the first layer of the renderer: getting a GPU device, presenting frames to a window, and the resource types needed to draw textured 3D geometry. `HelloTriangle` is the smallest program using it; `TexturedCubes` uses all of it.

## Pieces

| Type | Header | Responsibility |
|---|---|---|
| `Window` | `Platform/Window.h` | A GLFW window with no graphics context. Hands out native OS handles. |
| `GraphicsDevice`, `GraphicsApi` | `Renderer/GraphicsDevice.h` | The NRI device for the chosen graphics API, its interface tables, the graphics queue and the descriptor pool. Runs one-off command lists. No window needed. |
| `SwapChain`, `Frame` | `Renderer/SwapChain.h` | Back buffers, an optional depth buffer, frames in flight, CPU/GPU synchronisation, resize handling. |
| `CommandList`, `RenderTarget`, `RenderPassSettings`, `TextureState`, `BufferState` | `Renderer/CommandList.h` | Recording rendering passes, binding pipelines, buffers, descriptor sets, root descriptors and push constants, draws, compute dispatches and texture and buffer barriers. |
| `Buffer`, `BufferSettings` | `Renderer/Buffer.h` | A GPU buffer and its memory: device-local and filled once, or host-writable and rewritten each frame. |
| `Texture`, `TextureSettings` | `Renderer/Texture.h` | A 2D texture, texture array or cube map with optional mip levels, its memory and its views: sampled by shaders, rendered into, used as a depth buffer, or written by compute shaders. |
| `Sampler` | `Renderer/Sampler.h` | Filtering, addressing and comparison state for reading textures. |
| `Pipeline`, `GraphicsPipelineSettings`, `ComputePipelineSettings`, `RootDescriptor` | `Renderer/Pipeline.h` | A graphics or compute pipeline and its pipeline layout (descriptor sets, root descriptors and push constants). |
| `DescriptorSet` | `Renderer/DescriptorSet.h` | A group of resource bindings matching one of a pipeline's descriptor set layouts. |
| `DescriptorSetRecycler` | `Renderer/DescriptorSetRecycler.h` | Keeps the sets of destroyed `DescriptorSet`s, owned by `GraphicsDevice`, for reuse with the same pipeline layout. |
| `Shader` | `Renderer/Shader.h` | Loads one entry point compiled at build time (SPIR-V or DXIL, for the device's API). |
| `Float4x4`, `Float3x4`, `ToFloat4x4`, `ToFloat3x4` | `Renderer/ShaderTypes.h` | Fixed-layout types that mirror shader data, converted explicitly from RTM. |
| `CreateLookAtMatrix`, `CreatePerspectiveMatrix`, `CreateOrthographicMatrix`, `CreateCubeFaceViewMatrix` | `Renderer/Camera.h` | View and projection matrices in the engine's coordinate conventions. |
| `Frustum`, `IsSphereInFrustum` | `Renderer/Frustum.h` | The planes around what a view sees, and whether a bounding sphere can appear in it, for culling draws. |
| `ComputeCascadeSplits`, `FitShadowCascade` | `Renderer/ShadowCascades.h` | Cascaded shadow map fitting for a directional light: where each cascade begins and ends, and the light's view-projection for each. |
| `Format` | `Renderer/Format.h` | The texture, depth and vertex formats the engine uses. |
| `CompareOp` | `Renderer/CompareOp.h` | Comparisons for the depth test and for comparison samplers. |
| `Color` | `Renderer/Color.h` | A linear RGBA color, with conversions from sRGB values and hex codes. |
| `NriInterface`, `CheckNri`, conversions | `Renderer/Nri.h` | **Internal.** NRI includes, interface tables, error handling, enum conversions. |

On top of these sits the [scene renderer](SceneRenderer.md), which draws a `Scene` with physically based shading and shadows:

| Type | Header | Responsibility |
|---|---|---|
| `SceneRenderer`, `SceneView` | `Renderer/SceneRenderer.h` | Owns uploaded meshes and materials, and draws a scene's meshes and lights each frame from a camera. |
| `GpuMesh`, `GpuMaterial` | `Renderer/GpuAssets.h` | **Internal.** The GPU side of mesh, material and texture assets. |
| `GpuLight`, `ToGpuLight` | `Renderer/GpuLight.h` | A light as the shader reads it. |
| `ComputeExposure`, `ComputeMeteredEv100` | `Renderer/Exposure.h` | Camera exposure from an EV100. |
| `EnvironmentMaps` | `Renderer/EnvironmentMaps.h` | Prepares an environment for image-based lighting. |

Dependencies point one way: the renderer knows about `Window` (to build a swap chain), but `Window` knows nothing about the renderer or NRI. It exposes a `NativeWindowHandle` (a variant of Win32, X11 and Wayland handles), and `SwapChain` converts that into NRI's window description.

`GraphicsDevice` does not need a window, so off-screen GPU work (for example in tools) does not require one. A program that does no rendering at all simply never creates a `GraphicsDevice`.

## NRI is an implementation detail

Code that uses the renderer (examples, games, and later the editor) never sees NRI. The renderer's public headers use engine types (`Format`, `BufferUsage`, `GraphicsPipelineSettings`, `CommandList`) and only *forward-declare* the NRI types they hold pointers to. NRI's own headers are included only by the renderer's `.cpp` files, through `Renderer/Nri.h`. CMake links NRI to Pikzel `PRIVATE`, so programs do not even get NRI's include paths. `GraphicsDevice` holds its NRI interface tables through a `std::unique_ptr` for the same reason: a by-value member would need the full definition in the header.

This boundary has costs and benefits:

- **Benefit:** the public API describes only what the engine supports, in the engine's naming conventions. For example, `Format` lists a handful of formats, not NRI's hundred-plus.
- **Benefit:** renderer users are insulated from NRI version changes, which have historically been frequent.
- **Cost:** each NRI concept the engine exposes needs an engine type and a conversion function (see `ToNri`/`FromNri`). These are deliberately small and only grow when a feature needs them.

Renderer classes still have a few accessors that return NRI objects (`GraphicsDevice::GetNri()`, `Buffer::GetNriBuffer()`, ...), marked "Renderer internal". Other renderer classes need them to work together. They are harmless to everyone else, because without NRI's headers nothing can be done with the forward-declared types.

The engine classes also take on what NRI leaves to the caller:

- **Lifetime.** Every class that owns NRI objects destroys them in its destructor. `Buffer`, `Texture`, `Sampler` and `Pipeline` are move-only. `GraphicsDevice` and `SwapChain` cannot be moved, because other objects refer to them.
- **Memory.** `Buffer` and `Texture` create the resource, allocate and bind memory, create the views they need, upload any initial data, and free everything.
- **Synchronisation.** `SwapChain` handles frames in flight, semaphores, fences and back buffer layout transitions.
- **Errors.** `CheckNri` turns a failed `nri::Result` into a `std::runtime_error` naming the operation, or a `DeviceLostError` (a kind of it) if the device was lost, for code that can carry on after other failures. NRI's diagnostic messages, including validation errors, go to the engine log.

`CommandList` is a lightweight, non-owning view of a command buffer owned by `SwapChain`. `BeginRendering()` also sets the viewport and scissor to cover the whole color target, since nearly every pass wants that. `BindVertexBuffer()` takes the vertex stride from the bound pipeline, so the stride is stated once, in `GraphicsPipelineSettings`.

## Color spaces

The renderer works with **linear** color values everywhere: in `Color`, in vertex data, in shaders, and in clear colors. Displays expect **sRGB-encoded** values. The conversion happens in hardware, at the very end.

### Why it matters

sRGB encoding is roughly a power curve (gamma ~2.2) that spends more of the available values on dark tones, where human vision is most sensitive. The value 0.5 in sRGB emits only about 21% as much light as 1.0. Arithmetic on encoded values is therefore physically wrong. Interpolating halfway between sRGB red `(1, 0, 0)` and green `(0, 1, 0)` gives `(0.5, 0.5, 0)`, a dim olive. Doing the same in linear space and then encoding gives roughly `(0.74, 0.74, 0)`, the bright yellow you see when red and green light mix. The same error affects lighting, alpha blending, texture filtering and mipmapping.

### How the engine does it

- **Input.** `Color` always holds linear values. Colors from pickers, image editors and hex codes are sRGB, so they are converted on the way in: `Color::FromSrgbHex(0xFF8000)`, `Color::FromSrgb8(255, 128, 0)` or `Color::FromSrgb(1.0f, 0.5f, 0.0f)`. These use the exact piecewise sRGB transfer function, not a gamma-2.2 approximation. Alpha is never encoded. Writing `Color{r, g, b, a}` directly means the values are already linear.
- **Range.** sRGB components and alpha are only defined on [0, 1]. Out-of-range input (including NaN) is a programmer error: it asserts in debug builds and is clamped in release builds. Linear values in a directly constructed `Color` are not checked, because HDR values above 1.0 are legitimate.
- **Output.** `SwapChain` renders through an sRGB view (`RGBA8_SRGB`) of its back buffers. The GPU encodes each linear value as it writes it, after blending, so blending also happens in linear space. `SwapChain::GetFormat()` returns this sRGB format, so pipelines are created to match.
- **Shaders** therefore never encode or decode colors themselves.

NRI creates 8-bit swap chains with a UNORM format and renders through sRGB views of them. On Vulkan this needs `VK_KHR_swapchain_mutable_format`, which all desktop drivers support; the engine does not handle its absence. D3D12 permits it natively: flip-model swap chains cannot have an sRGB format, but an sRGB render target view of their UNORM back buffers is allowed.

### Checking it: the SrgbTest example

`examples/SrgbTest` draws a test pattern that looks visibly wrong if colors are blended or interpolated in sRGB space. It is based on the pattern from John Novak's article "What every coder should know about gamma", which Pikzel-original also used.

- **Grey ramp.** 21 squares in equal sRGB steps from black to white. This should look like an even ramp, with mid-grey (128) in the middle.
- **Blending.** A 50% transparent red bar crosses an opaque green bar. With linear blending its brightness is even along its length. Blending sRGB values would make it darker where it crosses the green bar.

Measured on screen, the transparent bar is (255, 188, 188) over white and (187, 188, 0) over green, on both Vulkan and D3D12. Linear 0.5 encodes to sRGB 188, which confirms the blend happens in linear space. Blending in sRGB space would have produced 128.

Textures follow the same rule: color textures (albedo, UI) use `*Srgb` formats so that sampling returns linear values, and data textures (normals, roughness) use `*Unorm`. Texel data for an sRGB texture is stored as sRGB-encoded bytes, exactly as an image editor produces them, with no conversion on the CPU: `TexturedCubes` builds its checkerboard from sRGB hex codes this way. Because the GPU decodes before it filters, bilinear filtering also happens in linear space.

## Coordinate conventions

The renderer's 3D conventions are chosen to match glTF, the engine's main asset format, so imported meshes and scenes need no conversion:

- **Right-handed, +Y up.** A camera looks down its -Z axis, with +X to its right.
- **Counter-clockwise front faces.** A triangle whose vertices appear counter-clockwise on screen faces the viewer. `CullMode::Back` discards the others.
- **Clip space as in D3D.** x and y from -1 to +1 with +y up, depth from 0 to 1. NRI flips Vulkan's viewport, so this holds on both APIs.
- **Reversed-Z depth**, described below.

RTM's own camera helpers (`rtm::view_look_at`, `rtm::proj_perspective_fov`) are left-handed and use traditional depth, so the engine builds its view and projection matrices itself, in `Renderer/Camera.h`. Each is a few lines, and the unit tests in `tests/Renderer/CameraTests.cpp` pin down the conventions: where the eye, target and up direction land in view space, and the depth of points at the near plane and far away.

### Reversed-Z

`CreatePerspectiveMatrix()` maps the near plane to depth **1** and infinitely distant points to depth **0**, the opposite of the traditional mapping.

Perspective projection makes stored depth proportional to 1/distance, so most of the depth range is spent close to the near plane. Floating-point numbers are also unevenly spread, with far more representable values near 0 than near 1. With traditional depth (near = 0), these two effects pile up at the same end, and distant geometry is left with very little precision, causing z-fighting. Reversing the range makes them roughly cancel out, giving almost uniform precision at every distance with a 32-bit float depth buffer (`Format::D32Float`). Precision is good enough to put the far plane at infinity, which removes a parameter that would otherwise need tuning per scene.

The rest of the renderer only has to agree on two things: depth buffers are cleared to 0 (the far plane), and the depth test passes for *greater* values (`CompareOp::Greater`, the default in `GraphicsPipelineSettings`).

## Matrices and data shared with shaders

CPU math types cannot simply be copied into GPU buffers. RTM's types are laid out for SIMD registers, while shaders read buffers according to their own layout rules. Data shared with shaders is therefore declared with plain C++ structs that mirror the Slang declarations, using types from `Renderer/ShaderTypes.h`, and filled by explicit conversion.

**Matrices.** RTM uses row vectors: a point is transformed as `p * M`, and a matrix stores its four rows (`x_axis`, `y_axis`, `z_axis`, `w_axis`) one after another, with the translation in the last row. Engine shaders use the same convention, so a matrix means the same thing on both sides:

- shaders transform with `mul(vector, matrix)`, and compose matrices left to right in the order they apply (`p * model * viewProjection`);
- shaders are compiled with `-matrix-layout-row-major` (`cmake/Shaders.cmake`), so a `float4x4` in a buffer is read one row at a time;
- `ToFloat4x4()` writes an RTM matrix's rows in that order.

No transposes are needed anywhere. The alternative, column vectors in shaders (`mul(matrix, vector)`), is equally valid but would put a transpose at the CPU/GPU boundary, and the CPU and shader code would then read differently.

3x3 matrices, such as normal matrices, use `Float3x4` and are declared `float3x4` in Slang: each row is padded to 16 bytes, as constant buffers store them, and the struct's size covers the padding after the last row (a Slang `float3x3` would end 4 bytes earlier and let the next member pack into that gap).

**Packing.** Constant buffers and push constants use HLSL's packing rules: members are laid out in order in 16-byte rows, and a member may not straddle a row boundary. A `float3` followed by a `float` share one row; two `float3`s do not. C++ structs that mirror shader data `static_assert` their size and member offsets, so a mismatch is a compile error rather than garbage on screen (see `FrameConstants` in `examples/TexturedCubes/Main.cpp`).

The layouts are still checked by hand on the shader side. Slang's reflection API could verify them against the compiled shaders when a pipeline is created; that is a likely next step once the engine links the Slang library.

## Resource binding

Shaders reach everything except vertex data through the **pipeline layout**, which `GraphicsPipelineSettings` describes. It has two parts.

**Descriptor sets.** A descriptor is a small GPU-readable record saying where a resource is and how to read it: a texture view, a constant buffer view, a sampler. A descriptor set is a block of descriptors bound with one command. Each `DescriptorSetLayout` lists the ranges of registers its set covers, in one register space:

```cpp
.descriptorSets = {
   {.registerSpace = 1, .ranges = {{.type = DescriptorType::ConstantBuffer, .baseRegister = 0}}},
   {.registerSpace = 2, .ranges = {{.type = DescriptorType::Texture, .baseRegister = 0}, {.type = DescriptorType::Sampler, .baseRegister = 0}}},
},
```

which matches these shader declarations:

```slang
ConstantBuffer<FrameConstants> g_Frame : register(b0, space1);
Texture2D g_Albedo : register(t0, space2);
SamplerState g_Sampler : register(s0, space2);
```

On D3D12 the register space is part of the register name. On Vulkan, Slang turns `spaceN` into descriptor set N, and the register kinds are shifted into separate binding ranges (see [Vulkan binding offsets](#vulkan-binding-offsets)). NRI builds the matching layouts for each API.

Resources are grouped into sets by how often they change. `TexturedCubes` has a per-frame set (camera and light) and a per-material set (texture and sampler). Each set is bound only when its contents change, and a material's set is written once and reused every frame.

**Push constants.** A small block of data (at most 128 bytes is portable) written straight into the command buffer with `CommandList::PushConstants()`, with no buffer or descriptor involved. That makes them the cheapest way to pass data that changes with every draw, such as a model matrix. In Slang the block is declared `[[vk::push_constant]] ConstantBuffer<T> name : register(b0, space0);`. Space 0 is reserved for it when a pipeline uses push constants, and `Pipeline` rejects descriptor sets that use space 0 as well. (D3D12 calls these root constants, and Vulkan, push constants.)

**Root descriptors.** A buffer can also be bound straight to the pipeline, like push constants, rather than through a set: `GraphicsPipelineSettings::rootDescriptors` (or the compute equivalent) lists them, in register space 0 beside the push constants, and `CommandList::SetRootDescriptor(index, buffer)` binds one, recorded into the command buffer. They suit buffers that change with every draw or dispatch, which would otherwise each need a descriptor set made, kept and rewritten only when no frame in flight uses it (see below). Only buffers qualify: constant buffers, and structured buffers to read (`DescriptorType::StructuredBuffer`, `StructuredBuffer<T>` at a `t` register) or write (`StorageStructuredBuffer`, `RWStructuredBuffer<T>` at a `u` register). D3D12 calls these root descriptors; on Vulkan they are push descriptors. The skinning pass is the first user (see [SceneRenderer](SceneRenderer.md#skinned-meshes)).

**The descriptor pool.** Descriptor sets are allocated from a single pool, owned by `GraphicsDevice`. A single pool is needed because D3D12 can only have one shader-visible descriptor heap of each kind bound at a time, NRI backs a pool with such heaps, and so all sets used in one command buffer must come from the same pool. `SwapChain` attaches it to each frame's command buffer. The pool's capacity is fixed in `GraphicsDevice.cpp`.

**Reusing descriptor sets.** NRI cannot return one set to its pool; a pool can only be reset as a whole, which would wipe out every set still in use. Without help, every `DescriptorSet` ever made would hold its slots for good, and the editor, which loads and releases materials and previews as assets are clicked through, would run the pool out. So the device keeps a `DescriptorSetRecycler`: a destroyed `DescriptorSet` hands its set over, and the next one made for the same pipeline and set index takes it back instead of allocating. NRI recommends this itself, a set being a small struct meant to be reused. Sets are keyed by an id each `Pipeline` registers for its layout, not by comparing layouts, because NRI's Vulkan backend keeps a pointer into the pipeline layout inside each set and reads it when the set is written; a set handed to another pipeline could outlive the layout it points into. When a pipeline is destroyed its kept sets are dropped (they stay allocated in the pool, as before), which is rare since pipelines are made once. A recycled set may be rewritten at once, so destroying a `DescriptorSet` follows the same rule as destroying a buffer: no frame in flight may still use it. Sets are still created up front (per material, per frame in flight), not per draw, and those from a `DescriptorPool` of their own are reclaimed with that pool instead.

This is the classic "bind a set per draw" model. A renderer aiming at GPU-driven rendering will likely move to **bindless** resources, where shaders index one large array of descriptors (`ResourceDescriptorHeap` in shader model 6.6, which is why D3D12 shaders target it). Descriptor sets remain the clearer way to learn how binding works, and are enough until the renderer draws many different materials.

## Per-frame data

Data the CPU rewrites every frame, such as the camera, lives in **host-writable** buffers (`BufferSettings::isHostWritable`). These are allocated in NRI's `DEVICE_UPLOAD` memory: video memory the CPU can write directly on GPUs with resizable BAR, falling back to system memory otherwise. `Buffer::Write()` copies into it straight away.

The CPU must not overwrite data the GPU is still reading. With two frames in flight, while the CPU writes frame N's constants the GPU may still be drawing frame N-1, so anything rewritten per frame exists once per frame in flight. `Frame::inFlightIndex` says which copy to use, and `SwapChain` guarantees that the GPU has finished with the previous frame that used the same index. `TexturedCubes` keeps one constant buffer and one descriptor set per frame in flight, and picks them with `inFlightIndex`.

Device-local buffers and textures created with initial data are filled once by NRI's `UploadData` helper, which copies through a staging buffer and waits for the GPU. That is fine at load time but too slow per frame.

## Depth buffer

`SwapChainSettings::depthFormat` asks the swap chain to keep a depth buffer the size of the window, recreated with the back buffers on resize. `Frame::depthBuffer` hands it out as a `RenderTarget`, and `RenderPassSettings` attaches it to a pass, normally cleared to 0.

There is one depth buffer, not one per back buffer. Frames execute one after another on the single graphics queue, and each frame clears the depth buffer, so sharing is safe as long as one frame's depth writes finish before the next frame's begin. `SwapChain::BeginFrame()` records a barrier for exactly that (a write-after-write dependency) at the start of each frame. A newly created depth buffer has no previous writes, and moves from the `UNDEFINED` layout instead.

Keeping the depth buffer in `SwapChain` means applications never deal with resizing it. The scene renderer draws into an HDR target of its own (see [HDR target](SceneRenderer.md#hdr-target)) but still uses the caller's depth buffer, so that the depth is there afterwards for anything drawn over the scene.

## Depth-only passes and sampled depth

A shadow map is a depth buffer rendered from a light's point of view and then sampled while shading: a point is in shadow if the shadow map holds something nearer to the light. The renderer has the pieces this needs, without anything specific to shadows:

- **Depth-only passes.** `RenderPassSettings::colorTarget` is optional, so a pass can have only a depth target. The viewport covers whichever target is given.
- **Depth-only pipelines.** With `GraphicsPipelineSettings::colorFormat` left `Unknown`, a pipeline has no color output and needs no fragment shader: the rasteriser produces depth by itself. A fragment shader is still allowed, for example to discard the transparent texels of an alpha-tested material.
- **Depth bias.** `GraphicsPipelineSettings::depthBias` offsets the depth a pipeline writes, by a constant amount and by an amount proportional to the surface's depth slope. Shadow maps need it to avoid "shadow acne", where a surface shadows itself because the shadow map's coarse depth samples fall slightly in front of it. Under reversed-Z, pushing depth away from the light means a *negative* bias. See `DepthBias` in `Pipeline.h`.
- **Sampled depth textures.** A texture created with `TextureUsage::DepthAttachment | TextureUsage::ShaderResource` can be rendered into as a depth target and then sampled as a single-channel float texture (`Texture2D<float>` in Slang). NRI handles the API differences: D3D12 creates the texture typeless and views its depth as `R32_FLOAT`, Vulkan views its depth aspect.
- **Transitions.** `TextureState::DepthAttachment` is the state of a texture being rendered into as a depth target. A shadow map goes `DepthAttachment` → `ShaderResource` after it is rendered, and back again before it is next rendered. Only its very first transition starts from `Undefined`. Starting from `Undefined` later would be a mistake even though the map is about to be cleared: the barrier would not wait for the previous frame's shaders to finish reading it.
- **Initialising depth textures.** D3D12 does not allow a depth (or color) target to be used at all, even just bound for sampling, before it has been cleared, discarded or copied into: its memory may hold anything, including compression metadata the hardware would misread. Vulkan does not complain, but the contents are just as undefined. A shadow map that might not be rendered before it is first sampled, such as one for a light that may not exist, must therefore be cleared first. The scene renderer clears all of its shadow maps when it is created.
- **Comparison samplers.** `SamplerSettings::compareOp` makes a sampler a `SamplerComparisonState`. `SampleCmp` then compares a reference depth with the texels it reads and returns the fraction that pass. With linear filtering, the GPU compares the four nearest texels and blends the results, which is hardware percentage-closer filtering (PCF): shadow edges come out softened instead of stair-stepped. It filters the comparison results, not the depths, because a depth averaged across a shadow edge belongs to neither surface. Under reversed-Z, a point is lit when its depth is greater than or equal to the shadow map's, so shadow lookups use `CompareOp::GreaterEqual`.
- **Border addressing.** `AddressMode::ClampToBorder` returns `SamplerSettings::borderColor` outside the texture. Only transparent black, opaque black and opaque white are offered, since those are what every API supports without extensions. For a reversed-Z shadow map, black (depth 0, the far plane) makes everything outside the map lit.
- **Orthographic projection.** `CreateOrthographicMatrix` (`Camera.h`) is the reversed-Z projection a directional light sees the scene through.

The [scene renderer](SceneRenderer.md) puts these together into cascaded shadow maps for a directional light, with one texture array layer per cascade; see [Lighting](Lighting.md#shadows).

## Multisampling

Multisample anti-aliasing takes three pieces, none specific to the scene:

- **Multisampled textures.** `TextureSettings::sampleCount` (2, 4 or 8) makes a colour or depth attachment with that many samples per pixel. They can only be rendered into and resolved, so they need a single mip level and layer and attachment usage alone. `GraphicsDevice::IsSampleCountSupported` says which counts a format allows.
- **Pipelines.** `GraphicsPipelineSettings::sampleCount` must match the targets'. `isAlphaToCoverageEnabled` turns the fragment shader's output alpha into the fraction of samples it covers.
- **Resolves.** `RenderPassSettings::colorResolveTarget` and `depthResolveTarget` name single-sampled targets that the pass resolves its multisampled targets into as it ends: colour averaged, depth by `depthResolveOp`, since averaged depths belong to no surface. `GraphicsDevice::GetDepthResolveOp` gives one the device supports (sample 0 on Vulkan, which D3D12 lacks; there, the nearest). Resolve targets are in the attachment states, like the targets themselves. `TextureState::ColorAttachment` and `DepthAttachment` include the resolve's access, from a multisampled texture or into a single-sampled one, because Vulkan resolves in a pipeline stage of its own that a barrier must name to wait for it.

The [scene renderer](SceneRenderer.md#multisampling-and-alpha-to-coverage) uses them for the main pass and for alpha to coverage on cut-out materials. `MultisampleTests.cpp` checks on the GPU that a resolved edge is anti-aliased and that alpha to coverage covers samples in proportion to alpha.

## Frames in flight

The CPU records frame N+1 while the GPU executes frame N. Anything the CPU writes during a frame — the command allocator and command buffer, and any per-frame data the application keeps (see [Per-frame data](#per-frame-data)) — exists once per frame in flight (two by default).

```
CPU:  record 0 | record 1 | wait(0 done) record 2 | wait(1 done) record 3 | ...
GPU:           | execute 0          | execute 1              | execute 2  ...
```

A single timeline fence tracks progress. Frame N signals it with the value N + 1 when its GPU work completes. Before reusing the resources of frame N, `BeginFrame()` waits for the fence to reach `N - framesInFlight + 1`, meaning the frame that last used those resources has finished.

### Frame pacing

The fence keeps the CPU from running too far ahead of the GPU, but it does not tie the CPU to the display. On Vulkan with NVIDIA's Windows driver, measured in `TexturedCubes`, the presentation engine released back buffers in bursts: the CPU would block for two to four refreshes (33–66 ms), then record several frames almost instantly. Each frame was still displayed one refresh apart, but the animation time sampled when each frame was recorded was unevenly spaced, so motion visibly jittered every second or two. D3D12 happened not to show it, but nothing guaranteed that either.

The fix is a **waitable swap chain**. `BeginFrame()` first waits until frame `N - framesInFlight` has actually been presented, with `VK_KHR_present_wait` on Vulkan (each frame is presented with ID N + 1) and DXGI's frame latency waitable object on D3D12. The CPU then starts every frame in step with the display: in the same measurement, the longest frame dropped from 66 ms to about 17–22 ms at a 60 Hz refresh, on both APIs and with or without validation. The remaining long frames are at start-up and when the window is resized, where the swap chain is recreated.

The two APIs wait differently. Vulkan waits for a specific present ID, which must already have been queued on the current swap chain, so the first `framesInFlight` frames after the swap chain is created skip the wait. D3D12's latency object ignores the ID, starts out allowing `framesInFlight` queued frames, and must be waited on every frame from the first; skipping waits would let extra frames queue up and add latency.

## Swap chain synchronisation

Each frame uses two binary semaphores on the GPU:

1. **Acquire semaphore**: signalled when the presentation engine has finished with the back buffer. The frame's submission waits on it, but only at the color-attachment stage, so vertex work can start early.
2. **Release semaphore**: signalled when rendering finishes. Presentation waits on it.

The release semaphore belongs to the back buffer, because presenting that back buffer consumes it. The acquire semaphore is needed *before* the back buffer index is known, so acquire semaphores are cycled by frame number instead. There is one more back buffer than frames in flight, which guarantees an acquire semaphore is never reused while still pending. This is the scheme NRI documents in `Extensions/NRISwapChain.h`.

Between `BeginFrame()` and `EndFrame()`, the back buffer is moved from `UNDEFINED` (its old contents are discarded) to `COLOR_ATTACHMENT`, and then to `PRESENT`.

## Resizing and minimising

`BeginFrame()` compares the window's framebuffer size with the swap chain's size every frame, and recreates the swap chain if they differ. It also recreates the swap chain when acquire or present reports `OUT_OF_DATE`. Recreation waits for the GPU to go idle first. That is slow, but it only happens on resize, and it guarantees nothing is still using the old back buffers.

While the window is minimised, its framebuffer size is zero and there is nothing to render into. `BeginFrame()` returns no frame, and `HelloTriangle` blocks in `Window::WaitEvents()` instead of spinning.

## Graphics APIs

The renderer runs on **Vulkan** everywhere, and on **D3D12** on Windows when the engine is configured with `PKZL_ENABLE_D3D12=ON`. With that option, the engine library contains both NRI backends and every shader is compiled for both. The API is chosen **at run time**, when the `GraphicsDevice` is created:

```cpp
pk::GraphicsDevice device({.api = pk::GraphicsApi::D3D12});
```

The examples take `--d3d12` on the command line. Asking for an API that was not compiled in throws a `std::runtime_error` that says so. `IsGraphicsApiAvailable()` checks this in advance.

Choosing at run time costs nothing extra, because NRI dispatches every call through its interface tables anyway. It means one build can compare both APIs, which is most of the point of having two. The option is off by default because it adds a download (the DirectX Shader Compiler, plus NRI's Agility SDK package) and roughly doubles shader build time.

Very little of the renderer is API-specific, because NRI hides the differences. What remains:

- **Shader bytecode.** Vulkan takes SPIR-V; D3D12 takes DXIL. `Shader` loads the right file for the device's API (see below).
- **Vertex attribute matching.** Vulkan matches vertex attributes to shader inputs by *location* (`[[vk::location(n)]]`); D3D12 by HLSL *semantic* (`: POSITION`, `: COLOR`). Each `VertexAttribute` therefore gives both, and `Pipeline` rejects an attribute with no semantic name on either API, so a mistake shows up on Vulkan too rather than only on the first D3D12 run.
- **Binding offsets.** Vulkan needs register kinds shifted into separate ranges (see below). D3D12 does not.

Clip space is the same on both: +Y is up. NRI's Vulkan backend flips its viewports (a negative viewport height) to match D3D, so shaders and vertex data need no per-API changes.

### The D3D12 build

- NRI's D3D12 backend is written against the **Agility SDK** headers, which are newer than the Windows SDK's, so NRI's Agility support stays enabled and NRI downloads the package. Programs only *run* on the Agility runtime if their executable exports `D3D12SDKVersion` and `D3D12SDKPath`. Pikzel's examples do not, so they use the D3D12 runtime that comes with Windows. NRI then logs that a newer feature query (`options22`) failed; this is expected and harmless. NRI still copies the unused Agility runtime into `bin/AgilitySDK/`.
- NRI's NVIDIA (NVAPI) and AMD (AGS) extension libraries are switched off. The engine does not use vendor-specific features.

## Shaders

Shaders are written in Slang and compiled **at build time** by `pikzel_add_shader()` (`cmake/Shaders.cmake`):

```cmake
pikzel_add_shader(HelloTriangle Triangle.slang ENTRY_POINTS VertexMain FragmentMain)
```

- Each entry point is compiled into a file of its own: `Triangle.VertexMain.spv` (SPIR-V, for Vulkan) and, when D3D12 is enabled, `Triangle.VertexMain.dxil`. slangc takes each entry point's stage from its `[shader("...")]` attribute.
- Output goes to `bin/Shaders/`, next to the executables. `Shader(device, "Triangle", "VertexMain")` loads the file for the device's API from there, relative to the executable, so the working directory does not matter. A packaged game has no `Shaders` folder: its shaders are packed into `Shaders.pak` beside the executable, and `Shader` reads from that whenever it is there (see [Packs](Player.md#packs)). `GraphicsPipelineSettings` takes one `Shader` per stage.
- slangc writes a dependency file, so a shader is rebuilt when any module it imports changes.
- Debug builds compile with debug information (`-g`), so RenderDoc can step through the Slang source. Slang embeds that source, comments and all, in every entry point's file, along with the compiler's command line: `Model.FragmentMain.spv` is 609 KB in a debug build and 75 KB without it. Other builds (the release and profile presets are RelWithDebInfo) optimise with `-O2` instead and carry no source, so a game packaged from a release build ships neither the source nor the size. A profile build's shaders therefore show in RenderDoc or Nsight as SPIR-V, without their source.
- Without `-g`, slangc still names every variable, function, struct and member in SPIR-V (`OpName`, `OpMemberName`). Outside Debug builds `spirv-opt` (from SPIRV-Tools) strips them, with `--strip-debug --strip-nonsemantic`, so a shipped shader holds only what the GPU needs: nothing at run time uses the names, as shaders are loaded by file and entry point. slangc writes into the build tree and `spirv-opt` from there into `bin`, so a failed strip leaves no output to be taken as up to date. `spirv-opt` comes with the Vulkan SDK, which building does not otherwise need, so it is optional (`PKZL_SPIRV_OPT_EXECUTABLE`, found through `VULKAN_SDK`); without it, configuring a non-Debug build warns, and its shaders keep their names. DXIL is not stripped yet.

**Why one file per entry point.** SPIR-V can hold several entry points in one module, but D3D12 cannot use DXIL that way: a DXIL file with several entry points is a *library*, which only ray tracing and work graph pipelines accept. A graphics pipeline needs one compiled shader per stage. Using the same one-file-per-entry-point layout for SPIR-V keeps `Shader` the same on both APIs. The cost is listing the entry points in CMake.

**DXIL needs DXC.** Slang does not generate DXIL itself. It translates to HLSL and hands that to the DirectX Shader Compiler's `dxcompiler.dll`, which the Slang package does not include. A pinned DXC release is downloaded (`cmake/Dependencies.cmake`) and passed to slangc with `-dxc-path`. The package also contains `dxil.dll`, which signs the DXIL; D3D12 rejects unsigned shaders. The Windows SDK has its own copy of DXC, but its version depends on which SDK is installed, whereas a pinned download gives the same output on every machine. DXIL targets shader model 6.6 (`PKZL_D3D12_SHADER_MODEL`).

Compiling at build time means shader errors are build errors, and startup pays no compile cost. Run-time compilation (for hot reload) can be added later using the Slang library.

### Vulkan binding offsets

HLSL-style registers come in four kinds: `b` (constant buffers), `t` (shader resources), `u` (read-write resources) and `s` (samplers). D3D12 keeps each kind in a separate namespace. Vulkan has a single binding namespace per descriptor set, so each kind is shifted into its own range (samplers from 0, constant buffers from 32, read-write from 64, shader resources from 128).

The shader compiler assigns those bindings, and NRI builds descriptor set layouts that expect them, so both must use the same offsets. The offsets are defined once in `cmake/Shaders.cmake`, passed to slangc as `-fvk-*-shift` flags (for SPIR-V only), and passed to the engine as compile definitions for `DeviceCreationDesc::vkBindingOffsets`, which only NRI's Vulkan backend reads.

## Compute and barriers

Compute shaders run outside rendering passes, over a grid of thread groups, and write their results to **storage textures** (or buffers) rather than render targets. The renderer's first use is precomputing image-based lighting (see [Lighting](Lighting.md#compute-on-the-gpu)).

- `Pipeline` has a second constructor taking `ComputePipelineSettings`: one compute shader and a layout (descriptor sets and push constants, as for graphics pipelines). `CommandList::BindPipeline` binds either kind, and descriptor sets and push constants go to whichever is bound.
- `CommandList::Dispatch(x, y, z)` runs the bound compute pipeline over that many thread groups. Each group has the size the shader declares with `[numthreads(...)]`.
- Textures created with `TextureUsage::Storage` get a **storage view of each mip level**, bound with `DescriptorSet::SetStorageTexture` to a `DescriptorType::StorageTexture` range (`RWTexture2D`, or `RWTexture2DArray` for the six faces of a cube, at a `u` register).
- Buffers created with `BufferUsage::ShaderResource` or `BufferUsage::Storage`, and a `structureStride`, get a structured view of the whole buffer to read or write. Their elements are laid out as the shader's struct; keeping those structs to scalars and `float4`s means Vulkan's and D3D12's structured buffer rules agree, with no padding.
- **Cube maps** (`TextureSettings::isCube`) are 2D textures with six array layers, which their shader resource view presents as a `TextureCube`.
- **Texture arrays** (`TextureSettings::layerCount` and `isArray`) are 2D textures with several layers of the same size, which shaders see as one `Texture2DArray` and index with a third texture coordinate. Cube maps can be arrays too, of whole cubes (`TextureCubeArray`). `isArray` is explicit, rather than following from the layer count, because the shader's declaration must match: an array whose size depends on the scene may have just one layer. Each layer, or each face of each cube, can be rendered into on its own through `Texture::GetRenderTarget(layer)`; transitions cover all layers. Shadow maps are the users: one layer per cascade, one per spot light, and one cube per point light.

**Barriers are explicit.** GPUs run commands in parallel and keep textures in different internal layouts depending on use, so before a texture is used in a new way, the program must say how it was used and how it will be used next. The GPU then waits for the earlier work, flushes or invalidates the caches involved, and changes the layout. `CommandList::TransitionTexture(texture, before, after, firstMip, mipCount)` does this for a range of mip levels, with the states in `TextureState`: `Undefined` (contents can be discarded), `ShaderResource` (sampled), `Storage` (written by compute), `ColorAttachment` and `DepthAttachment` (rendered into), and `CopySource` and `CopyDestination` (read and written by a copy). `CommandList::TransitionBuffer(buffer, before, after)` does the same for a buffer, with the states in `BufferState`; buffers have no layouts, so it only orders the work and makes writes visible, such as compute shader writes to vertices the draws after it read.

The engine does not track states behind the scenes. Automatic tracking is convenient, but hides where the GPU waits, and gets complicated with multiple threads and queues. Keeping transitions explicit makes every synchronisation point visible where it happens, which suits an engine meant to be read. A render graph, if the engine grows one, is where tracking would naturally go.

**Building a mip chain** shows the subtleties. Level *N* is written by one dispatch, then read by the next to make level *N + 1*. The two levels are then in different states, and a view must only cover subresources in the state it is used in. So storage textures also get a shader resource view of each mip level alone (`DescriptorSet::SetTextureMipLevel`), and each level is transitioned on its own.

**Copying textures.** `CommandList::CopyTexture(source, destination, destinationMip)` copies a texture's first level into one level of another of the same format and size, on the GPU's copy hardware, with no shader or descriptors. The scene renderer copies the opaque scene with it, for transmissive surfaces to read (see [Scene colour](SceneRenderer.md#scene-colour)).

**Reading results back.** `CommandList::CopyTextureToBuffer` copies a rectangle of a texture (in the `CopySource` state) into a buffer created with `BufferSettings::isHostReadable`, which lives in memory the CPU caches, and `Buffer::Read` copies it out. Rows in the buffer must start at aligned offsets (`GraphicsDevice::GetTextureCopyRowAlignment`, 256 bytes on D3D12), so even a single texel needs a padded row. After the copy, a memory barrier makes the GPU's writes available to the host, which Vulkan requires before the CPU reads; the CPU must still wait for the frame to finish, and the natural time to read is when its in-flight slot comes round again (see [Frames in flight](#frames-in-flight)). The editor's picking is the first user (see [Editor](Editor.md#picking)).

**One-off work.** `GraphicsDevice::RunCommands(record)` records commands with a function, submits them, and waits for the GPU. It is for work at load time, such as precomputing textures, outside the frame loop and its frames in flight. It creates and destroys a command buffer and fence each time, which is fine for occasional use and too slow for every frame.

## Current limitations and next steps

These are deliberate omissions, to be filled in as real requirements arrive:

- **Vulkan and D3D12 only.** NRI also has D3D11, Metal and WebGPU backends. D3D11 lacks the modern features the renderer is aiming for. Metal and WebGPU would need new shader targets and platforms the engine does not target yet.
- **Synchronous loading.** Initial uploads of buffers and textures wait for the GPU. Streaming assets in while running will need asynchronous uploads (NRI's streamer, or a copy queue).
- **One allocation per resource.** Fine for a handful of resources. A real scene will want sub-allocation (NRI can route allocations through VMA).
- **2D textures, texture arrays and cube maps only.** Textures can have mip chains, uploaded by the caller (the importer generates them on the CPU, see [Asset Import](AssetImport.md#mip-generation)) or written by compute shaders. There are no 3D textures yet. Texture arrays and cube maps can be rendered into a layer or face at a time, and written by compute shaders, but not uploaded.
- **Compute writes textures only.** There are no storage buffers yet, and compute work runs on the graphics queue: an async compute queue, overlapping compute with rendering, comes when there is per-frame compute work to overlap.
- **Pipeline layouts are written by hand.** Descriptor set layouts, push constant sizes and vertex layouts must match the shader by hand. Slang's reflection API could generate or verify them when a pipeline is created.
- **The descriptor pool has a fixed size.** Sets are reused once destroyed, but the pool must hold the most alive at once, and the sets of destroyed pipelines are not reclaimed. See [Resource binding](#resource-binding).
- **One vertex buffer, at most one color target, two blend modes.** `GraphicsPipelineSettings` covers exactly what is used so far: `BlendMode::Opaque` and `BlendMode::Alpha` (standard "over" compositing). Other blend modes, stencil and multiple render targets get settings as they are needed.
- **SDR output only.** The swap chain is 8-bit sRGB (`BT709_G22_8BIT`). The scene renderer draws into a 16-bit float HDR target and tone-maps it into the back buffer at the end (see [Lighting](Lighting.md#tone-mapping)); output to HDR displays would need a different tone mapping curve and swap chain format.
- **Swap chain format assumed stable.** Pipelines are created with the format reported at startup. If recreation ever produced a different format (it does not in practice for the same window and display), those pipelines would need rebuilding.

## Validation

In debug builds `GraphicsDevice` enables both NRI's validation and the graphics API's own validation. On Vulkan that is the validation layers, which come with the [Vulkan SDK](https://vulkan.lunarg.com/). On D3D12 it is the debug layer, which comes with the Windows **Graphics Tools** optional feature (Settings > System > Optional features). Without them, the device is still created, just without API validation. All validation output goes to the engine log, so a validation error shows up as a `CORE` error line.

### Synchronisation validation

Ordinary validation checks each command on its own: valid arguments, correct layouts, objects still alive. It cannot tell whether one command's writes are finished before another reads them, which is what barriers are for. A missing or wrong barrier often works by luck on one GPU, where the work happens to finish in time, and fails on another. Vulkan's **synchronisation validation** finds these hazards by tracking every read and write of every resource across commands and submissions.

In debug builds the engine turns it on for Vulkan (`GraphicsDeviceSettings::isSyncValidationEnabled`). NRI creates the Vulkan instance and has no option for it, so `GraphicsDevice` sets the layer's settings through environment variables before creating the device:

- `VK_KHRONOS_VALIDATION_VALIDATE_SYNC=true` turns synchronisation validation on.
- `VK_KHRONOS_VALIDATION_SYNCVAL_SHADER_ACCESSES_HEURISTIC=true` makes it see what shaders access through descriptors. Without this setting it only sees resources that commands name directly (attachments, copies, barriers), and misses textures being sampled or written by compute shaders: shadow maps, environment maps, mip chains. The layer finds those accesses by analysing each shader's SPIR-V, and warns that this can report false positives. None have shown up in the engine's examples.

Either variable, if already set in the environment, takes precedence, so they can be switched off without rebuilding when synchronisation validation slows a heavy scene too much.

As an example of what it catches: a shadow map must move from `ShaderResource` back to `DepthAttachment` before it is rendered again. Moving it from `Undefined` instead is tempting, since the old contents are about to be cleared. But then the barrier waits for nothing, and the new depth writes race with the shaders still reading the old map. Synchronisation validation reports this as a write-after-read hazard. Without the shader-access setting, the same bug passes silently.

D3D12 has no equivalent enabled yet. Its debug layer validates resource states only when GPU-based validation is enabled, which the engine does not do. So barrier changes should be checked on Vulkan.

On any validation error, NRI's default `AbortExecution` callback triggers a debug break. In a debugger it stops at the offending call, and without one the program ends, so errors cannot be scrolled past unnoticed.

NRI makes no distinction between those and an operation that failed for want of something, such as GPU memory or room in the descriptor pool: it breaks for both. So with validation off, as in a release build, `GraphicsDevice` replaces the callback with one that does nothing. The failure then reaches `CheckNri`, whose exception a caller can handle, as the scene renderer does for an asset it cannot upload (see [SceneRenderer.md](SceneRenderer.md#assets-on-demand)). With validation on, running out still ends the program.
