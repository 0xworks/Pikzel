# Scene Renderer

This document describes how a `Scene` is drawn: how meshes are uploaded and named, what the renderer reads from the scene each frame, and the passes it records. [Lighting](Lighting.md) covers the shading, the lights and the shadow techniques themselves; [Renderer](Renderer.md) covers the GPU layer underneath. `ModelViewer` is the example that uses it.

## Pieces

| Type / function | Header | Responsibility |
|---|---|---|
| `SceneRenderer` | `Renderer/SceneRenderer.h` | Uploads models, and draws a scene each frame. |
| `SceneView` | `Renderer/SceneRenderer.h` | The camera and exposure for one `Render` call. |
| `MeshHandle`, `MeshInstance` | `Scene/Components/MeshInstance.h` | Names an uploaded mesh; places it in the scene. |
| `RenderModel`, `GpuMaterial`, `GpuMesh`, `UploadModel`, `CreateMaterials` | `Renderer/RenderModel.h` | **Internal.** The GPU side of an imported model. |
| `GpuLight`, `ToGpuLight` | `Renderer/GpuLight.h` | A `Light` component and world transform, converted to what the shader reads. |
| `ComputeExposure` | `Renderer/Exposure.h` | Camera exposure from an EV100. |
| `Environment` | `Renderer/Environment.h` | The light around the scene, prepared for image-based lighting. |
| `Model.slang`, `Pbr.slang`, `Skybox.slang`, `Ibl.slang` | `Renderer/Shaders/` | The shaders. Built with the engine library, into the `Shaders` folder every executable shares. |

## Data flow

```
ModelData ──AddModel──► SceneRenderer: models, materials, meshes   (GPU, owned by the renderer)
    │                        ▲ MeshHandle indexes the mesh table
    └──InstantiateModel──► Scene: entities with Transform, MeshInstance{MeshHandle}, Light
                               │
           each frame:  UpdateWorldTransforms, then Render(scene, view, frame)
                               │ reads only: Each<const MeshInstance, const WorldTransform>
                               │             Each<const Light, const WorldTransform>
                               ▼
                         draw list, lights, shadow passes ──► Frame's command list
```

A program using it:

```cpp
Pikzel::SceneRenderer renderer(device, swapChain);
const std::vector<Pikzel::MeshHandle> meshes = renderer.AddModel(model);
Pikzel::InstantiateModel(scene, model, modelPath, meshes);
renderer.SetEnvironment(Pikzel::Environment(device, panorama));

// Each frame:
scene.UpdateWorldTransforms();
renderer.Render(scene, {.viewMatrix = view, .position = eye, .forward = forward, .ev100 = ev100}, *frame);
```

## Mesh handles

The scene must not depend on the renderer: it has to work headlessly, in tools and on servers with no GPU. So a `MeshInstance` cannot hold a pointer to a GPU buffer. It holds a `MeshHandle`, a 32-bit index that the scene stores and copies without knowing what it means. Only the renderer looks inside.

