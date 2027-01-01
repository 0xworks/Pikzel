# Asset System

This document describes how a project's source files become assets that the engine loads: asset ids, `.meta` files, compiling sources into a cache of binary files, loading those files at run time, and how the scene, the renderer and the editor use them. [AssetImport.md](AssetImport.md) covers the step before: reading a glTF or FBX file into the engine's model representation.

## Pieces

| Type / function | Header | Responsibility |
|---|---|---|
| `Guid`, `GenerateGuid`, `DeriveGuid` | `Core/Guid.h` | A 128-bit globally unique id, random or derived from another and a name. |
| `AssetId` | `Asset/AssetId.h` | An asset's identity: an alias of `Guid`. |
| `TextureAsset`, `MaterialAsset`, `MeshAsset`, `ModelAsset`, `EnvironmentAsset`, `SkeletonAsset`, `ClipAsset`, `RagdollAsset`, `SceneAsset`, `PrefabAsset`, `AudioClipAsset`, `CollisionMeshAsset`, `AssetType` | `Asset/AssetTypes.h` | What each kind of asset holds once loaded. |
| `SplitModel`, `ModelImportSettings` | `PikzelAssetPipeline/ModelSplitter.h` | Turns an imported `ModelData` into one model asset plus a mesh, material, texture, skeleton and clip asset per part. |
| `WriteMaterialSource`, `ParseMaterialSource`, `CreateNewMaterial` | `PikzelAssetPipeline/MaterialFile.h` | Material files (`.pkmat`): materials authored in the editor rather than imported with a model. |
| `WriteRagdollSource`, `ParseRagdollSource` | `PikzelAssetPipeline/RagdollFile.h` | Ragdoll files (`.pkragdoll`): a skeleton's ragdoll, its bodies, shapes, joint limits, relaxed pose and soft limits (see `Physics/RagdollDefinition.h`). |
| `FitRagdoll` | `Asset/RagdollFitting.h` | Makes a ragdoll from a skeleton and the meshes skinned to it, as a starting point to adjust in the editor. |
| `WriteAssetFile`, `ReadAssetFile` | `Asset/AssetFile.h` | The compiled (binary) form of every asset type. |
| `BinaryWriter`, `BinaryReader` | `Core/BinaryStream.h` | Little-endian binary encoding, with reads that are checked against the end of the data. |
| `AssetDatabase` | `PikzelAssetPipeline/AssetDatabase.h` | The source side: scans a project, keeps `.meta` files, decides what is out of date and compiles it. Editor and tools only. |
| `ListAssetReferences` | `Scene/AssetReferences.h` | The assets a scene refers to, found through its components' fields. |
| `MakeSceneDependencyReader` | `PikzelAssetPipeline/SceneDependencies.h` | Gives the database those of a scene file, which it records as the compiled scene's dependencies. |
| `ProjectSettings` | `Asset/ProjectSettings.h` | Settings for a whole project, such as its startup scene, in `Project.json`. |
| `AssetManager`, `AssetHandle<T>` | `Asset/AssetManager.h` | The runtime side: loads compiled assets by id, in the background, shared and reference counted. |
| `PikzelAssetCompiler` | `tools/PikzelAssetCompiler` | Compiles a project from the command line. |

### Two libraries

