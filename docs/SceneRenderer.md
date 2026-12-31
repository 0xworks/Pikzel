# Scene Renderer

This document describes how a `Scene` is drawn: how the assets it refers to are loaded and uploaded, what the renderer reads from the scene each frame, and the passes it records. [Lighting](Lighting.md) covers the shading, the lights and the shadow techniques themselves; [Renderer](Renderer.md) covers the GPU layer underneath. `ModelViewer` is the example that uses it.

## Pieces

| Type / function | Header | Responsibility |
|---|---|---|
| `SceneRenderer` | `Renderer/SceneRenderer.h` | Loads and uploads the assets a scene uses, and draws the scene each frame. |
| `SceneView`, `CreateSceneView` | `Renderer/SceneView.h` | The camera and exposure for one `Render` call, and the view through a `Camera` entity. |
| `MeshInstance` | `Scene/Components/MeshInstance.h` | Places a mesh asset, by id, in the scene. |
| `AssetManager` | `Asset/AssetManager.h` | Loads the compiled assets the renderer asks for (see [AssetSystem.md](AssetSystem.md)). |
| `GpuMesh`, `GpuMaterial`, `UploadMesh`, `UploadTexture`, `CreateMaterial` | `Renderer/GpuAssets.h` | **Internal.** The GPU side of mesh, material and texture assets. |
| `GpuLight`, `ToGpuLight` | `Renderer/GpuLight.h` | A `Light` component and world transform, converted to what the shader reads. |
| `SelectLights` | `Renderer/LightSelection.h` | Which of the scene's lights a view is drawn with, and which of those cast shadows. |
| `BuildLightClusters` | `Renderer/LightClusters.h` | Which of those lights reach each part of the view, so that a pixel is lit only by the lights near it. |
| `ComputeExposure` | `Renderer/Exposure.h` | Camera exposure from an EV100. |
| `AutoExposure` | `Renderer/AutoExposure.h` | A camera's automatic exposure: the histogram readback and the exposure it has adapted to, kept by the caller (see [Lighting.md](Lighting.md#automatic-exposure)). |
| `SkyLight` | `Scene/Components/SkyLight.h` | The scene's distant surroundings, lighting it and shown behind it: a panorama asset, a simple gradient sky or an atmosphere, its intensity, and whether it is seen. |
| `Atmosphere` | `Renderer/Atmosphere.h` | The atmosphere's lookup tables, and the passes that make them (see [Lighting.md](Lighting.md#atmosphere)). |
| `EnvironmentMaps` | `Renderer/EnvironmentMaps.h` | An environment prepared for image-based lighting. |
| `GpuSkin` | `Renderer/GpuAssets.h` | **Internal.** What the skinning pass needs of a skinned mesh. |
| `Model.slang`, `Pbr.slang`, `Skybox.slang`, `Ibl.slang`, `Skinning.slang`, `Lines.slang`, `Bloom.slang`, `ExposureHistogram.slang`, `GtaoDepth.slang`, `Gtao.slang`, `ToneMap.slang` | `Renderer/Shaders/` | The shaders. Built with the engine library, into the `Shaders` folder every executable shares. |

## Data flow

```
ModelAsset ──InstantiateModel──► Scene: entities with Transform, MeshInstance{AssetId}, Light
                                    │
           each frame:  UpdateWorldTransforms, BeginFrame, then Render(scene, view, ...) per view
                                    │ reads only: Each<const MeshInstance, const WorldTransform>
                                    │             Each<const Light, const WorldTransform>
                                    ▼
      mesh ids not seen before ──► AssetManager::Load ──► background jobs ──► uploaded in later frames
                                    │                                       (GPU, owned by the renderer)
                                    ▼
                         draw list, lights, shadow passes ──► Frame's command list
```

A program using it:

```cpp
Pikzel::AssetManager assets({.directory = "MyGame/Library/Assets"});
Pikzel::SceneRenderer renderer(device, assets, swapChain);
Pikzel::InstantiateModel(scene, assets.Load<Pikzel::ModelAsset>(modelId).Wait());
scene.Add<Pikzel::SkyLight>(scene.CreateEntity("Sky"), {.Panorama = panoramaId});
renderer.LoadAssets(scene); // optional: wait for everything, rather than streaming it in

// Each frame:
scene.UpdateWorldTransforms();
renderer.BeginFrame(scene, frame->commandList, frame->inFlightIndex);
renderer.Render(scene, {.viewMatrix = view, .position = eye, .forward = forward, .ev100 = ev100}, *frame);
```

## Several views per frame

A frame can show the scene more than once: the editor's viewport and a preview of the selected camera, say, or later split screen. So a frame is split into two calls. `BeginFrame` does what every view shares, once: it uploads assets that have finished loading, prepares the scene's environment, and skins the skinned meshes. Then each `Render` draws one view, as many times as wanted. `RenderEntityIds` and `RenderEntityMask` are views too, and come after `BeginFrame` in the same way.

The split is forced by how the CPU and GPU share memory. A view's constants (its camera, its shadow cascades, its lines) are written by the CPU into buffers the GPU reads only later, when it runs the frame's commands. Before the split, those buffers existed once per frame in flight, so a second `Render` in a frame overwrote the first view's constants before the GPU had read them, and both views came out as the second. Skinning had the matching problem the other way round: each `Render` skinned into the frame's one skinned vertex buffer.