A `MeshInstance` also holds a `MeshSource`, the model file and mesh index it came from, which is what saved scenes record (see [SceneSerialization.md](SceneSerialization.md#meshes-before-the-resource-manager)). A scene that has just been loaded has sources but null handles, until its owner uploads the models and fills them in. The renderer skips instances whose handle is null.

The handle is an index into the renderer's mesh table, with no version. Meshes are never unloaded yet, so an index cannot outlive its mesh. When the resource manager arrives and meshes can be unloaded, the handle will gain a version, as `Entity` has, so that a stale handle is caught rather than silently drawing whatever mesh reused the slot. Adding the version now would be code with nothing to test it.

### Why the renderer owns the meshes

A separate mesh store, independent of the renderer, sounds cleaner. But a material's descriptor set is created for a particular pipeline layout (`DescriptorSet(device, pipeline, setIndex)`), and the pipelines belong to the renderer. A separate store would need the renderer's pipeline handed to it, which ties the two together anyway, so the renderer owns its meshes and materials directly. The upload code still lives in its own file (`RenderModel.cpp`) so that `SceneRenderer.cpp` is about drawing.

`AddModel` keeps three tables:

- **Models**: each model's vertex buffer, index buffer and textures. One buffer pair per model means geometry is bound once per model, not once per submesh.
- **Materials**: shared by all models. A model's materials are appended, followed by its own copy of glTF's default material, and its submeshes' material indices are offset to match.
- **Meshes**: what handles index. Each records its model and its submeshes as ranges of that model's buffers.

## Each frame

`Render` reads the scene and keeps nothing from it between frames. Whatever moved, appeared or disappeared since the last frame is simply drawn as it is now, so there is no retained copy of the scene to keep in step, and no change notifications to subscribe to.

1. **Gather draws.** Every entity with a `MeshInstance` and `WorldTransform` contributes one draw per submesh, with its model matrix and normal matrix (the inverse transpose of the 3x3 part). Transforms with a zero determinant (hidden) are skipped, and negative ones (mirrored) swap the culled face. Each draw's world-space bounding sphere is computed for sorting and culling, and the box around all of them becomes the scene's bounds for the frame. Draws are split into opaque and blended; opaque ones are sorted by pipeline, model and material so each is bound as few times as possible, and blended ones back to front.
2. **Gather lights.** Every entity with a `Light` and `WorldTransform` becomes a `GpuLight`, up to 16 (the fixed array in the frame constants).
3. **Choose shadow casters.** The brightest directional light gets cascaded shadows; the brightest four spot and four point lights get shadow maps.
4. **Shadow passes**, then the **main pass**: opaque surfaces, the skybox, blended surfaces.

The draw lists are member vectors, cleared and refilled each frame, so their memory is reused rather than reallocated.

### What the frame costs

Gathering draws visits every mesh entity and does a few matrix operations per entity and a box transform per submesh: small next to recording the draws themselves, at least until scenes reach many thousands of draws. When they do, the gather is the natural thing to run on the job system, since the `Each<const ...>` queries already declare that it only reads.

Sorting the opaque list every frame is wasted work in a static scene. It is kept because it is simple and cheap at this scale; a persistent draw list updated from changes would need the scene to report changes, which it deliberately does not.

### Local shadow maps

Spot and point light shadow maps used to be rendered once at load time, since nothing moved. Now that anything in the scene can move, they are rendered every frame, like the cascades. That is up to 4 spot passes and 24 point light cube faces each frame. Culling keeps most of them cheap: a cube face sees only a sixth of the space around its light, and casters beyond a light's range are skipped.

The alternatives need information the renderer does not have. Caching the maps of static lights needs to know which lights and objects are static; updating a few lights per frame needs to know which are stale. Both are worth doing when scenes have many shadowed lights, and both should start from profiling.

The shadow map textures are created at their largest (4 spot layers, 4 cubes: 16 MB and 24 MB of 32-bit depth), so the number of shadowed lights can change from frame to frame. Every layer is cleared when the renderer is created (D3D12 does not allow a depth texture to be sampled before it has been cleared; see [Renderer](Renderer.md#depth-only-passes-and-sampled-depth)). Layers that no light uses this frame keep whatever they last held, which is harmless: no light's `shadowIndex` refers to them.

## Entity ids

`RenderEntityIds` is a separate pass, for picking: it draws each pixel's entity (its handle plus one, 0 for nothing) into an `R32Uint` target, within a scissor rectangle, typically a single pixel. It gathers draws itself rather than reusing the last `Render`'s, so it can be called on its own, and shares the shadow pass's vertex shader and layout. The draw constants carry the entity id for it; the other passes ignore it. See [Editor](Editor.md#picking) for how the editor uses it.

`RenderEntityMask` is the same pass over the whole target, drawing only the meshes of a given list of entities. With nothing else drawn, the result is the entities' full silhouette, and the editor outlines it to show the selection (see [Editor](Editor.md#the-selection-outline)).

## Camera and exposure

The camera is a `SceneView` passed to `Render`, not an entity in the scene. A camera component makes sense once there is an editor with several viewports, or a game that switches between cameras; until then, an argument is the simplest thing that works and keeps the choice of camera visibly in the caller's hands.

`SceneView` carries an EV100, not an exposure scale. The renderer converts it with `ComputeExposure`. *Choosing* the EV100 is a policy decision: ModelViewer meters the scene's brightest light once at load time, a game might fix it per level, and automatic exposure would measure the rendered image. None of these belong in the renderer, so it only takes the result. The same goes for the default sun: ModelViewer adds a `Light` entity when a model has none, rather than the renderer inventing light that is not in the scene.

## Environment

`SetEnvironment` replaces the light surrounding the scene. It must be called before the first `Render`, and may be called again later. It waits for the GPU to go idle before rebinding the environment textures, since frames in flight may still be reading the old ones; that makes it a load-time operation, not something to do every frame.

ModelViewer sets the environment after instantiating the model, because the default sky's brightness is chosen from the scene's lights and bounds, which need the meshes uploaded first. That ordering is why the environment is not a constructor argument.

## Not yet

- **Skinned meshes.** The next step for animation: a skinned `MeshInstance` variant, joint matrices per entity, and a skinning vertex shader or compute pass.
- **More lights.** The fixed array of 16 lights and the per-pixel loop over all of them suit small scenes. Many lights need a structured buffer and tiled or clustered culling.
- **Instancing and GPU-driven rendering.** Each submesh is one draw call. Instanced draws for repeated meshes, and later GPU culling and indirect draws, come when draw counts call for them.
- **Shadow caching** for static lights and geometry, as described above.
- **Resource lifetime.** Nothing is unloaded. The resource manager will add reference counting or explicit unloading, versioned handles, and asynchronous upload.
