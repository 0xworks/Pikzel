# Limitations

What Pikzel cannot do today, so that you can tell whether it suits your project before you start. This page covers the limits a game is most likely to run into; each subsystem's own document has the details, and the reasons. For what is planned, see the [project status](DesignGoals.md#project-status).

## The project

- **There is no stable release.** APIs and file formats can still change.
- **It is developed by one person.** There is no guaranteed support (see [CONTRIBUTING.md](../CONTRIBUTING.md)).

## Not started

- **Particles**
- **Networking and multiplayer**
- **2D games:** there are no sprites, tile maps or 2D physics.
- **Terrain, water and foliage tools**
- **Streaming large worlds:** a scene is loaded as a whole.

## Platforms and hardware

- **Windows and Linux only.** There are no macOS, mobile, console or web versions ([Mobile.md](Mobile.md) has what a mobile port would need). Development is on Windows; Linux is built and tested automatically, but used less.
- **A GPU with Vulkan support is needed.** D3D12 is optional, on Windows, and is not covered by the automatic builds.
- **Few GPUs have been tested.** The performance figures in these docs come from an NVIDIA RTX 5090 and an Intel Iris Xe. AMD GPUs have not been tested.
- **SDR output only.** Scenes are lit in HDR, but there is no output to HDR displays.

## Rendering

| Limit | Today |
|---|---|
| Spot and point lights | No fixed limit, but lights with no range cost every pixel |
| Spot and point lights casting shadows at once | 4 spot and 4 point, chosen by their effect on the image |
| Directional lights casting shadows | 1, the brightest |
| Shadow cascades | 4 |

- **No instancing.** Each submesh is a draw call of its own, so scenes with thousands of small objects are limited by the CPU.
- **No ray tracing, temporal upscaling or global illumination.** Indirect light comes from the sky or an environment map, with ambient occlusion.
- **No local reflections.** Reflections show the sky or environment map, not the room an object is in.
- **No subsurface scattering, decals or volumetric fog.**
- **GPU memory is freed only when the scene changes.** Nothing is unloaded while a scene runs.

See [SceneRenderer.md](SceneRenderer.md#not-yet), [Lighting.md](Lighting.md#not-yet-done) and [Renderer.md](Renderer.md#current-limitations-and-next-steps).

## Animation and IK

- **No morph targets** (blend shapes), so no facial animation that relies on them.
- **Four joints per vertex.** Any more in a model are ignored, with a warning.
- **Only skeletons are animated by clips.** An animated door or prop needs a skeleton, or a script to move it.
- **Clips are not compressed**, so a large library takes more memory than in engines that compress theirs.
- **Skinned meshes have no levels of detail.**
- **Retargeting matches joints by name, and expects similar rest poses.** A skeleton with unusual names cannot be corrected by hand yet, and a T-pose clip on an A-pose character holds its arms too low.
- **No motion matching or full-body IK.**

See [Animation.md](Animation.md#not-yet) and [IK.md](IK.md#not-yet).

## Physics

- **Triangle mesh colliders are for static bodies only.** A moving object needs a convex hull or a simple shape, and a concave model is not split into several hulls for you.
- **Up to 32 collision layers.**
- **Ragdolls are fitted automatically only for humanoids.** Others are made by hand.
- **Kinematic characters do not ride moving platforms.** Dynamic characters do.
- **No soft bodies or cloth.** Vehicles can be built from wheel joints, but there is no ready-made vehicle controller.

See [Physics.md](Physics.md#not-yet).

## AI

- **No pathfinding.** Agents steer around obstacles nearby, but cannot plan a route through a building or a maze.
- **Agents do not avoid each other.**
- **Sight is the only sense.** There is no hearing.
- **No behaviour trees or other decision-making tools.** Decisions are written in C#.

See [AI.md](AI.md#not-yet).

## Audio

- **No streaming.** Every clip is held in memory, including long music tracks.
- **64 voices at once.** Beyond that, the least important are not heard.
- **Stereo output only**, with no reverb, occlusion or HRTF.
- **WAV, FLAC and MP3 only.** Ogg Vorbis is not supported.

See [Audio.md](Audio.md#not-yet).

## Scripting

- **Games are written in C#.** There is no visual scripting.
- **Hot reload does not keep everything.** Instance fields of common types, and lists of them, keep their values. Static fields, dictionaries, objects of your own classes and references to other scripts do not.

See [Scripting.md](Scripting.md#carrying-state-over).

## Assets

- **Models are glTF or FBX.** Vertex colours, cameras, texture transforms and second sets of texture coordinates are not imported. Skipped content is reported in a warning.
- **Compressed glTF files do not import** if they require Draco, meshopt or KTX2.

See [AssetImport.md](AssetImport.md).

## Editor

- **Prefabs cannot contain other prefabs**, and there are no prefab variants.
- **One viewport**, and panels cannot be dragged outside the main window.
- **Undo goes back 256 edits.**
- **Assets cannot be moved between folders** in the asset browser. In the file manager, move each file's `.meta` file with it.

See [Editor.md](Editor.md#not-yet).

## Runtime UI

- **English and most Western European languages only.** Fonts include Latin-1 characters, and there is no right-to-left or complex script support.
- **No rich text, and no UI placed in the 3D scene.**

See [RuntimeUI.md](RuntimeUI.md).

## Packaging games

- **A package is for the system it was made on.** There is no building for Linux from Windows, or the other way round.
- **Package from a release build of the engine to ship.** A debug build makes a debug package.

See [Player.md](Player.md#not-yet).