Now each frame in flight keeps a pool of per-view resources (`ViewResources`: frame constants and their descriptor set, the lights and their clusters, the shadow passes' constants and sets, the lines' vertex buffer), and each `Render` takes the next one, making more the first time a frame needs them. The pool grows to the most views any frame has used and stays there, which matters because descriptor sets come from a fixed-size pool (see [Renderer.md](Renderer.md#resource-binding)): each view costs a frame set and one set per possible shadow pass, 33 in all, per frame in flight. Entity id passes have a smaller pool of their own.

Every view renders its own shadow maps, into the same textures. The cascades must be: they are fitted to the view's camera. The barriers at the start of each view's shadow passes (from `ShaderResource` to `DepthAttachment`) make its writes wait for the previous view's reads, on the GPU as they already did across frames. The spot and point lights' maps are rendered again too, because each view chooses for itself which lights have them (see [Choosing lights](Lighting.md#choosing-lights)). Two views that chose the same light could share its map; that is left until profiling asks for it.

The alternative was a second `SceneRenderer` per extra view, as the clip viewer has. That works without any of this, but each renderer loads and keeps its own copy of every mesh, material and texture, which is fine for the clip viewer's one model and wasteful for a second view of the same scene.

## Assets on demand

The scene must not depend on the renderer: it has to work headlessly, in tools and on servers with no GPU. So a `MeshInstance` holds no GPU data, only the id of a mesh asset (see [AssetSystem.md](AssetSystem.md)). The renderer turns ids into GPU resources itself, as it meets them.

It keeps three caches, keyed by asset id: meshes (a vertex and an index buffer, and the submeshes as ranges of them), materials (a constant buffer and a descriptor set) and textures. Each entry holds an `AssetHandle` while the asset is loading, then the GPU resource once it has been uploaded, at which point the handle is dropped and the CPU copy is freed. An asset that fails to load is remembered as failed, so it is reported once rather than requested every frame. So is one that loads but cannot be uploaded, because its data is not valid, or GPU memory or the descriptor pool has run out: the error is logged with the asset's name, and the rest of the scene carries on without it. (With validation on, as in a debug build, running out ends the program instead: see [Validation](Renderer.md#validation).) The exception is a lost device (`DeviceLostError`), which no later upload or frame can succeed after, so it is passed on to the program.

Loading proceeds in stages, each started by the one before:

1. Gathering draws meets a `MeshInstance` whose mesh is not in the cache, and asks the asset manager for it. Loading happens on the background job pool; the frame goes on without it.
2. At the start of each frame (`BeginFrame`), the renderer uploads what has finished loading (`UploadLoadedAssets`). An uploaded mesh asks for its materials.
3. A loaded material asks for its textures, and is created once they have all been uploaded, since its descriptor set binds them. A texture that failed is replaced by white, as a missing one is. A material that failed is replaced by the default one, a sky light's panorama by the simple sky, and a mesh that failed is not drawn.

Uploads happen on the main thread, because they record GPU commands, and stop once they have taken 4 ms, so a large scene streams in over several frames rather than stalling one. An upload waits for the GPU to finish copying (`GraphicsDevice::RunCommands`), so a single large texture can still exceed the budget; copying through a staging ring on a transfer queue, without waiting, is the full solution when streaming large worlds needs it.

A mesh is only drawn once its buffers and all its materials are ready. Drawing it sooner with a stand-in material would make models flash in the wrong colours as they load. Submeshes with no material use the renderer's default material (glTF's: white, opaque, single-sided).

The materials a mesh instance is drawn with are its mesh's, except where the instance overrides one (`MeshInstance::Materials`, see [AssetSystem.md](AssetSystem.md#materials)). An override is not part of the mesh, so the mesh does not request it when uploaded: the instance does, when it is drawn (and `LoadAssets` requests every instance's overrides up front). The instance is drawn once the materials it uses are ready, whichever they are. A script may swap in a material that nothing is drawn with yet, so those its fields name are requested early, through `RequestMaterials` (see [Swapping materials](Scripting.md#swapping-materials)).

`LoadAssets(scene)` does the same work, but waits: it requests every mesh the scene uses, then waits for each stage to load and uploads it, until nothing is left. Programs that want the scene complete before showing it call it once; the editor calls it when it opens a scene, so that it can frame the scene by its meshes' bounds.

`ReplaceMaterial(id, material)` updates a material's GPU copy to an edited version, for previewing a material in the editor before it is saved. It updates the copy in place, making a new constant buffer and rewriting the existing descriptor set, rather than making a new material, which would allocate and release a descriptor set for every step of a dragged slider. It waits for the GPU first, as the frames in flight may be using the material.

`InvalidateAssets(ids)` forgets the given assets after a recompile (see [AssetSystem.md](AssetSystem.md#reloading)), along with any material whose descriptor set used a forgotten texture. They are loaded again the next time something draws them. `ReleaseAssets()` forgets everything, for when the scene is replaced, in the editor and the player, and for when one of the editor's previews moves on to another asset. That matters for more than memory: each renderer has its own copy of every material it has drawn, and all of them take descriptors from the device's one pool (see [Renderer.md](Renderer.md#resource-binding)). Both wait for the GPU to go idle first, since frames in flight may still be using the resources. Nothing else is unloaded yet: a mesh that leaves the scene stays uploaded until one of these is called.

### Why the renderer owns the GPU resources

A separate GPU asset store, independent of the renderer, sounds cleaner. But a material's descriptor set is created for a particular pipeline layout (`DescriptorSet(device, pipeline, setIndex)`), and the pipelines belong to the renderer. A separate store would need the renderer's pipeline handed to it, which ties the two together anyway, so the renderer owns its meshes, materials and textures directly. The upload code still lives in its own file (`GpuAssets.cpp`) so that `SceneRenderer.cpp` is about drawing.

Each mesh asset has its own vertex and index buffer, rather than all of a model's meshes sharing one, so that meshes load and reload independently (see [AssetSystem.md](AssetSystem.md#why-split-a-model)). The depth-only passes draw sorted by mesh, so each buffer pair is still bound about once per pipeline in each. The main pass draws nearest first instead, and may bind a mesh several times (see [Main pass order](#main-pass-order)).

## Each frame

`Render` reads the scene and keeps nothing from it between frames. Whatever moved, appeared or disappeared since the last frame is simply drawn as it is now, so there is no retained copy of the scene to keep in step, and no change notifications to subscribe to.

1. **Gather draws.** Every entity with a `MeshInstance` and `WorldTransform` contributes one draw per submesh, with its model matrix and normal matrix (the inverse transpose of the 3x3 part). Transforms with a zero determinant (hidden) are skipped, and negative ones (mirrored) swap the culled face. Each draw's world-space bounding sphere is computed for sorting and culling, and the box around all of them becomes the scene's bounds for the frame. Meshes still loading are skipped, and requested. Draws are split into opaque and transparent (blended or transmissive); opaque ones are sorted by pipeline (cut-out materials have their own), mesh and material so each is bound as few times as possible (the main pass sorts again, see [Main pass order](#main-pass-order)), and transparent ones back to front. Only opaque draws cast shadows.
2. **Choose lights.** Every entity with a `Light` and `WorldTransform` becomes a `GpuLight`. Those that reach nothing in view are left out, and the rest go into a structured buffer of the view's, with the lists that say which of them reach each part of the view (`SelectLights` and `BuildLightClusters`; see [Clustered lighting](Lighting.md#clustered-lighting)).
3. **Choose shadow casters.** The brightest directional light gets cascaded shadows; of the lights in view, the four spot and four point lights with the most effect on the image get shadow maps, which pass from light to light as the camera moves with a short fade (see [Choosing lights](Lighting.md#choosing-lights)).
4. **Shadow passes**, then, unless the view turns ambient occlusion off, the **depth prepass** into a single-sampled depth texture of the view's own (see [Depth prepass](#depth-prepass)) and the **ambient occlusion** passes (see [Ambient occlusion](#ambient-occlusion)), then the **main pass** into the view's HDR target, drawing only what is in the camera's view: opaque surfaces and the skybox; then, if any visible surface is transmissive, a **copy of the opaque scene** with a chain of blurrier levels (see [Scene colour](#scene-colour)); then the transparent surfaces, which can read it. With multisampling, the main pass draws into multisampled targets and resolves them into the HDR target and the caller's depth target (see [Multisampling and alpha to coverage](#multisampling-and-alpha-to-coverage)).
5. **The exposure histogram**, if the view exposes automatically: the HDR target's luminance, counted into a histogram and copied back for the CPU, which chooses the exposure of the view's later frames from it (see [Automatic exposure](Lighting.md#automatic-exposure)).
6. **Bloom**, from the HDR target into the view's bloom chain, unless the view turns it off (see [Bloom](#bloom)).
7. **Tone mapping** into the caller's target, with the bloom mixed in, then the skeletons and debug lines over it.

The draw lists are member vectors, cleared and refilled each frame, so their memory is reused rather than reallocated.

### What the frame costs

Gathering draws visits every mesh entity and does a few matrix operations per entity and a box transform per submesh: small next to recording the draws themselves, at least until scenes reach many thousands of draws. When they do, the gather is the natural thing to run on the job system, since the `Each<const ...>` queries already declare that it only reads.

Sorting the opaque list every frame is wasted work in a static scene. It is kept because it is simple and cheap at this scale; a persistent draw list updated from changes would need the scene to report changes, which it deliberately does not.

### Local shadow maps

Spot and point light shadow maps used to be rendered once at load time, since nothing moved. Now that anything in the scene can move, they are rendered every frame, like the cascades. That is up to 4 spot passes and 24 point light cube faces each frame. Culling keeps most of them cheap: a cube face sees only a sixth of the space around its light, and casters beyond a light's range are skipped.

The alternatives need information the renderer does not have. Caching the maps of static lights needs to know which lights and objects are static; updating a few lights per frame needs to know which are stale. Both are worth doing when scenes have many shadowed lights, and both should start from profiling.

The shadow map textures are created at their largest (4 spot layers, 4 cubes: 16 MB and 24 MB of 32-bit depth), so the number of shadowed lights can change from frame to frame. Every layer is cleared when the renderer is created (D3D12 does not allow a depth texture to be sampled before it has been cleared; see [Renderer](Renderer.md#depth-only-passes-and-sampled-depth)). Layers that no light uses this frame keep whatever they last held, which is harmless: no light's `shadowIndex` refers to them.

### Depth prepass

Before the main pass, the opaque surfaces are drawn from the camera into a depth texture of the view's own (`ViewResources::prepassDepth`, `D32Float`). It is there for screen-space passes that need the scene's depth before the scene is shaded: first ambient occlusion, which must be ready when the main pass lights each surface (see [Ambient occlusion](#ambient-occlusion)). As that is all that reads it so far, it is skipped when the view turns ambient occlusion off. Other planned work needs the same depth: depth-aware refraction (see "Known limits" under [Scene colour](#scene-colour)), screen-space reflections and motion vectors.

**The shadow passes' machinery, from the camera.** It is a depth-only pass like a shadow map's: the same vertex shader (`ShadowVertexMain`), the same fragment shader for cut-out materials, the same draw loop (`DrawDepthOnly`), and pipelines of the same layout, so its frame set holds only a `ShadowPassConstants` with the camera's view-projection. The one difference is that its pipelines have no depth bias: a shadow map's depths are pushed away from the light against acne, but this pass's must be where the surfaces are. Draws whose bounding spheres are outside the camera's frustum are skipped. Skinned meshes are drawn from the vertices the skinning pass left, like every other pass.

**Single-sampled, and separate from the main pass's depth.** The main pass still clears and tests its own depth, multisampled or not, exactly as before, so the two passes only need to agree roughly. Reusing the prepass's depth in the main pass (testing for equal depths, without writing) would let the main pass shade each pixel once, which can repay the prepass's cost. But the two passes use different vertex shaders, which would then have to produce bit-identical positions; the prepass would have to be multisampled whenever the main pass is; and alpha to coverage needs a colour output, which a depth-only pass does not have. That is worth doing when profiling shows overdraw costing more than the extra geometry pass.

**What it costs.** At 1920x1080, 8 MB per view per frame in flight. One more pass over the opaque draws, with vertex work only, and no fragment work except for cut-out materials. Not measured yet.

### Ambient occlusion

Ambient occlusion is how much of the surroundings each point can see, which environment light should be scaled by (see [Ambient occlusion](Lighting.md#ambient-occlusion) in Lighting.md for the method, GTAO, and why it was chosen). It has to exist before the main pass: the renderer is forward, so each pixel's environment and direct light are summed in one shader, and AO applied to the finished image would darken direct light too. That is why there is a depth prepass. It is computed from the depth prepass's depth, in three compute stages, or four at half resolution (`RenderAmbientOcclusion`):

1. **View depth** (`GtaoDepth.slang`): the prepass's reversed-Z depth turned into distance in front of the camera, in an `R32Float` texture, with four levels. Each smaller level averages four texels of the one above, leaving out depths well in front of the farthest, so that a level never holds a depth between two surfaces.
2. **Horizon search** (`Gtao.slang`): for each pixel, three slices, from a normal rebuilt from depth. Each side of a slice takes about one step per 16 pixels the radius covers on screen, 4 to 12, and the search stops at 256 pixels. A fixed count would spread its steps further apart as the radius grows on screen, until thin occluders such as legs fall between steps for some pixels but not their neighbours, which shows as streaks. Distant steps read smaller levels. Each pixel's slices are rotated by its place in a 4x4 pattern, so the result is noisy.
3. **Denoise** (`Gtao.slang`): a 5x5 average that covers the 4x4 pattern exactly once, of the neighbours near the pixel's tangent plane. The result is an `R8Unorm` texture (`ViewResources::ambientOcclusion`).
4. **Upsample** (`Gtao.slang`), only at half resolution: see below.

The main pass reads it in the frame set (`g_AmbientOcclusion`, `t7`), at each fragment's own pixel, and combines it with the material's occlusion (see [Ambient occlusion](Lighting.md#ambient-occlusion) in Lighting.md). Transparent draws skip it: `DrawConstants::isTransparent` marks them, since the transmissive ones use the opaque pipelines. `SceneView::isAmbientOcclusionViewEnabled` shows it, as grey, in place of the scene: the tone mapping pass reads it instead of the HDR image.

**Normals from depth.** The horizon search rebuilds each pixel's normal from its neighbours' positions, taking the nearer neighbour on each axis so that a normal at a silhouette stays on its own surface. So the prepass needs no colour output and no material textures beyond the cut-out test. Normal-map detail is lost, which suits AO, a low-frequency effect; the material's occlusion texture covers small creases. If that proves too coarse, the prepass can write normals.

**Spatial noise, not temporal.** There is no temporal anti-aliasing, so no history to average noise over frames. Instead each pixel's slice rotation and step jitter come from a fixed 4x4 pattern, and the denoiser averages one period of it, so every pixel gets 3 × 16 = 48 slice directions. The pattern is not animated: with no temporal filter that would only shimmer. With TAA, the noise could rotate each frame, the slice count drop, and the denoiser lighten, which would also clear the faint grain left at large radii.

**Half resolution.** Ambient occlusion changes slowly across a surface, so it can be worked out for fewer pixels than are drawn. With `SceneView::isAmbientOcclusionHalfResolution`, the horizon search and the denoiser work on the view depth's level 1, a quarter of the pixels, and an upsampler enlarges the result to full size. The search still reaches as far across the image, in as many steps, so it finds the same occluders; only the number of pixels searching falls. Plain bilinear enlarging would smear one surface's occlusion over another at a silhouette, as a halo, so each of the four texels a pixel takes also counts by how near it lies to the pixel's own tangent plane, the test the denoiser uses.

It loses the finest contact shadows, and things a pixel or two wide, which the half-size depth does not hold, get the occlusion of what is behind them. So it is part of the Medium preset, and High keeps full resolution. Along a route through a city scene, at Medium on a 3840x2130 target (drawn at 2560x1420 or so) on an RTX 5090, the ambient occlusion passes took 0.13 ms rather than 0.27 ms. They do not fall to a quarter because the full-size view depth and the upsampler still work on every pixel.

**Settings.** On `SceneView`: `isAmbientOcclusionEnabled`; `isAmbientOcclusionHalfResolution`; `ambientOcclusionRadius` (0.75 m by default: about half a character's height, enough for contact under feet and between limbs without darkening whole rooms); `ambientOcclusionStrength`, from no AO (0) to the computed AO (1), a deliberate departure from ground truth for artistic control; and `isAmbientOcclusionViewEnabled`. The slice and step counts are constants in `Gtao.slang`; a quality setting can come once there is a reason to tune them per view. Like `bloomStrength`, these are per view, so a game's camera gets the defaults; a per-scene or per-camera post-processing component may be wanted once there are more such settings.

**Two shader files.** The depth stages write a 32-bit float texture and the others an 8-bit one, and Vulkan needs a storage texture's format in the shader (`[format(...)]`). Two declarations of the output at the same register in one file would overlap; splitting the stages by what they write keeps each file to one.

**Turned off.** With `SceneView::isAmbientOcclusionEnabled` off, the prepass and all its stages are skipped, and a flag in the frame constants stops the main pass reading the AO texture. The texture is still bound, for the main pass and for tone mapping, so it is moved to `ShaderResource` anyway, as the bloom texture is.

**What it costs.** Per view per frame in flight, at 1920x1080: the view depth with its levels, about 11 MB, and two `R8Unorm` textures, 4 MB, beside the prepass's 8 MB. Five small dispatches: one full-size pass each for the linearisation, the horizon search (24 depth reads per pixel) and the denoiser (25 neighbours), and three smaller ones for the levels. Not measured yet. Computing AO at half resolution and upsampling with a depth-aware filter would roughly quarter the horizon search's cost, at the price of another pass and its own edge artefacts; it can follow if the measured cost asks for it.

### HDR target

The main pass does not draw into the target the caller gives `Render`. It draws into an HDR target of the renderer's own, an `RGBA16Float` texture the same size, in exposed values: radiance times the camera's exposure, near 1 for whatever the camera is set for, but free to go far above it. A full-screen pass (`ToneMap.slang`) then reads each pixel, applies the tone mapper (see [Tone mapping](Lighting.md#tone-mapping)) and writes the result into the caller's target, whose sRGB format encodes it for display. The caller's depth target holds the scene's depth afterwards, as the editor's grid needs: the main pass draws into it, or, with multisampling, resolves its depth into it.

Why a separate target, rather than tone mapping each fragment as it is written:

- **Blending is on light.** A blended surface mixes its light with the light behind it, and only the result is compressed. Tone mapping per fragment blends compressed values, which is wrong wherever a blended surface crosses a highlight.
- **Post-processing needs the light.** Bloom spreads light from bright pixels into their neighbours, which needs to know how bright they are; after tone mapping, a highlight and a white wall are both nearly 1. Automatic exposure measures the scene's brightness, and refraction (OpenPBR's transmission) samples the scene behind a surface (see [Scene colour](#scene-colour)). All of these read the HDR target.

**Format.** `RGBA16Float`, 8 bytes per pixel. Half floats hold up to about 65,000 with 11 bits of precision, ample for pre-exposed values. `R11G11B10Float` would halve the memory and bandwidth, at the cost of alpha, a little precision in blue, and another format in the engine; that is worth revisiting when profiling says bandwidth matters.

**One per view, per frame in flight.** Each view's `ViewResources` holds its own HDR target, made the size of the view's target and made again when that size changes. Views in one frame then never share a texture, so no barriers order one view's tone mapping before the next view's main pass, and an editor's viewports and previews can each be any size. Keeping one per frame in flight, like the view's other resources, means a texture is only replaced or reused once the GPU has finished the frame that last used it, so a resize needs no wait. The cost is memory: at 1920x1080, 16 MB per view per frame in flight, plus about 5.5 MB for the bloom chain and 21 MB for the scene colour chain beside it (see [Bloom](#bloom) and [Scene colour](#scene-colour)). A single texture shared by all views and frames would save that, at the price of the synchronisation above.

**Debug lines after tone mapping.** The skeletons and debug lines are drawn in the tone mapping pass, after the full-screen triangle, so their colors are shown as given rather than passed through the tone mapper. They are drawn without a depth test, so that pass needs no depth target.

### Bloom

Real lenses, and eyes, scatter a little of every point's light over the image around it. Only around light far brighter than its surroundings does that scattered light show, as a glow: the sun, a lamp, a highlight on metal, an emissive panel. Bloom imitates it by mixing a blurred copy of the HDR image into the image, before tone mapping.

**The chain.** A blur wide enough to look like scattering (tens of pixels) would need hundreds of taps per pixel at full resolution. Instead, the renderer follows Jorge Jimenez's downsample and upsample chain ("Next Generation Post Processing in Call of Duty: Advanced Warfare", SIGGRAPH 2014), in `Bloom.slang`:

1. **Down.** The HDR target is halved into mip 0 of the view's bloom texture, then each mip is halved into the next, up to six levels (fewer for small views, stopping before a level is under 8 texels across). Each halving uses a 13-tap filter: thirteen bilinear samples covering 6x6 source texels, read as five overlapping 4x4 boxes, the middle one weighted half and the corners an eighth each. A plain 2x2 box would alias, making bright pixels flicker as they move from box to box.
2. **Fireflies.** The first downsample alone weights each of the five boxes by 1 / (1 + its luminance) (Karis averaging). A lone pixel far brighter than its neighbours, such as a highlight on a bump smaller than a pixel, would otherwise bloom into a blob that blinks as it moves. Later levels no longer have single pixels to worry about, and the weighting darkens small bright features slightly, so it is not used again.
3. **Up.** From the second smallest level upwards, each level adds the level below it, enlarged with a 3x3 tent filter (nine bilinear samples, weights 1-2-1 by 1-2-1). Mip 0 ends up as the sum of every level: a tight bright core from the large levels and a wide faint skirt from the small ones, close to the shape of a real lens's scattering.
4. **Mix.** The tone mapping pass enlarges mip 0 to full size with the same tent, divides it by the number of levels, and interpolates towards it by `SceneView::bloomStrength` (0.04 by default): `lerp(scene, bloom, strength)`.

**No threshold.** Older bloom effects blurred only the pixels above a brightness threshold. That removes light rather than moving it, so the image's total brightness changes with the bloom; it ties the result to the exposure, so a surface starts to glow, or stops, as the exposure changes; and it puts a hard edge into an otherwise smooth effect. Here every pixel blooms by the same fraction. Each level of the chain is a blur, which spreads light without adding or removing any, the bloom image is their average, and the mix is an interpolation, so the total light in the image stays the same whatever the strength. A wall at 0.5 gives up 4% of its light to its neighbours and gets about as much back from them, so nothing visible happens; a highlight at 50 gives a hundred times as much to its surroundings, which shows. Emission needs no special case: it is in the HDR image at its exposed brightness, like any other light.

**Compute, mixed in tone mapping.** The passes are compute shaders. A texture has a storage view and a shader resource view of each single mip level (see "Storage textures and mip levels" in `Texture.h`), so each pass writes one level while reading another, and the upsample reads and writes the same texel to add to it. As full-screen draws they would need a render target view of each mip level, which `Texture` does not make, and additive blending for the upsample. The bloom is mixed in by the tone mapping pass, which already reads every HDR pixel, rather than by a pass of its own, which would read the HDR target and write it back for a single interpolation.

**Barriers.** Within one texture, the level being read is a shader resource and the level being written is in the storage state. Each barrier moves only the level whose role changes (`RenderBloom` in `SceneRenderer.cpp`): going down, the level just written becomes a shader resource for the next pass to read; going up, the level just finished becomes one, and the level about to be added to goes back to storage. A barrier also makes the next pass wait for the writes of the one before. The tone mapping pass reads mip 0 through a view of that level alone, so no view covers a level in another state.

**Per view.** The bloom texture lives in `ViewResources` beside the HDR target, half its size, and is made again with it, for the same reasons (see [HDR target](#hdr-target)). Its descriptor sets (one per downsample and one per upsample, eleven in all) are made once, for the longest chain, and pointed at the new texture after a resize: new ones on every resize would gain nothing, since the old ones could only be reused once no frame in flight uses them, the same wait the textures already need.

**What it costs.** About 5.5 MB per view per frame in flight at 1920x1080 (960x540 `RGBA16Float`, plus a third for the smaller levels). Up to eleven small dispatches: the first downsample reads the full HDR image once, and every later pass touches a quarter of the pixels of the one before, so the chain costs roughly as much as one full-screen pass. The tone mapping pass gains nine bilinear samples of a half-size texture per pixel. With `bloomStrength` 0, the passes are skipped and the bloom texture is not read. These costs have not been measured yet.

**Not shared with refraction.** The downsampled levels are progressively blurred copies of the scene, which is also what rough refraction needs, but bloom's cannot serve it: bloom runs after the blended surfaces, which refraction must come before; its first level is half size and Karis-weighted; and the upsampling adds into the down levels in place. Refraction has a chain of its own (see [Scene colour](#scene-colour)), which reuses bloom's downsampling shader.

**Strength or emission.** Making an emissive surface brighter makes its glow brighter, but also the surface itself, which the tone mapper turns white well before the default strength gives it a wide glow. For a strong glow around a surface that keeps its color, raise the strength instead: about 0.15 to 0.3 looks stylised. Strength applies to the whole image, so it also softens it slightly.

**Settings.** A camera has its own strength (`Camera::BloomStrength`). The editor's viewport has a **Bloom** toggle, which turns bloom off through either camera, and beside it a drop-down with the strength for the editor's camera. The editor remembers both from one run to the next.

### Main pass order

The main pass skips draws whose bounding spheres are outside the camera's frustum, as the depth prepass does. The shadow passes cannot share that list: something behind the camera can still cast a shadow into view.

The opaque draws that are left are drawn nearest first (`SortVisibleOpaqueItems`). The surface shader is by far the most expensive one, and the GPU tests depth before running it, so a pixel already covered by something nearer costs almost nothing. The depth-only passes keep the order that binds the least, by pipeline, mesh and material, since they have little or no shading to save. Nearest first costs more mesh and material binds on the CPU, but still groups pipelines, the most expensive to change, and puts cut-out surfaces last: their shader can discard, which limits how early the GPU can test and write depth.

Draws are sorted by the distance to their centres, which is only approximate: a large mesh, such as a street, may be drawn before something in front of it. That costs time, never correctness. Shading each pixel exactly once would take a depth prepass that the main pass tests against for equality. The existing prepass cannot serve while the main pass is multisampled, because it holds one sample per pixel.

### Plain surfaces

`Model.slang` has two fragment shaders for the main pass, made from one function. `FragmentMain` draws any surface. `PlainFragmentMain` draws those that are not cut-outs and have none of the optional layers (coat, fuzz, anisotropy, thin film, transmission) nor the grid (`GpuMaterial::isPlain`), which most are, to the same result.

`FragmentMain` already branches around the layers a material does not use, but code that never runs still has a cost. A GPU gives a shader registers for its hungriest path, whichever path is taken, and runs a shader that needs many on fewer pixels at a time. And a shader that may `discard` cannot have its depth written before it has run, which makes early depth rejection less effective. The compiled plain shader is a third of the size. On an RTX 5090 it took the opaque pass of a city scene from 0.34 ms to 0.21 ms at High, and from 0.11 ms to 0.07 ms at Low.

It also leaves out spot and point light shadows and the debug views of the cascades and light clusters, so a view that has any of them draws everything with `FragmentMain`. One variant is a deliberate limit: a pipeline for every combination of features would do slightly better, but there would be hundreds to create.

### Scene colour

A transmissive surface (glass, water, OpenPBR's transmission) shows the scene behind it, bent by refraction and blurred by the surface's roughness. While it is drawn, that scene is in the HDR target, which is being rendered into and so cannot be read. The renderer therefore copies it:

1. The main pass ends after the opaque surfaces and the skybox.
2. The HDR target is copied (`CommandList::CopyTexture`) into level 0 of the view's **scene colour** texture, the same size and format.
3. Each further level is downsampled from the one above with `Bloom.slang`'s 13-tap filter, through the same compute pipeline bloom uses for its later levels.
4. A second pass, over the same HDR and depth targets without clearing them, draws the transparent surfaces, blended and transmissive, back to front, with the whole chain bound in the frame set (`g_SceneColor`, `t6`, with a trilinear, clamped sampler, `s2`).

OpenPBR's transmission is built on it: a transmissive pixel projects the point where its refracted ray is taken to leave the object, and reads the level its roughness calls for (see [Transmission](Lighting.md#transmission)).

**Transmissive surfaces.** A material with transmission (`GpuMaterial::isTransmissive`, from `MaterialFeatureTransmission`) goes into the transparent list whatever its alpha mode, so it is drawn after the copy. Its pipeline still follows its alpha mode. A blended one blends by its opacity, as any blended surface does: the shader's color is the surface's whole appearance, reflection plus what is seen through it, and opacity mixes that with what is behind. One that is not blended is drawn with the opaque pipeline, and writes depth. The plan was for transmissive surfaces never to write depth, so that blended surfaces behind them would still show; but a double-sided glass object then draws its far side over its near side wherever the two overlap on screen, since one object is one draw and is not sorted within itself. Writing depth hides the far side, as the Khronos sample viewer does. The cost: a blended surface behind a glass is drawn first, but is not in the copy, so the glass covers it, which the first known limit below already implies.

Transmissive surfaces cast no shadow, being kept out of the opaque list the shadow passes draw. A shadow that blocked all light would make every window black; a coloured, partial one needs shadow maps that store transmittance as well as depth.

**Full size, then halving.** Level 0 is a full-size copy, so that clear glass and still water, the commonest transmissive surfaces, are as sharp as the scene behind them. A half-size first level, as bloom has, would halve the copy's memory and bandwidth but blur every clear pane. Each further level halves the one before, up to eight levels in all (fewer for small views, stopping before a level is under 8 texels across): level 7 blurs over about 128 pixels, which covers frosted glass, and smaller levels would only add a smear of the whole screen. Bloom's first, Karis-weighted downsample is not used: it suppresses single bright pixels, which here would only dim small highlights seen through glass.

**A copy, not a shader.** Level 0 is written by the GPU's copy hardware rather than by a compute shader, so it needs no pipeline or descriptors, and it is the fastest way to duplicate a texture. The levels below need filtering, so they are compute passes.

**Barriers.** The HDR target moves from `ColorAttachment` to `CopySource` for the copy and back for the second pass, which also orders the copy after the opaque drawing and the blended drawing after the copy. Level 0 of the scene colour texture is a `CopyDestination` while copied into; the others are `Storage` while written and become `ShaderResource` one by one, as bloom's do (see `CopySceneColor` in `SceneRenderer.cpp`).

**Opaque draws must not read it.** The frame set is shared by every draw of the main pass, so the copy is bound while the opaque surfaces are drawn, before it holds anything. Both APIs expect a bound texture to be in the state its view was made for, even if no shader reads it, so the whole texture is moved from `Undefined` to `ShaderResource` before the opaque pass. Its contents are then undefined until the copy, and only transparent draws may sample it. A separate descriptor set, bound only for blended draws, would enforce that, at the cost of a second pipeline layout for the blended pipelines and materials' sets that work with both; a rule stated in the shader (only a material with transmission reads it) is enough while one shading path reads it.

**Skipped without transmissive surfaces.** A view with no transmissive draws in sight skips the copy, the chain and the split, and draws in one pass: nothing would read the copy. Surfaces that are only blended, such as plain glass, do not need it, since the blending hardware combines them with what is already in the target. Its scene colour texture is still moved to `ShaderResource`, as above.

**Known limits.** These follow from copying once, before the transparent surfaces, and are shared by every renderer that refracts this way:

- A transmissive surface sees only opaque surfaces and the sky behind it, not other blended surfaces: a glass behind a glass shows nothing of the first, and particles behind water vanish when seen through it. Copying again between blended surfaces would fix it, at one copy per layer.
- What is off screen cannot be seen through it. A refracted ray that leaves the screen reads the edge of the image (the sampler clamps), which shows as stretched pixels near the borders.
- What is in front of the transmissive surface is in the copy too, and strong refraction can pull it in, so a nearby object seems to appear inside the glass. Comparing the depth at the sampled position with the surface's would reject those samples, but the depth buffer is not copied yet.

**What it costs.** Per view per frame in flight: at 1920x1080, a full-size `RGBA16Float` level (16 MB) and a third as much again for the smaller levels, about 21 MB in all, and seven downsampling descriptor sets. Per frame, with transmissive surfaces: one full-size copy, the downsampling passes (about a third of a full-screen pass, like bloom's chain), an extra render pass, and a handful of barriers. Without them: one barrier. None of this has been measured yet.

### Multisampling and alpha to coverage

A view can ask for several samples per pixel: `SceneView::sampleCount`, 1, 2, 4 or 8, 4 by default. The editor's viewport has a menu for it.

**Multisampling.** A multisampled target stores several samples per pixel at different positions inside it. The rasteriser tests coverage and depth at each sample, but the fragment shader runs once per pixel and its result goes to every sample the triangle covers. A pixel that a triangle's edge crosses ends up with some samples of the triangle and some of what is behind, and averaging them (the *resolve*) gives the edge a ramp instead of a staircase. The cost is memory and bandwidth for the extra samples, not shading: unlike supersampling, a 4x image is shaded about as often as a 1x one.

**Where the samples live.** Only the main pass is multisampled. Each view gets a multisampled `RGBA16Float` colour target and a multisampled depth target of its own, in its `ViewResources`, and each part of the main pass resolves them as it ends (`RenderPassSettings::colorResolveTarget` and `depthResolveTarget`, which NRI turns into the render pass's own resolve, done while the samples are still on chip):

- the colour, averaged, into the HDR target, at the end of each part. After the opaque part it is what the scene colour copy reads, after the transparent part what bloom and tone mapping read;
- the depth, at the end of the last part, into the caller's depth target. Averaging depths would make depths no surface has, so one sample is chosen: sample 0 on Vulkan, the nearest (`Max`, under reversed-Z) on D3D12, which does not offer sample 0 (`GraphicsDevice::GetDepthResolveOp`).

So everything after the main pass, the scene colour chain, bloom, tone mapping, and the editor's grid, outline and picking, sees ordinary single-sampled images and needed no change. The shadow maps and the entity id passes stay single-sampled: a shadow map is filtered as it is read, and an id cannot be averaged.

**The alternatives.** Post-process anti-aliasing (FXAA, SMAA) costs less memory but blurs texture detail and cannot recover detail smaller than a pixel. Temporal anti-aliasing handles every kind of aliasing, shading included, but needs motion vectors, a history buffer and care against ghosting, and blurs the image in motion. MSAA is simple, exact for geometry, and is what makes alpha to coverage possible, so it came first; a temporal method may join it later, for specular aliasing.

**Alpha to coverage.** Cut-out (alpha-tested, `AlphaMode::Mask`) materials, such as leaves, grass, fences and fur cards, are drawn opaque where their alpha is above a cutoff and discarded below it. With one sample, each pixel is all in or all out, so the outline of every leaf or tuft is a hard, shimmering staircase, however finely the texture draws it. Blending would soften it, but blended surfaces must be sorted back to front and cannot write depth, and a cut-out mesh usually overlaps itself: a fur-covered body drawn as one blended mesh shows its far side through its near side.

Alpha to coverage, a fixed-function stage enabled per pipeline (`GraphicsPipelineSettings::isAlphaToCoverageEnabled`), turns the fragment's output alpha into a sample mask: at alpha 0.5, about half of the pixel's samples are covered. Only covered samples take the colour and the depth, so the surface still writes depth, needs no sorting, and is resolved into a soft edge like any triangle's. When a view is multisampled, cut-out materials are drawn with their own pipelines, which enable it (`SurfaceKind::AlphaToCoverage` in `SceneRenderer.cpp`), and `Model.slang` outputs a coverage alpha instead of discarding. With one sample, they are drawn as before.

**Sharpening the alpha.** Passing the texture's alpha straight to coverage makes cut-outs look washed out: a fringe of texels at alpha 0.3, which alpha testing would cut away, becomes 30% coverage, a faint halo. Ben Golus's sharpening ("Anti-aliased Alpha Test: The Esoteric Alpha To Coverage", 2017) keeps alpha testing's outline and anti-aliases only the step at it:

```
coverage = saturate((alpha - cutoff) / max(fwidth(alpha), 1e-4) + 0.5)
```

`fwidth(alpha)` is how much alpha changes from one pixel to the next, so the result is the distance from the cutoff measured in pixels. It is 0.5 exactly on the cutoff, where alpha testing would draw the edge, and reaches 0 or 1 within about half a pixel either side, so the edge becomes a ramp one pixel wide however much the texture is magnified or minified. Fragments whose coverage is 0 are still discarded, before any lighting is spent on them. (Golus also scales alpha by mip level, since mipmapping averages a cut-out's alpha towards the background and thins distant foliage; that is not done here yet.)

**What it costs.** Memory: sample count times 12 bytes per pixel (8 of colour, 4 of depth) per view per frame in flight, about 100 MB at 4 samples for a 1920 x 1080 view, which is why 4 is the default rather than 8. Bandwidth: the main pass writes, and the resolves read, that many samples. Shading is about the same, except along edges, where a pixel may be shaded once for each triangle that covers part of it. Pipelines: each sample count has its own surface and skybox pipelines, made when a view first uses it.

## Entity ids

`RenderEntityIds` is a separate pass, for picking: it draws each pixel's entity (its handle plus one, 0 for nothing) into an `R32Uint` target, within a scissor rectangle, typically a single pixel. It gathers draws itself rather than reusing the last `Render`'s, so it can be called on its own, and shares the shadow pass's vertex shader and layout. The draw constants carry the entity id for it; the other passes ignore it. See [Editor](Editor.md#picking) for how the editor uses it.

`RenderEntityMask` is the same pass over the whole target, drawing only the meshes of a given list of entities. With nothing else drawn, the result is the entities' full silhouette, and the editor outlines it to show the selection (see [Editor](Editor.md#the-selection-outline)).

## Camera and exposure

The renderer is given a `SceneView` with each `Render` call; it does not look for a camera in the scene. Which camera to render is the caller's choice: a game renders the scene's active `Camera` entity, while the editor usually renders from a camera of its own that is not part of the scene at all, and the clip viewer from another. Keeping the choice out of the renderer means none of these needs a special case in it.

A game's camera is a `Camera` component (`Scene/Components/Camera.h`): field of view, near distance, exposure, and whether it is the scene's primary camera, placed by its entity's world transform like a light. Being an entity, a camera can be parented to a character or attached to a joint with a `Socket`, and follows it with no code of its own. `CreateSceneView` turns a camera into a `SceneView`. The view matrix is the inverse of the entity's world transform with its axes normalised, so a scaled camera entity sees the same as an unscaled one. It touches no GPU, so the game's view can be worked out, and is tested, headlessly.

### Choosing the camera

A scene starts out seen through its primary camera: the one marked `IsPrimary`, or the only camera if there is just one (`FindPrimaryCamera`; ties go to the lowest entity handle, so the choice is stable, and the editor warns about them). At runtime, `CameraSystem` (`Scene/CameraSystem.h`) decides: anything that wants the view for a while, a cutscene, a vehicle or a death camera, `Push`es its camera and `Remove`s it when done, and the active camera is the most recently pushed one still pushed, or the primary camera when none is.

The alternatives were considered and rejected. With **priorities**, a system raising its camera above the others would need to know what numbers the other systems use, which means a project-wide table of priority bands, or systems knowing about each other. With a single **active flag**, a system switching to its camera must remember which one was active before, to switch back, and two overlapping switches undo each other. A stack needs neither: each system knows only its own camera.

Cameras are removed by entity rather than popped, because requests do not end in the order they began. A player who enters a vehicle (push), sees a cutscene start (push), and leaves the vehicle during it, removes the vehicle's camera from under the cutscene's, and the cutscene keeps the view; a pop would have removed the cutscene's camera instead. The stack is runtime state, not part of the scene: it is not saved, so no scene loads part way through a cutscene, and the editor clears it when play stops, since restoring the scene's entities would not touch it. Destroyed entities, or ones that lost their `Camera`, are passed over until removed.

Only perspective cameras exist. Shadow cascades, picking and the editor's grid all assume a perspective frustum, so an orthographic camera is left until a game needs one.

`SceneView` carries an EV100, not an exposure scale. The renderer converts it with `ComputeExposure`. *Choosing* the EV100 is a policy decision: ModelViewer meters the scene's brightest light once at load time, a game might fix it per level. Automatic exposure is the one exception, since it measures the image the renderer draws: the renderer records the measurement, but the state it adapts with, from frame to frame, is an `AutoExposure` the caller owns and passes in the view (see [Automatic exposure](Lighting.md#automatic-exposure)), so the renderer still keeps nothing about a view between frames. The same goes for the default sun: ModelViewer adds a `Light` entity when a model has none, rather than the renderer inventing light that is not in the scene.

## Sky light

The light surrounding the scene is part of the scene: an entity with a `SkyLight` component, saved with the scene like its lights. It names an `EnvironmentAsset` (an HDR panorama, see [AssetSystem.md](AssetSystem.md)) or has none, for a sky of its type: a simple gradient in two colors, or an atmosphere lit by the scene's brightest directional light (see [Lighting.md](Lighting.md#atmosphere)). It sets the intensity, the luminance of a value of 1, which the atmosphere ignores, its brightness coming from its sun. The entity's world rotation turns the environment, which is how a panorama's sun is lined up with the scene's sun; its position and scale mean nothing for something infinitely far away. A scene has one sky light. Several is reported once, and one of them is used; none means the component's defaults, a clear sky to suit a 100,000 lux sun.

**The name.** `SkyLight` is Unreal's name for the same thing: a light whose source is the sky, placed like the scene's other lights. The component was first called `Environment`, which was vague and in C# clashed with `System.Environment`. `EnvironmentLight` was considered, but the environment it lights from is the panorama asset (`EnvironmentAsset`) and its prepared maps (`EnvironmentMaps`), which keep their names. `WorldEnvironment` (roughly Godot's) was rejected because it invites the component to collect scene-wide render settings, such as fog, exposure and tone mapping, which have their own owners. Scenes saved before the rename still load (see [SceneSerialization.md](SceneSerialization.md#renaming-a-component)).

An earlier version had the program hand the renderer an environment (`SetEnvironment`), so it was not saved with scenes and each program chose it its own way. Making it a component treats the sky like everything else a scene contains: saved, undone, edited in the properties panel and picked from the project's assets, with no special path in the editor. A scene-wide settings block was the other option. It suits something there is always exactly one of, but would need its own saving, undo and editing, and has no transform to turn the sky with.

Each `Render` finds the environment and prepares its maps (`EnvironmentMaps`, see [Lighting.md](Lighting.md#precomputation)) if they are not ready. Preparing takes a few milliseconds of GPU time, so it happens only when the environment itself changes: once per panorama, which is then kept until the renderer's assets are released, and for the simple sky whenever its colors change. Rotation and intensity are applied as the scene is shaded (`worldToEnvironment` and `environmentIntensity` in the frame constants, and the skybox's matrix and scale), so turning or brightening an environment costs nothing. A panorama still loading, or one that failed to load, is replaced by the simple sky in the component's colors, so the scene is always lit. `LoadAssets` waits for the panorama to load, so an opened scene does not start with the wrong sky.

For an atmosphere, `BeginFrame` also finds the sun and, if it or the atmosphere's settings changed, records the passes that make the atmosphere's tables and then its environment maps, before any view is drawn (see [Lighting.md](Lighting.md#lighting-surfaces)). It also computes the fraction of the sun's light that crosses the atmosphere to the viewer, and each view's `Render` multiplies that light's intensity by it when gathering the lights, so the sun lights surfaces as dimmed and reddened as it looks (see [Lighting.md](Lighting.md#the-suns-light-on-surfaces)). Its maps are made the first time a scene has an atmosphere, and kept, like the simple sky's. Each view's skybox then draws with the atmosphere's pipeline instead of the cube's. The two skybox pipelines share one layout, so one descriptor set points at both the environment cube and the atmosphere's tables, which always exist so that the set is always valid.

When the maps to use change, the renderer waits for the GPU to go idle before pointing its descriptor sets at them, since frames in flight may still be reading the old ones. That happens only when an environment finishes loading or another is chosen, so waiting is simpler than keeping descriptor sets per environment.

ModelViewer adds the environment entity after loading the model's assets, because the simple sky's intensity is chosen from the scene's lights and bounds, which need the meshes uploaded first. A panorama given with `--environment` is added to the asset manager directly (`AssetManager::Add`), as the model's parts are.

### Render scale

A view can be drawn smaller than its target and enlarged: `SceneView::renderScale`, a fraction of the width and height, 1 by default. At 0.65 there are 42% as many pixels to shade, so it is the strongest single setting on a GPU limited by its pixels, as integrated ones are. The depth prepass, ambient occlusion, the main pass and bloom all work at the smaller size. Tone mapping, which already reads every pixel of the HDR target, enlarges it as it goes, so there is no extra pass. Lines, and the game's UI, are drawn after it, at full size, and stay sharp.

**Why Catmull-Rom.** Bilinear filtering only averages, and looks soft. A Catmull-Rom filter weights the texels further out slightly negatively, which keeps edges crisper, for five lookups a pixel (`SampleSceneScaled` in `ToneMap.slang`). Negative weights overshoot beside strong edges, so the result is kept within the range of the texels read. Filters that adapt to edges (such as FSR 1) are sharper still, but longer. Temporal upscalers (FSR 2 and later, XeSS, DLSS) gain real detail from earlier frames, but need motion vectors, which the renderer does not have yet. At scale 1 each pixel is read as it is, so the image is unchanged.

**Depth.** The caller's depth target is of another size, so it is left alone. The view uses a depth texture of its own instead. An editor that draws a grid or an outline against the scene's depth must therefore keep the scale at 1, as Pikzel's does.

**A limit.** A fraction alone lets the cost grow with the display: 65% of a 4K screen is still 2496x1404. `SceneView::maxRenderHeight` caps the rows of pixels drawn, lowering the scale further when the target is too high for it (`GetRenderScale`). 0, the default, is no limit.

### Quality presets

`RenderQuality` (`Renderer/RenderQuality.h`) is one choice that stands for several settings, for a game's settings menu:

| | Low | Medium | High |
|---|---|---|---|
| `renderScale` | 0.65 | 0.8 | 1 |
| `maxRenderHeight` | 800 | 1440 | none |
| `sampleCount` | 2 | 2 | 4 |
| Ambient occlusion, with its depth prepass | off | half resolution | on |
| Shadow cascades | 3 | 4 | 4 |
| Shadow map size | 1024 | 1536 | 2048 |
| Shadow distance | 100 m | none | none |
| Shadow filter | 4 lookups | 9 | 9 |
| Bloom's last enlargement | 1 lookup | 9 | 9 |
| Texture anisotropy | 2 | 4 | 16 |

High is the renderer's defaults, which a test holds it to, so adding or changing the others never changes how a game looks at its best. `ApplyRenderQuality` sets the view's part. The shadow map's size is the renderer's (`SceneRenderer::SetShadowMapSize`), because every view shares the map; changing it waits for the GPU and makes the map again, which also saves memory. The textures' anisotropy is the renderer's too (`SceneRenderer::SetTextureAnisotropy`), because every view shares the materials and their sampler.

**Anisotropy.** A floor seen at a slant is squashed on screen in one direction. Anisotropic filtering takes several lookups along that direction, up to its limit, where ordinary filtering would blur. It applies to every texture a material reads, so it multiplies the texture work on exactly the surfaces, floors and long walls, that fill most of a street scene.

**Bloom's enlargement and tone mapping** run at the target's full size whatever the render scale, so their lookups count for more the lower the scale is. The bloom image is already blurred, so one bilinear lookup in place of the tent filter is hard to see.

`ChooseRenderQuality` picks the preset to start with: Low on an integrated GPU, High otherwise. That is a guess from the kind of GPU, made without measuring anything, so a game should let the player change it (`Application.RenderQuality`; see [Render quality](Scripting.md#render-quality)). Only the player uses the presets. The editor's viewport has settings of its own.

With fewer than four cascades, the shader still chooses among four: the last one in use is given an end too far away to be reached, so nothing selects those after it.

**What they save.** All GPU passes of one fixed view of a city scene, at 2880x1620 on an RTX 5090: 1.55 ms at High, 1.18 ms at Medium and 0.56 ms at Low. Dropping ambient occlusion and its prepass saves the most (0.69 ms), then the smaller main pass (0.37 ms to 0.18 ms). The cascades hardly change with their size (0.37 ms at High and Medium), as their cost is mostly vertices; the one fewer at Low is what brings them to 0.29 ms. Those figures are from before the height limit, the anisotropy and the bloom lookup were part of the presets. Adding them, on another view of the same scene, took Low from 0.59 ms to 0.38 ms at 3840x2130, mostly by the height limit, but only from 0.36 ms to 0.34 ms at 1920x1200, where the limit does nothing and the cascades (0.16 ms) are the largest part. [Levels of detail](#levels-of-detail) and the shadow distance then took Low from 0.31 ms to 0.21 ms at 1920x1200 (the cascades from 0.15 ms to 0.06 ms), and High from 0.86 ms to 0.76 ms. Those figures are all from before [plain surfaces](#plain-surfaces) had a shader of their own.

**On an integrated GPU** the time divides differently. The same scene in motion on an Intel Iris Xe (a 13th generation laptop processor), at Low and 1920x1080, took about 18 ms: 11.5 ms for the opaque pass, 3.9 ms for the cascades, 1.2 ms for the transparent pass, and under 1 ms for each of the others. Drawing at a scale of 0.2 took the opaque pass to 2.1 ms and left the cascades as they were: shading pixels is what costs there, not vertices. That is why plain surfaces have their own shader. With it, a frame took 7.7 ms: 3.3 ms for the opaque pass, 2.7 ms for the cascades and 0.7 ms for tone mapping. Lowering Low's scale further, from 0.65 to 0.55, saved only another 0.3 ms, not worth the softer image.

Those were measured with v-sync off. With it on, the new version runs at 60 frames a second on a 60 Hz display, and its GPU times read higher, because this GPU lowers its clock when it has time to spare: up to 17 ms on a display running at 30 Hz. Compare GPU times on such a device with v-sync off.

## Levels of detail

Importing a model makes simpler versions of its larger submeshes (see [AssetSystem.md](AssetSystem.md#levels-of-detail)), each with the distance its surface may be out by. Every frame the renderer chooses one for each object (`SelectLod`, `Renderer/LevelOfDetail.h`): the simplest whose error is too small to notice.

- **The camera's passes** allow an error of `SceneView::lodPixelError` pixels, 1 by default, at the nearest point of the object's bounding box. The depth prepass and the main pass choose the same level, so ambient occlusion matches what is drawn.
- **Shadow cascades** allow a quarter of one of the cascade's texels. They use a second chain of levels that keeps only the shape, since a depth map has no use for normals or texture coordinates, except for cut-out materials, whose holes need the latter.
- **Local lights' shadow maps and the entity id pass** draw every mesh in full. Few objects are near enough to a local light to matter.

There is no preset for the error. A lower preset draws fewer pixels, each covering more of the world, so it already gets simpler levels; allowing 2 pixels at Low visibly damaged distant windows and cornices.

In a view of a city scene at 1920x1200, the main pass went from 793,000 triangles to 465,000 at Low and 533,000 at High. The cascades went from 3.1 million to 1.1 million at Low and from 4.0 million to 2.2 million at High. An error is an estimate, not a bound: meshoptimizer averages it over the area around each vertex, so small features can move further than it says. Levels change without a fade.

## Skinned meshes

A mesh asset with a skin is drawn posed by the nearest `SkeletonPose` at or above its entity that holds a pose of its skeleton (see [Animation.md](Animation.md)). Each `Render` first skins every such mesh instance in a compute pass (`Skinning.slang`), then draws it like any other mesh, from the skinned vertices:

- On the CPU, each instance's joint matrices (inverse bind × the joint's transform in the pose) are written one after another into the frame's joint buffer.
- One dispatch per instance reads the mesh's vertices and its joints and weights, blends each vertex's joint matrices, and writes the result into the frame's skinned vertex buffer, each instance into a range of its own. A buffer barrier then makes the writes visible to the draws.
- Every pass (shadows, main, entity ids) draws the instance from that buffer, with its range's start added to each submesh's base vertex. The vertices are in the skeleton's model space, the space of the entity the skeleton hangs from (the `SkeletonPose`'s), so they are drawn with that entity's world transform; the mesh entity's own transform plays no part.
- The bounds come from the pose too: at upload, each joint gets the box around the vertices it moves, in its own space, and each frame those boxes are moved with their joints. That is exact enough for culling and shadow fitting without touching the vertices on the CPU.

The joint and skinned vertex buffers are kept once per frame in flight, made when first needed and replaced by bigger ones when the scene outgrows them. Since everything the skinning pass binds changes with each instance, it is bound directly to the pipeline as **root descriptors** (push descriptors on Vulkan) and push constants rather than descriptor sets, which cannot be freed one at a time (see `RootDescriptor` in `Pipeline.h`). The mesh's own vertex buffer doubles as a structured buffer for the pass to read.

Skinning in a compute pass rather than in the vertex shader skins each vertex once per frame rather than once per pass, gives every pass ordinary vertices, and leaves skinned positions where ray tracing and motion vectors will want them (see the brief, `docs/AnimationBrief.md`).

`SceneView::isSkeletonViewEnabled` draws every posed skeleton over the scene: each bone as a line to its parent, and each joint's axes (x red, y green, z blue) scaled by its length, through a lines pipeline with depth testing off (`Lines.slang`). `SceneView::debugLines` adds lines of a tool's own (`DebugLine`, world space, with a color), drawn the same way: the editor draws IK chains and their targets with them (see [IK.md](IK.md#debugging)).

## Not yet

- **Instancing and GPU-driven rendering.** Each submesh is one draw call. Instanced draws for repeated meshes, and later GPU culling and indirect draws, come when draw counts call for them.
- **Shadow caching** for static lights and geometry, as described above.
- **Unloading unused assets.** GPU copies stay until `ReleaseAssets` or `InvalidateAssets`. Evicting what no scene has drawn for a while comes with large, streamed worlds.
- **Asynchronous upload** through a staging ring and the transfer queue, as described above.
- **Skinning on the GPU end to end.** Joint matrices are made on the CPU and uploaded each frame. With many characters, the model-space poses could go up instead and the matrices be made by a compute pass; and skinned instances could be drawn with one dispatch rather than one each.
- **Shell fur.** Draw a mesh N times (16 to 64 shells), each pushed out along a smoothed normal, with a per-texel noise cutoff that thins towards the tip to form strands (`h²` offset for gravity, wind and bone motion). It needs UVs, or noise on bind-pose position for meshes without good ones. The fur mask (where fur grows, and how long) would be baked per vertex by the asset compiler from signals that need no authoring: only mesh islands near the size of the largest (dropping eyeballs, whisker cards, teeth), smooth areas of the roughness map (nose, pads, claws), per-material flags, and optionally bone weights, with a painted override texture. Shells come after skinning, so they use the skinned vertices. Prototyped in a browser on the cat sample, where this mask cleaned up eyes, nose and whiskers.