The two sides are separate static libraries. `src/Pikzel`, the engine, has the runtime side: what an asset is once loaded, the compiled file format, and the asset manager. `src/PikzelAssetPipeline` has the source side: the importers, what is done to assets as they compile, the asset database, and packaging a game (see [Player.md](Player.md#packaging)). The editor and the tools link both; the player links only the engine.

The dependency runs one way. The pipeline makes the engine's own types, so it includes the engine's headers, and the engine never includes the pipeline's. Were they one library, nothing would stop runtime code from calling an importer, and every program would link fastgltf, ufbx, meshoptimizer and the rest whether it used them or not. As two, the build enforces the boundary: a game that needs source assets to run does not link.

Some code that looks like importing stays in the engine, because a game does it as it runs. `Asset/FontImport.h` compiles the default font when a program starts, and `Asset/Tangents.h` gives the built-in primitive meshes their tangents, so stb_truetype and MikkTSpace are in the player.

## A project on disk

```
MyGame/
   Assets/                               sources, kept in version control
      Models/Robot.glb
      Models/Robot.glb.meta              the source's id and import settings
      Scenes/Main.pkscene                a scene: a source too, and refers to assets by id
      Scenes/Main.pkscene.meta
   Project.json                          project settings, such as the startup scene
   AGENTS.md                             how to work on the game without the editor (optional; see below)
   Thumbnail.png                         the picture the editor's launcher shows (optional)
   Icon.ico                              the packaged game's icon (optional; see Player.md)
   Package/                              files for the packaged game's root, such as a readme (optional; see Player.md)
   Library/                              generated: delete it at any time
      .gitignore                         "*", so version control ignores the folder
      Assets/3f/3fa2...e1.pkasset        one compiled file per asset, named by its id
      Imports/<source id>.json           what the last compile of each source read and produced
```

`AssetDatabase::CreateProject` gives a new project an `AGENTS.md`, the file AI agents read first. It says what the project's own files do not show: where the engine's tools are and how to check a change with them, which files are generated, how ids work, and which way the axes point. Its text is in `ProjectGuide.cpp`. From then on it is the game's own, to add to, and the engine never writes it again.

Three representations are kept apart, as the engine's AGENTS.md asks:

1. **Sources** in `Assets/`: whatever the authoring tools wrote.
2. **The importer's intermediate form**, `ModelData` (see [AssetImport.md](AssetImport.md)): the engine's own model description, in memory, made while compiling and then thrown away.
3. **Compiled assets** in `Library/Assets/`: one binary file per asset, in exactly the form the runtime wants.

A shipped game needs only the third. The asset manager, which is part of the runtime, knows nothing about the first two; the asset database, which does, is used only by the editor and tools.

## Asset ids

Everything that refers to an asset, a scene's `MeshInstance`, a mesh's material, a material's textures, does so by `AssetId`, never by path. Paths change when files are renamed or reorganised; an id stays the same for the life of the asset.

An `AssetId` is a `Guid` (`Core/Guid.h`): 128 bits, written as 32 hex digits. It is an alias rather than a type of its own so that Core, and the field reflection in it, need not know about assets; a component field holding one is a `Guid` field with `FieldHint::Asset` (see [ComponentReflection.md](ComponentReflection.md)), and the compiler cannot tell it from any other `Guid`. Entity `Id`s are 64 bits, which is plenty inside one scene. Asset ids need more because they are meant to be unique across everything that might ever be combined: every project, every package, every asset a team copies between projects. At 128 random bits, the chance of two ids colliding is negligible even across billions of assets; at 64 bits it becomes merely unlikely once collections grow large.

### Where a source's id lives: the .meta file

Each source file has a `.meta` file beside it, named after it (`Robot.glb.meta`), which the database creates the first time it sees the source:

```json
{
   "format": "Pikzel Meta",
   "version": 1,
   "id": "3fa2c0ffee0123456789abcdef0123e1",
   "importer": "gltf",
   "settings": {
      "scale": 1.0,
      "importLights": true,
      "cookCollision": true,
      "clipSampleRate": 30.0,
      "footPlantCurves": true
   }
}
```

A model with animations can also say how root motion is taken out of its clips, and give clips settings of their own (see [Animation.md](Animation.md#root-motion) and [Animation.md](Animation.md#events)):

```json
"settings": {
   "scale": 1.0,
   "importLights": true,
   "cookCollision": true,
   "clipSampleRate": 30.0,
   "footPlantCurves": true,
   "rootMotion": {"joint": "root", "translation": "xz", "rotation": "yaw", "discard": false},
   "clips": {
      "Walk_Fwd_Loop": {"events": [{"name": "FootDown", "time": 0.4}, {"name": "FootDown", "time": 0.9}]},
      "Idle_Loop": {"rootMotion": {"joint": "root", "discard": true}}
   }
}
```

Both are written only when set, so a model without animation keeps a short `.meta`. They are written as words (`"xz"`, `"yaw"`) rather than numbers so that they can be read and edited by hand, and a word the database does not know is an error rather than a default. `clips` is keyed by clip name: the animation's name, followed by its skeleton's in brackets when one animation moves several skeletons (`"Walk (Hips)"`). Settings for a clip the model no longer has are reported when it compiles, since they usually mean the clip was renamed.

The alternatives were deriving the id from the source's path, or keeping a table of every id in one project-wide file:

- **An id derived from the path** needs no extra files, but renaming or moving the source changes its id and breaks every reference to it.
- **A project-wide table** keeps the `Assets` folder clean, but every new asset edits the same file, so two people adding assets at once always conflict in version control, and a source copied into another project arrives without its id.
- **A `.meta` file per source** survives renames as long as the `.meta` moves with its source, merges cleanly, and travels with the source between projects. It is also the natural place for **import settings**: how a source is imported is a property of that source, decided by an author and kept in version control, which is the other half of what a `.meta` holds. This is the scheme Unity uses, for the same reasons.

The cost is that the `.meta` must move with its source. One left behind is reported as orphaned (the editor shows them in the asset browser, the compiler as warnings); a source moved without it gets a new id, and references to the old one show as missing. A `.meta` copied along with its source would give two sources the same id: the database notices and gives the copy a new one. A `.meta` that cannot be read is skipped, with an error, rather than replaced, since replacing it would lose its id. A source whose `.meta` cannot be written (a read-only folder, a full disk) is skipped too, rather than used with an id that would be different next time; `GetSourcesWithoutId` lists these, the editor shows a toast, and packaging a game refuses to go on without them.

### Sub-asset ids are derived

One glTF file becomes many assets: one **model** (its node hierarchy), a **mesh**, **material** and **texture** asset for each of its meshes, materials and images, a **skeleton** for each connected set of joints, a **clip** for each animation of each skeleton, and, unless its settings say not to, a **collision mesh** for each mesh that is not skinned and one for the whole model (see [Why split a model](#why-split-a-model)). Only the source's id is stored. The model asset takes the source's id, and every other asset's id is derived from it and a key naming the part:

```
DeriveGuid(sourceId, "Mesh/Body")
DeriveGuid(sourceId, "Material/Visor")
DeriveGuid(sourceId, "Texture/#3")      // an unnamed part uses its index
DeriveGuid(sourceId, "Mesh/Wheel#1")    // the second part named "Wheel"
DeriveGuid(sourceId, "Skeleton/Hips")   // keyed by its root joint
DeriveGuid(sourceId, "Clip/Walk")       // named after its animation
```

`DeriveGuid` hashes the parent id and the key (two FNV-1a hashes seeded differently, each mixed with SplitMix64's finaliser to spread the bits), so the same source and key always give the same id, and different keys give unrelated ones.

Because ids come from names rather than positions, a model re-exported with its meshes in a different order keeps every id, and so does everything that refers to them. Renaming a part in the modelling tool does change its id, which is the honest result: the database cannot tell a renamed part from a deleted one and a new one. Storing a table of sub-asset ids in the `.meta` would survive renames, but it would mean rewriting the `.meta` on every import, turning an import into a version control change, and still need a rule for matching old parts to new ones. Unity derives its sub-asset ids from names the same way.

## Compiling

`AssetDatabase` does the source-side work:

```cpp
Pikzel::JobPool jobs({.name = "Compile worker", .threadCount = Pikzel::JobPool::GetFrameThreadCount()});
Pikzel::AssetDatabase database("MyGame");   // must contain an Assets folder
database.Refresh();                          // scan Assets, create missing .meta files
const Pikzel::CompileResult result = database.CompileStale(jobs);
```

Compiling a source runs its importer, chosen by the file's extension and named in its `.meta` (`"importer"`), so that a `.meta` copied beside the wrong kind of file is reported rather than misread:

- **gltf** (`.gltf`, `.glb`) runs `ImportGltf` with the source's settings and splits the result into assets (`SplitModel`, which also applies the import scale and drops lights if asked to), then cooks their collision meshes, unless `cookCollision` is off (`CookModelCollision`; see [Physics.md](Physics.md#collision-meshes)).
- **fbx** (`.fbx`) runs `ImportFbx` and splits the result in the same way, with the same settings. FBX files are converted to metres on import, so the import scale is only needed for a file whose declared unit is wrong.
- **texture** (`.png`, `.jpg`, `.jpeg`, `.tga`, `.dds`) decodes an image into one `TextureAsset`, whose id is the source's own, in the color space its settings give, and makes its mip levels unless told not to (see [Textures](#textures)).
- **hdr** (`.hdr`) decodes a Radiance HDR panorama into one `EnvironmentAsset`, whose id is the source's own. Panoramas wider than 2048 texels are scaled down (`ShrinkHdrImage`): the renderer resamples them into a cube of 512² per face, about 2048 texels around the horizon, so anything finer is never seen, and an 8192-wide panorama would otherwise compile to half a gigabyte. It has no import settings, so its `.meta` holds only its id. Preparing the panorama for image-based lighting needs the GPU, which the asset compiler must not, so that stays at load time (see [Lighting.md](Lighting.md#precomputation)).
- **audio** (`.wav`, `.flac`, `.mp3`) decodes a sound file with miniaudio into one `AudioClipAsset`, whose id is the source's own: 16-bit samples at the mixer's rate, mono kept mono and anything wider than stereo mixed down (`DecodeAudio`, `PikzelAssetPipeline/AudioImport.h`; see [Audio.md](Audio.md#assets)).
- **font** (`.ttf`, `.otf`) rasterises a font's glyphs as signed distance fields with stb_truetype and packs them into one `FontAsset`, whose id is the source's own: an R8 atlas with mip levels, each glyph's metrics in ems, and the kerning pairs (`ImportFont`, `Asset/FontImport.h`; see [RuntimeUI.md](RuntimeUI.md#font-assets)). It has no import settings yet: the glyphs are printable ASCII and the Latin-1 Supplement.
- **graph** (`.pkgraph`) compiles an animation graph (see [Animation.md](Animation.md#animation-graphs)) into one `AnimationGraphAsset`, whose id is the source's own. A graph with errors, or of a kind the engine does not run, fails to compile, with every error in the failure. It has no import settings. Its clips are referred to by id, not read, so a graph is not recompiled when they change.
- **scene** (`.pkscene`) compiles a scene file into one `SceneAsset`, whose id is the source's own, holding the file's text and the assets the scene refers to (see [Scenes](#scenes)). It has no import settings.
- **prefab** (`.pkprefab`) compiles a prefab file, a scene with one root, into one `PrefabAsset` in the same way, failing if the file has more or fewer roots (see [Prefabs](#prefabs)). It has no import settings.
- **ragdoll** (`.pkragdoll`) reads a ragdoll file into one `RagdollAsset`, whose id is the source's own, named after the file. Reading checks it (`CheckRagdollDefinition`): one bone per joint, parents declared before their children, a single root, positive sizes and densities, unit axes and rotations, joint limits within the ranges Box3D accepts (a cone up to π/2, twist and hinge angles within ±0.99π, lower ends below upper), a bind pose inside any cone aimed off the bone, and no negative spring, friction or soft limit settings. It does not check the joints against the skeleton the ragdoll names: that skeleton is another source's asset, which may not be compiled yet, and a change to it would not recompile the ragdoll. That check is made when a character uses the ragdoll, where the skeleton is loaded anyway. It has no import settings.

Each asset's file is written into `Library/Assets`, followed by an import record. Files are written through `Filesystem::WriteFile`, which replaces a file in one step, so a crash mid-compile never leaves a half-written asset behind.

Compiling does all the expensive work once: parsing glTF, decoding PNG and JPEG, generating mip chains, compressing textures, reordering meshes for the GPU and cooking collision meshes. Loading a compiled asset is reading a file and copying its contents into place.

### Texture compression

Textures are compiled to block-compressed formats, which store each 4x4 block of texels in a fixed number of bytes (`TextureCompression.h`). GPUs decode them as they sample, so the saving is not only on disk: a texture takes a quarter of the GPU memory it would as RGBA8, and sampling it moves a quarter of the data. Two formats are used, both 16 bytes a block:

- **BC7** for colors and packed data, with alpha. Each block picks whichever of eight modes fits it best, so it is close to the original on nearly everything.
- **BC5** for normal maps. It keeps only red and green, each with half the block to itself, and shaders rebuild z from them, as a normal has unit length. On the normal maps measured it was 5 dB closer to the original than BC7 at the same size.

`"compression"` in an image file's `.meta` chooses: `"none"`, `"standard"` (BC7), `"normalMap"` (BC5), or `"automatic"`, the default. Automatic picks BC5 for an image that is *named* as a normal map and whose contents *are* one: opaque, with blue the z that red and green give. Both are asked for because BC5 throws blue and alpha away, and some tools pack other data there. A texture a model keeps for itself is judged by its use instead of its name: it must fill a normal map slot, and its contents must agree.

Some textures stay as they are. DDS files are already compressed. Images whose size is not a multiple of 4 each way are left as RGBA8, with a message, since D3D12 does not allow them (resizing the image is better than having the compiler do it unasked). And `"none"` is for images whose small errors would show, such as smooth gradients and lookup tables. Opaque alpha can come out of BC7 as 254 rather than 255, which is invisible when blending, but matters to a shader that compares it with 1.

**Why bc7enc and stb_dxt, not KTX-Software.** KTX-Software was the original plan. It encodes to UASTC, a format designed to convert cheaply to whatever a GPU supports, and then converts that to BC7 or BC5. That suits a game shipping one file to desktop and mobile GPUs, but the engine only targets GPUs with BC formats, and the detour costs both time and quality. Measured on 1024x1024 parts of character textures, on one thread, with PSNR against the original (higher is better, and 3 dB is half the squared error):

| Texture | KTX-Software, fastest | KTX-Software, default | bc7enc / stb_dxt |
|---|---|---|---|
| Detailed color, BC7 | 38.1 dB, 0.26 s | 41.4 dB, 4.9 s | 43.2 dB, 0.25 s |
| Smooth color, BC7 | 46.9 dB, 0.28 s | 47.1 dB, 5.0 s | 48.1 dB, 0.32 s |
| Normal map, BC5 | 40.7 dB, 0.90 s | 42.0 dB, 7.5 s | 46.2 dB, 0.01 s |

Encoding is the slowest part of compiling a texture: about two seconds for a 2048x2048 image with its mip levels. Each image is encoded on one thread, and a project's sources compile in parallel, so a project with many images keeps every core busy, but a single model with many embedded images does not. bc7enc is built optimised even in debug builds, so that the debug editor is usable.

### Mesh optimisation

The order of a mesh's triangles and vertices does not change how it looks, but does change how fast it draws. Exporters write whatever order their own data has, so `OptimizeMesh` (`MeshOptimization.h`) reorders each submesh, using [meshoptimizer](https://github.com/zeux/meshoptimizer):

1. **Merge** vertices that are identical in every byte, skinning included, and drop unused ones. Some exporters share none.
2. **Vertex cache.** A GPU keeps the last few vertices it transformed, and triangles that share them reuse the result. Ordering triangles so that neighbours follow each other raises the reuse. The measure is ACMR, the vertices transformed per triangle: 3 with no reuse, about 0.5 at best on a regular grid.
3. **Overdraw.** Clusters of triangles that face outwards are drawn first, as they tend to hide the rest, whose pixels are then rejected before shading. This may cost up to 5% of step 2's gain.
4. **Vertex fetch.** Vertices are stored in the order the triangles first use them, so that memory is read in sequence.

Over 154 meshes of mixed origin (555,000 triangles), ACMR went from 1.39 to 0.73, so close to half as many vertices are transformed, and merging removed 18% of the vertices.

Submeshes with an alpha blended material skip steps 2 and 3. Their triangles are drawn over one another in the order stored, which the author may have chosen: hair cards are often laid out from the inside outwards.

### Levels of detail

`AddLevelsOfDetail` (`MeshOptimization.h`) then makes simpler versions of each submesh of 64 triangles or more, for the renderer to draw from far away (see [SceneRenderer.md](SceneRenderer.md#levels-of-detail)). meshoptimizer's simplifier collapses the edges whose loss moves the surface least, keeping some of the original vertices, so a level costs only its indices, which are added to the end of the mesh's.

- **Made to an error, not a triangle count.** Levels are tried at errors from 0.1% to 4% of the submesh's size, and one is kept if it has at most 70% of the triangles of the level before. The renderer needs the error to know when a level is good enough; a triangle count says nothing about that.
- **Two chains.** `lods` count changes in normals and texture coordinates as error. `shadowLods` count only the shape, which allows far fewer triangles for the same error.
- **Pruning, and collapsing across seams.** Models assembled from many separate pieces, as buildings often are, stop simplifying at about half their triangles if only edges within a piece can go. On three such buildings (85,000 triangles), an error of 40 cm left 45,000 triangles without these two options and 11,000 with them.

Skinned meshes have no levels, as an error measured in the bind pose says little about other poses. Nor do submeshes with an alpha blended material, whose triangles must stay in order.

### Staleness

A source needs compiling if anything that went into its last compile has changed. The import record (`Library/Imports/<source id>.json`) lists:

- the size and modification time of the source and of every file it read: a `.gltf`'s `.bin` buffers and image files, found before importing with `ListGltfDependencies`, or an `.fbx`'s external textures, found with `ListFbxDependencies`, and the `.meta` files of the image files it could share textures with (see [Textures](#textures));
- a hash of the `.meta` file's contents, so changing an import setting recompiles the source, but touching the `.meta` without changing it does not;
- the importer's version and the compiled format's version, so a change to either recompiles everything;
- the assets produced. If any of their files is missing, the source is compiled again.

Sizes and times are cheap to check, so checking a whole project on every editor focus change costs almost nothing. The price is an occasional needless recompile when a file is touched without being changed. Hashing every source's contents would avoid that, at the cost of reading every source on every check.

A failed compile is recorded too, with its error. The source is not retried, and its error not repeated, until something about it changes. Its previous assets, from the last successful compile, are kept, so a source saved half-finished from a modelling tool does not make the scene lose its meshes. When a source is deleted, its record and its compiled files are deleted with it.

`CompileResult::changedAssets` lists every asset whose file was written or removed, which is what anything holding a loaded copy needs to reload (see [Reloading](#reloading)).

### Compiling in parallel

Each source compiles independently: it reads its own files and writes compiled files under ids that no other source produces. So `CompileStale` and `CompileAll` import their sources in parallel, on a job pool they are given (see [JobSystem.md](JobSystem.md)), one source per job, and return when all are done. Imports read files and can run for seconds, so the pool should be one for background work, not the frame pool. `Compile`, for a single source, runs on the calling thread.

What is not independent is the database itself: each source's state, its list of assets, the result's counts and changed assets, the import record. Compiling a source is therefore split in two:

- **`ImportSource`** does the work: reads the `.meta`, runs the importer, writes the compiled files, stamps the files it read. It is a static member that takes a copy of the source and the directories by value (and the graph node registry, which nothing changes while it runs, by reference), so it cannot touch the database, and any number can run at once.
- **`CommitSource`** applies what an import produced to the database, writes its import record and logs the outcome. Commits run one at a time, on the calling thread, after every import has finished, in the database's order (sources sorted by path).

Committing in a fixed order makes the result, the import records and the log the same however the imports were shared out and whichever finished first. Messages an import logs itself (an importer's warnings, a graph's diagnostics) would still come out in whatever order the imports ran, so they are held back: an import runs inside a `Log::Capture`, which keeps what the calling thread logs instead of passing it to the sinks, and its commit logs them with `Log::Replay` before its own "Compiled" or "Failed" line. The capture is done in the logger rather than in a sink, so every sink, the editor's console among them, sees the same order. A test compiles a project of models that each log a warning, a broken model and a panorama on pools of 0, 1, 4 and 8 workers, and compares the results, logs and records.

`PikzelAssetCompiler` compiles on a pool of a worker for each hardware thread but one. The editor compiles on its background pool, without waiting (below).

The FBX and glTF importers already decode a model's images in parallel themselves, with `std::execution::par` (see [AssetImport.md](AssetImport.md)), on the standard library's own threads. Those run beside the pool's workers while a large model imports. Moving that loop onto the pool, as a `ParallelFor` nested in the import's job, would keep all the work on one set of threads, but means passing the pool into the importers; it is left until a profile shows the two competing.

Apart from the imports it runs itself, the database is single-threaded: the editor and the compiler both call it from one thread.

### Compiling in the background

A blocking compile is fine for the command-line compiler, but the editor would stop drawing for as long as a large model takes to import. So a compile can also be started and collected later:

```cpp
database.StartCompileStale(backgroundJobs);   // or StartCompileAll, or StartCompile(ids, ...)

// Once a frame, between frames:
if (const std::optional<Pikzel::CompileResult> result = database.FinishCompile()) {
   // every import was done: committed, logged, and here is what changed
}
```

`StartCompile` takes a copy of each source on the calling thread, runs an import job for each in a `JobGroup` the database holds, and returns. `FinishCompile` returns nothing until the group is done (`JobGroup::IsDone`), and then commits every import in the database's order, exactly as a blocking compile does. In fact the blocking compiles are built on it: `CompileStale` is `StartCompileStale` followed by `WaitForCompile`, which waits on the group, helping with its imports, and commits. There is one way of compiling, with two ways of collecting it, rather than a blocking path and an asynchronous one to keep in step. `GetCompileProgress` counts the imports done, for a progress bar; nothing is committed until all are.

The database could have handed back a `std::future` (from `Async`) for the caller to hold, but the outcomes are the database's own private type, and the caller would have had to give the future back to be committed. Holding the compile itself keeps the half-done state where it is enforced.

**What a compile running in the background allows.** Only the commit changes the database, on the thread that calls `FinishCompile`, so the database is still used from one thread. But while the imports run, other threads are reading the compile's sources and their `.meta` files and writing their compiled files, and the commit will index into the database's list of sources. So:

- `Refresh` is not allowed, as it rebuilds the list of sources the commit indexes into, and nor are `Compile` and starting another compile: one compile runs at a time. These are programmer errors, and asserted. A caller wanting another compile queues it, as the editor does (see [Editor.md](Editor.md#assets)).
- `SetImportSettings` throws for a source in the compile: its import has read, or is about to read, the `.meta`, and committing it would replace the new settings with the ones it read. Sources not in the compile can be edited freely, and compiled next.
- Files the editor writes itself (a saved graph, mask or material) are not the database's to refuse. `IsCompiling(id)` says whether a source is in the compile, and the editor's panels do not save a source while it is.

Refusing, rather than deferring the edit until the compile is done, was chosen because it is simpler and as good in practice: a deferred edit would have to be stored, applied later, and its failure reported later still, all for a wait of a second or two, while refusing costs a greyed-out Apply button and keeps the edit in the panel until it can be applied.

**Stopping.** The compile holds a `std::stop_source`, and each import job checks it before starting. Destroying the database requests the stop, and the group's destructor then waits: imports not yet started are skipped (the destroying thread helps run them, and they return at once), and those running finish, as an importer cannot be interrupted part way. Nothing is committed, so no import record changes. A source whose import did run has had its compiled files rewritten, with the same contents as before unless the source changed, in which case its record still describes the old source, so it is stale and compiled again next time. A test destroys a database with its imports queued behind a blocked worker, and another with them running.

A pool with no workers runs a group's jobs only when something waits for the group, so `StartCompile` on such a pool runs the imports straight away, as `AssetManager::Load` does.

## Loading

`AssetManager` is the runtime side. It is given the directory of compiled assets, and nothing else:

```cpp
Pikzel::JobPool backgroundJobs({.name = "Background worker", .threadCount = 2});   // before the manager
Pikzel::AssetManager assets({.directory = database.GetCompiledDirectory()}, backgroundJobs);

Pikzel::AssetHandle<Pikzel::MeshAsset> mesh = assets.Load<Pikzel::MeshAsset>(id);
// ...later, without blocking:
if (const Pikzel::MeshAsset* data = mesh.Get()) { /* loaded */ }
// or, when it is needed right now:
const Pikzel::ModelAsset& model = assets.Load<Pikzel::ModelAsset>(modelId).Wait();
```

`Load` returns at once, and the file is read by a job on the job pool the manager was given. The manager reads compiled files from a directory, or from a pack of them in a packaged game (`AssetManagerSettings::pack`; see [Packs](Player.md#packs)), which holds the same files unchanged, so everything below applies to both. The compiled file's header names the asset's type and id, and the reader checks both, along with every count, index and size in the data, against what it asked for, so a damaged or mismatched file fails to load with an error rather than being misread. A failed load is reported through the handle (`IsFailed`, `GetError`, or the exception `Wait` throws), and logged once.

### Lifetime: shared ownership, for once

Every handle to one asset points at one shared slot: the load's status, and the asset once it has loaded. The handles own it together. That is a genuine case of shared ownership, which is what `std::shared_ptr` is for: the asset stays in memory while anything holds a handle, and is freed when the last one goes. Nothing has to remember to unload anything.

The manager's cache holds only `std::weak_ptr`s, so it never keeps an asset alive itself. Asking for an asset that is loaded, or still loading, finds the existing slot and shares it, so ten requests for one texture read it once. Asking for one whose handles have all gone loads it again.

Handles are typed (`AssetHandle<MeshAsset>`), and the slot records the type it was loaded as, so asking for an id as the wrong type is an error rather than a reinterpretation.

### Threading

Each load is a job on a job pool the program owns and gives the manager (see [JobSystem.md](JobSystem.md)). Loads block on file I/O, so the pool is one for background work, kept apart from the frame pool: a frame's work never queues behind a file read, and a thread waiting for frame work never picks one up. The editor, `PikzelRun` and the tests make a background pool of two workers, before the manager, so that it is destroyed after it.

Loads are independent, so they simply run in parallel. The cache is guarded by a mutex. A slot's status is an atomic: the job fills in the asset and then stores `Loaded` with release ordering, and handles read it with acquire ordering, so a handle that sees `Loaded` sees the whole asset. A loaded asset is immutable, so any number of threads can read it without locks. `Wait` blocks with `std::atomic::wait` rather than polling.

A load's job holds the slot's `weak_ptr`, the directory and a stop token, all by value. A load whose handles were all dropped before its job ran finds the slot expired and is skipped.

With a pool of no workers, `Load` reads the file straight away, on the calling thread, as `Async` does: there is no thread to run the job later, and a handle's `Wait` would block forever on a load that only a waiting `JobGroup` would ever run.

**Shutdown.** The manager's loads are a `JobGroup`, and it owns a `std::stop_source`. Its destructor requests the stop, then the group's destructor waits: a load already running finishes, and the queued loads, which the destroying thread helps run, see the stop and fail their slots instead of reading their files. They are failed rather than left loading because handles can outlive the manager, and `Wait` on a slot left loading would never return. Cancelling is the manager's own business, through its stop token, rather than a feature of the pool, which knows nothing of slots.

### Assets without files

`AssetManager::Add` puts an asset that exists only in memory into the cache, as if it had been loaded. ModelViewer uses it: it imports a glTF file directly, splits it with `SplitModel`, and adds the results, so it can draw any model without a project. Tests use it to give the renderer and the scene assets without writing files.

The built-in **primitive meshes** (`Asset/PrimitiveMeshes.h`: box, sphere, capsule, cylinder, cone, torus, plane and ramp, with one plain grey material) are assets of this kind. They are generated in code, so every project has them with no files, and `AddPrimitiveAssets` adds them to an asset manager. Each has a fixed id, derived from a constant root id, so a scene refers to one with an ordinary `MeshInstance` and the renderer loads it like any other mesh. Every program that draws scenes calls `AddPrimitiveAssets` once after creating its asset manager. The asset database knows nothing of them, so tools that name asset references ask `FindPrimitiveAssetName` as well.

## Why split a model

A glTF file could have been compiled into one asset holding everything. Splitting it into a model, meshes, materials and textures means:

- **Sharing.** Two models that use the same image file refer to one texture asset, the image file's (see [Textures](#textures)), as do materials authored in the editor.
- **Loading what is used.** A scene that places one mesh from a large model loads that mesh and its materials and textures, not the whole file.
- **Reloading what changed.** Recompiling a model rewrites all of its files, but the renderer only rebuilds what it was using.
- **Replacing parts.** A mesh instance points one of its submeshes at a different material with nothing but the material's id (see [Materials](#materials)).

The cost is more, smaller files, and that a mesh's geometry has its own vertex and index buffer, rather than all of a model's meshes sharing one, so drawing a model binds one buffer pair per mesh rather than per model. That is a few extra binds per model, which the renderer's draw sorting keeps to a minimum.

## Materials

A material says how a surface looks, in the [OpenPBR](https://academysoftwarefoundation.github.io/OpenPBR/) Surface model: its base, specular, emission and geometry parameters, each a value and, for most, an optional texture, plus engine settings outside OpenPBR (ambient occlusion, alpha mode and cutoff, double-sidedness, and a procedural grid pattern for blocking out levels; see [Grid pattern](Lighting.md#grid-pattern)). It is the one model the renderer's shader draws (see [Lighting](Lighting.md#the-brdf)). `MaterialAsset` holds it, and comes from one of two places:

- **Imported with a model.** Each of a model's materials becomes a `MaterialAsset`, compiled from the model like its meshes. It cannot be edited: the model file is its source, and the next import would undo any edit.
- **A material file** (`.pkmat`, `PikzelAssetPipeline/MaterialFile.h`), JSON in the Assets folder, compiled by the `material` importer into one `MaterialAsset` with the file's id and named after the file. The editor makes them (*New Material* on a folder, or *New Material From This* on a model's material, which copies it) and edits them in the material editor panel, which groups the parameters by layer as the specification does.

**The material file format.** Version 2 (the format's comment in `MaterialFile.h` shows a whole file) gives each parameter the specification's own name, `base_color`, `specular_ior`, `emission_luminance`, so that a file can be read against the specification, although the engine's other JSON uses camelCase; the C++ fields are camelCase, `baseColor`, as the coding conventions ask. Textures and engine settings follow the same style: `base_color_texture`, `alpha_mode`. Values are checked against OpenPBR's ranges as the file is read, and a value out of range fails the compile with the field's name, so a typo cannot silently become a black material. A value left out takes OpenPBR's default. A new material starts from OpenPBR's defaults (a light grey dielectric) with a softer roughness of 0.5.

**Version 1 files are refused, not converted.** Version 1 held glTF metallic-roughness materials. When the engine moved to OpenPBR few material files existed, so rather than keep a second reader and a conversion path, version 1 files fail to compile with an error saying so, and are made again in the editor. Compiling reports the error on the source, as for any other broken source, and the rest of the project loads.

A mesh names a material for each of its submeshes. A `MeshInstance` can override any of them (`MeshInstance::Materials`, by submesh index), which is how a material file, or another model's material, reaches a mesh: the override is the instance's, so one entity is repainted without touching the mesh or any other entity using it.

**Why per instance, rather than on the mesh or the model.** Unity and Unreal both do this, and for the same reason: the common case is "this crate is red", not "every crate is red". Changing every use of a model's material is also wanted, and is what a remap in the model's import settings would do (a material name to a material file, applied by the splitter): the mesh itself would then name the file's material. That is left until it is needed. Overriding per submesh index rather than per material name keeps the instance independent of how the model names its materials, at the cost of the override pointing at the wrong part if the modelling tool reorders a mesh's parts.

**Why the material file holds the same fields as the asset.** A material file is the asset in readable form: compiling checks it and copies it. A material graph or a choice of shaders would make the source richer than the compiled form, which is when the two would be worth keeping apart.

### Textures

A material file refers to textures by id. They come from two places:

- **Image files** (`.png`, `.jpg`, `.jpeg`, `.tga`, `.dds`) in the Assets folder, compiled by the `texture` importer into one `TextureAsset` each, with the file's id and named after it. Any number of materials can use one.
- **Imported with a model.** A model's own copies of its images, which an authored material can use too.

An image does not say whether its values are colors or data, so an image file's `.meta` does: `"settings": {"colorSpace": "srgb", "mipmaps": true, "compression": "automatic"}`. The color space decides how mip levels are averaged and which material slots the texture fills; the material editor offers only textures in the slot's space, as one decoded in the other gives wrong colors or wrong data (a normal map read as sRGB bends every normal). A new `.meta` guesses it from the file's name: a name holding a word for data (`normal`, `roughness`, `metallic`, `ao`, `height`, `opacity` and similar, as `Brick_Normal.png` or `BrickNormal.png`) is linear, anything else sRGB. Whole words are matched, so `Enormous.png` is still a color. The guess is a starting point, changed in the asset browser's details pane. `mipmaps` makes a full mip chain for an image with a single level; a DDS file's own levels are kept, and a block-compressed image without them cannot be given any. `compression` is described under [Texture compression](#texture-compression).

**Models share image files' textures.** The images a model file uses are usually image files in the Assets folder, and so texture sources of their own. Compiling a copy into each model that uses them would cost compile time, disk space and, once loaded, GPU memory for every model, so a model's materials refer to the image file's texture instead, and the model does not even read the file (see [Shared image files](AssetImport.md#shared-image-files)). Character models exported as variants of one another (with and without animation, or at several levels of detail) commonly use the same images, and then hold one texture of each between them.

A model needs each image in a particular color space, sRGB for a base color and linear for a normal map, while an image file's color space comes from its `.meta`, guessed from its name. Where the two disagree, sharing would draw the model wrongly, so the model compiles a copy of its own, in the space it needs, and a warning says so: if the image file's settings are what is wrong, correcting them makes the model share it. The same happens for an image file compiled without mip levels, which a model's textures always have. So a model's textures are never worse than before for sharing; at worst they are the copies they always were. Images embedded in the model file (in a `.glb`, or an FBX file), outside the Assets folder, or packed from two files are always the model's own.

Whether a model shares an image file's texture depends on the image file's `.meta`, so the model's import record lists the `.meta` (see [Staleness](#staleness)): changing the image's color space recompiles the models that use it, which start or stop sharing it. The texture itself is compiled by the image file's own source, so the order in which the two compile does not matter. A shared texture's key is still taken by the model (see [Sub-asset ids](#sub-asset-ids-are-derived)), so that its other textures keep their ids when it starts or stops sharing one.

### Skeletons

glTF has no skeletons, only skins: a skin lists the nodes a mesh is bound to, and those nodes are ordinary nodes in the hierarchy. The engine wants a skeleton as a thing of its own (see [Animation.md](Animation.md#skeletons)), so the splitter makes them:

1. Each skin's joints are marked, along with every node between them and their lowest common ancestor, so that the joints are connected. A skin's joints need not be, in glTF.
2. Nodes that lie between two marked nodes are marked too, which joins skins that share a hierarchy (two meshes skinned to overlapping parts of one character) into one skeleton.
3. Each marked node whose parent is unmarked roots a skeleton, whose joints are listed depth first, so every parent comes before its children.

The skeleton's rest pose is its nodes' local transforms, after the import scale (so a skeleton whose root is a root node is scaled with it). Its key, and so its id, comes from its root joint, but it is shown with the model's name: characters' root joints are nearly all called "root" or "Hips", and a project of several characters would otherwise list a column of skeletons with the same name. A model with more than one skeleton names them "Model (root joint)", as its clips of more than one skeleton are "Clip (root joint)". The model asset records each skeleton's id and which nodes are its joints (`ModelSkeleton`), and each node that places a skinned mesh, which skeleton (`ModelNode::skeleton`). Each skinned mesh's skin (`MeshSkin`) names its skeleton, maps the skin's joint indices to the skeleton's, and keeps the inverse bind matrices and the per-vertex joints and weights. A mesh is bound with the skin of the first node that places it; glTF lets two nodes place one mesh with different skins, which is rare and is reported.

### Clips

Each animation becomes a `ClipAsset` for each skeleton it moves, stored in that skeleton's joint order (see [Animation.md](Animation.md#clips)), with its root motion extracted and its events, warp windows and [curves](Animation.md#curves) added as its import settings say. The splitter sorts the animation's channels by the skeleton and joint their node is, and resamples each at a fixed rate, the `clipSampleRate` import setting (30 frames a second by default), from the animation's first key to its last. The rate is adjusted slightly so that a whole number of frames spans the animation exactly, putting its first and last frames on its first and last keys, which a looping clip needs to join up without a jump. Every clip of one animation covers the whole animation's time span, so clips of skeletons meant to move together stay together.

Resampling makes glTF's three kinds of interpolation, and channels keyed at different times, into one form that every clip is sampled the same way from. The cost is detail between frames: keys closer together than a frame are smoothed over, and a step becomes a ramp a frame long. A higher sample rate keeps more, for a bigger clip. Each resampled rotation is kept on the same side of the hypersphere as the one before (q and -q are the same rotation), and a track whose frames are all the same is kept as one value.

A skeleton whose root is a root node of the model is scaled with the model, so its root joint's animated translation and scale are scaled too; its other joints are relative to the root, and are not. Channels moving nodes that are not joints are skipped and reported: animating ordinary entities (a door, a prop) is not supported yet. `ModelSkeleton::clips` lists each skeleton's clips, in the order of the animations, and `InstantiateModel` gives each skeleton's Animator the first.

## Using assets

### In scenes

A `MeshInstance` is just `{ AssetId Mesh; }`. The scene stores the id, saves it (as 32 hex digits) and copies it, and never loads anything: a scene can be built, saved and loaded with no GPU and no asset manager. `InstantiateModel(scene, modelAsset, parent)` creates entities from a loaded `ModelAsset`, giving each node with a mesh a `MeshInstance` naming the mesh's id. See [Scene.md](Scene.md#instantiating-models) and [SceneSerialization.md](SceneSerialization.md#asset-references).

### Scenes

A scene file (`.pkscene`, see [SceneSerialization.md](SceneSerialization.md)) is a source like any other: it has a `.meta` file, and so an id, and compiles into a `SceneAsset`. The id is what the project's startup scene names (see [Editor.md](Editor.md#scene-files)), so moving or renaming a scene, with its `.meta`, keeps the setting; and it is what a game, or one scene, will name another by.

**What compiling a scene does.** Less than for most sources. A scene file is already in the engine's own format, refers to assets by id, and imports nothing, so there is no expensive work to move out of loading. The compiled asset holds the file's text unchanged, which `DeserializeScene` reads as it would the file. What compiling adds is the scene's **dependencies**: every asset its components refer to, sorted, without duplicates. They are kept in the compiled asset, for a game or a packager to find everything a scene needs without understanding a single component, and in the source's import record, from which the database fills in `AssetSource::dependencies`. `AssetDatabase::FindDependents(id)` lists the sources that use an asset, without loading every scene; the asset browser's details pane shows them as **Used By** (see [Editor.md](Editor.md#assets)).

**Who knows which fields are assets.** The asset layer sits below the scene layer: the scene refers to assets, not the other way round, and the database knows no component types, least of all the game's own. So the program gives the database a function that reads a scene's text and returns its dependencies (`SceneDependencyReader`). `MakeSceneDependencyReader` in `PikzelAssetPipeline/SceneDependencies.h` makes one from a `ComponentRegistry`: it reads the scene with `DeserializeScene`, which also checks it, and then collects every field marked `FieldHint::Asset` (`ListAssetReferences`), the same marking that tells the editor to show an asset picker. A component whose assets are not plain fields, such as a Script's `Prefab` fields inside its JSON, lists them through a visitor in its registration (`ComponentDescription::visitAssetReferences`). The editor and `PikzelAssetCompiler` both register the engine's components and pass a reader; a database without one fails to compile scenes, with an error saying why. A scene that cannot be read fails to compile, as any broken source does, so a mistake in a hand-edited scene is found when the project compiles rather than when it is played.

The reader runs in the database's import jobs, in parallel. A `ComponentRegistry` is only read once registration is done, so one registry serves every import; it must outlive the database, whose destructor waits for imports still running.

**Only direct dependencies.** A scene lists the meshes it places, not the materials those meshes use or the textures those materials use: those are found by loading the mesh, as the renderer already does, and recording them would mean recompiling every scene that uses a mesh whenever its model changes. For the same reason a scene is not recompiled when an asset it uses changes: it lists ids, which stay the same. Dependencies are recorded for scenes only, so far; models' shared textures and materials' textures would be the next to record, when something needs to ask what uses a texture.

**Why compile scenes at all**, when the editor could go on reading them from their files? Because a shipped game reads compiled assets by id, not sources by path (`PikzelRun` already does: it loads the scene asset through the asset manager), and because the compiled form is where work derived from a whole scene belongs once there is some: a binary encoding that loads without parsing, navigation meshes, light probes, or prefab instances brought up to date. None of that exists yet, so the compiled form is the text; adding it changes the asset, not every program that loads one.

The editor still opens and saves the scene file itself, since that is what it edits. Saving a scene asks for it to be compiled again (and, for a scene saved for the first time, gives it a `.meta` at once, through `AssetDatabase::ReadOrCreateSourceId`, so that it can become the startup scene before the next refresh finds it).

### Prefabs

A prefab file (`.pkprefab`, see [Scene.md](Scene.md#prefabs)) is written in the scene format, and compiles as a scene does: into a `PrefabAsset` holding its text and its dependencies, whose id is the source's own. It is a type of its own rather than a scene with a flag so that a field can ask for a prefab and not accept a scene (`PrefabInstance::Prefab` is marked with the asset type `prefab`), and so that a prefab cannot be opened as a game's startup scene, or a scene dropped in as a prefab. The importer counts the file's roots itself, from the JSON alone, since one root is what makes a prefab and the rest of the file is checked by the same reader as a scene's.

A scene refers to the prefabs it has instances of through `PrefabInstance::Prefab`, so they are among its dependencies, and **Used By** shows which scenes use a prefab. Instances are saved whole in the scene (see [Scene.md](Scene.md#prefabs)), so a scene's dependencies also include whatever its instances' entities refer to, and a scene loads without its prefabs. Programs that load a scene bring its instances up to date afterwards: `PikzelRun` loads each prefab through the asset manager and calls `UpdatePrefabInstances` before it plays the scene; the editor does the same when it opens one.

### In the renderer

The scene renderer is given an `AssetManager` and loads what it draws on demand: when it gathers draws and finds a `MeshInstance` whose mesh it does not have, it asks for it. An uploaded mesh asks for its materials, and a material for its textures. Each frame, the renderer uploads whatever has finished loading, within a small time budget, so a scene streams in over a few frames rather than stalling one. A mesh is drawn once its buffers and all its materials are ready, so a model never appears briefly in the wrong colours. `LoadAssets(scene)` does the same thing, waiting until everything the scene uses is ready, for programs that want a scene fully loaded before showing it. See [SceneRenderer.md](SceneRenderer.md#assets-on-demand).

### In the editor

The editor opens a project. It compiles changed sources when it starts and, in the background, whenever its window regains focus, shows the project in the asset browser, and adds models to the scene when they are dragged from it. See [Editor.md](Editor.md#assets).

### Reloading

After a compile, everything that holds a copy of a changed asset forgets it: `AssetManager::Invalidate(id)` removes it from the cache, so the next load reads the new file, and `SceneRenderer::InvalidateAssets(ids)` drops the GPU copies, which are then loaded again through the manager the next time they are drawn. A material whose texture was dropped is rebuilt too, since its descriptor set points at the old texture.

Handles to the old version stay valid, and keep the old asset, until they are released. That is what makes reloading safe without coordination: nothing can be holding a dangling reference.

Entities already created from a model keep the hierarchy they were created with; only what they refer to is reloaded. Prefab instances do follow their prefab: when a compile changes a prefab, the editor updates the scene's instances of it, keeping their overrides (see [Editor.md](Editor.md#prefabs)).

A material being edited is shown before it is saved, in the material editor's preview only: the editor gives the edited `MaterialAsset` to the asset manager under an id of the preview's own (`AssetManager::Add`, which later loads of that id return) and to the preview's renderer (`SceneRenderer::ReplaceMaterial`, which updates its GPU copy in place). The scene refers to the material by its real id, so it goes on drawing the compiled version. Applying the edit saves and compiles the file, and the reload above gives the scene the new version.

## The command-line compiler

```
PikzelAssetCompiler <project directory> [--force] [--contacts <model> [<clip>...]] [--contact-speed <m/s>] [--trace <joint>]
```

`PikzelAssetCompiler` compiles a project without the editor, for build machines and scripts. It does exactly what the editor does at startup: refreshes the project, creating any missing `.meta` files, and compiles whatever is out of date, or everything with `--force`. It needs no window or GPU. It exits with code 1 if any source has failed to compile, including one that failed earlier and has not changed since, or if one was skipped because its `.meta` could not be written, so a build stops on a broken asset rather than shipping without it.

`--contacts` then measures where the clips of a model (its path in `Assets`) plant their hands and feet (see [Contacts](Animation.md#contacts)), and prints a Markdown table for each clip, or each clip named: the joint, its frames and seconds, where it is relative to the root on landing and in the clip's world, and how far it slides. `--contact-speed` changes the speed across the ground below which a joint counts as planted, and `--trace` prints one joint's path through each clip, frame by frame, with its speeds, for finding out why a contact expected is not there. It is for measuring many clips at once, and for writing the numbers down; the clip viewer shows the same for one clip.

Build it with the `PKZL_BUILD_TOOLS` CMake option, on by default.

## Tests

`tests/Asset/` covers the pipeline headlessly:

- `tests/Core/GuidTests.cpp`: formatting and parsing, and that derived ids are stable (a fixed source and key must always give the same id, since changing the derivation would break every saved reference).
- `AssetFileTests.cpp`: every asset type survives writing and reading, a texture's description is read without its texels, and truncated files, wrong magic, wrong type, wrong id, out-of-range indices and trailing bytes are all rejected, and a compiled prefab cannot be read as a scene.
- `ModelSplitterTests.cpp`: references by index become references by id, keys for unnamed and duplicate names, the import scale and light settings, skins becoming skeletons, parents first, joined across nodes that are not joints, and animations becoming clips: frame counts from the sample rate, constant tracks collapsed, the import scale on a root joint, channels on other nodes skipped, root motion extracted from the joint named, overridden or discarded per clip, and events added and kept inside their clip.
- `CollisionCookingTests.cpp`: a model gets a collision mesh for each mesh and one for the whole of it, with mirrored nodes still facing outwards and skinned meshes left out, they are read back as cooked, and a world loads them before its first physics step.
- `AnimationChannelTests.cpp`: glTF's linear, spherical, step and cubic spline interpolation, and holding the end keys beyond them.
- `AssetManagerTests.cpp`: concurrent requests share one load, the last handle frees the asset, failures are reported, invalidation reloads.
- `TextureCompressionTests.cpp`: BC7 and BC5 blocks decoded again and compared with the original, every mip level compressed down to those smaller than a block, which images can be compressed, and normal maps told from other data.
- `MeshOptimizationTests.cpp`: the same triangles, with the same winding, before and after; vertex cache use improved and vertices in the order first used; blended triangles kept in order; skinning kept with its vertices; and levels of detail that get simpler as their error grows, leave the mesh itself alone, and are not made for skinned, blended or small submeshes.
- `MaterialFileTests.cpp`: material files round-trip every field, fields left out take glTF's defaults, and values out of glTF's ranges are rejected.
- `RagdollFileTests.cpp`: ragdoll files round-trip, keeping their bones' order and writing only each shape's and constraint's own fields, hand-written files take defaults (and step 1 files keep their meaning) and have their axes normalised, compiled ragdoll assets round-trip, and each kind of bad ragdoll is rejected: fields of the wrong type, duplicate bones, parents undeclared, later or cyclic, two roots, non-positive sizes, zero axes, limits out of Box3D's ranges or upside down, cones that leave the bind pose outside them, and negative springs, frictions and soft limits.
- `RagdollFittingTests.cpp`: on a procedural humanoid turned to face three ways, fitting chooses the hips, two spine joints, the neck and the upper and lower limbs, with the right parents; capsules take in most of their vertices and lie across the torso; knees and elbows are hinges that bend the natural way and relax a little bent; shoulder and hip cones are aimed forwards. Fitting again keeps self-collision flags, muscle strengths and bones the fit does not make (a hand, a foot, a twist bone partway along a limb), stops the fitted bone above at theirs, keeps the limb's mass, and changes nothing the second time. On a Mixamo character (Arissa), when its file is on the machine, the same joints are chosen and the capsules hold most of the body mesh.
- `tests/Scene/AssetReferenceTests.cpp`: a scene's asset references, from single fields, maps and the elements of lists, sorted and without null ids or duplicates; scene files compiling into scene assets with their dependencies, kept in the import record for a database opened later, the last good compile kept when one fails (with no reader, or a broken scene); `FindDependents`; a scene saved since the last refresh given an id that the refresh then keeps; and prefab files compiling into prefab assets, and failing with more than one root.
- `AssetDatabaseTests.cpp`: `.meta` creation, root motion and clip settings round-tripping through it (and unknown words rejected), staleness after changing a source, a dependency or a setting, ids kept across recompiles, failures recorded and not retried, orphaned, duplicate and unwritable `.meta` files, cleanup after a source is deleted, material, bone mask and ragdoll files compiling into assets of their own, image files compiling into textures with the color space and mipmaps their `.meta` gives (and guessed from their names), textures compressed as their names, contents and settings say, models sharing image files' textures where the color space suits them and compiling copies where it does not, until correcting the image's settings recompiles them to share it, the same results, records and log on any number of threads, and compiles in the background: collected once done and matching a blocking compile, refusing new settings for a source being compiled, and stopped without a commit when the database is destroyed.

## Not yet

- **BC6H** for HDR panoramas, which are compiled as uncompressed floats.
- **Smaller meshes**: quantised vertices and 16-bit indices.
- **Levels of detail for skinned meshes.**
- **More asset types**: streamed audio (see [Audio.md](Audio.md#assets)).
- **More dependencies**: recorded for scenes only so far (see [Scenes](#scenes)). A binary form for compiled scenes, and data baked from them, are what compiling a scene would add next.
- **Moving sources between folders in the asset browser**, which would move each `.meta` with its source, as renaming already does.
- **Unloading GPU copies** that no scene uses. The renderer keeps what it has loaded until the scene changes.
