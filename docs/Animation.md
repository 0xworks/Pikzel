# Animation

This document describes Pikzel's skeletal animation as it stands: skeletons, skins and animations imported from glTF, clips and their playback, the `Animator` that plays a clip on a skeleton in a scene, and skinning on the GPU. The design it is heading towards (blending, animation graphs, root motion, IK, retargeting) is set out in [AnimationBrief.md](AnimationBrief.md), whose sections move here as they are built. So far that is the first two steps of its build order: a character can be imported and drawn playing one of its clips, looping or not, at any speed, forwards or backwards, with the editor's timeline to pause, step and scrub it.

## Pieces

| Type / function | Header | Responsibility |
|---|---|---|
| `Skeleton`, `LocalToModel`, `NoParent` | `Animation/Skeleton.h` | A hierarchy of joints and its rest pose, with derived data computed once. |
| `Clip`, `ClipJoint`, `ClipTrack`, `SampleClip` | `Animation/Clip.h` | A clip's frames, and sampling it into a pose at any time. |
| `AdvancePlayback`, `PlaybackStep` | `Animation/Playback.h` | Moving a clip's normalized time along: speed, direction, looping and finishing. |
| `SkinVertex`, `SkinData`, `AnimationData`, `SampleAnimationChannel` | `Asset/ModelData.h` | A vertex's joints and weights, a glTF skin, and a glTF animation's channels, as the importer reads them. |
| `SkeletonAsset`, `ClipAsset`, `MeshSkin`, `ModelSkeleton` | `Asset/AssetTypes.h` | The skeleton and clip assets, a mesh's binding to a skeleton, and which of a model's nodes are joints and which clips are theirs. |
| `SplitModel` | `Asset/ModelSplitter.h` | Turns glTF skins into skeleton assets and mesh skins, and animations into clips (see [AssetSystem.md](AssetSystem.md#skeletons)). |
| `Animator` | `Scene/Components/Animator.h` | Plays a clip on a skeleton, and poses the skinned meshes bound to it, in a scene. |
| `AnimationSystem` | `Scene/AnimationSystem.h` | Advances each `Animator`'s clip and works out its pose every frame. |
| `SceneRenderer` | `Renderer/SceneRenderer.h` | Skins meshes in a compute pass, and draws skeletons (see [SceneRenderer.md](SceneRenderer.md#skinned-meshes)). |
| `TimelinePanel` | `PikzelEd/Panels/TimelinePanel.h` | The editor's controls for the selected character's clip. |

`Animation/` depends on RTM and nothing else in the engine: no scene, renderer or asset manager. `AnimationSystem` in `Scene/` is where it meets them.

## Data flow

```
glTF skins, animations ──ImportGltf──► SkinData + SkinVertex per vertex, AnimationData
                                          │
                                SplitModel│ skins ──► skeletons (joints parents first)
                                          │ animations ──► clips, resampled, in joint order
                                          ▼
          SkeletonAsset, ClipAsset, MeshAsset::skin, ModelAsset::skeletons (with their clips)
                                          │
                        InstantiateModel  │ joints become no entities; an Animator per
                                          │ skeleton, playing its first clip
                                          ▼
   each frame:  AnimationSystem::Update ──► AdvancePlayback, SampleClip, LocalToModel
                                          │       ──► Animator::ModelPose
                            SceneRenderer │ joint matrices ──► skinning compute pass ──► every draw pass
```

## Skeletons

A `Skeleton` holds joints as parallel arrays: names, parents and rest pose (each joint relative to its parent, as RTM `vqvf`, the engine's transform type). **Parents come before children**: the constructor throws unless every joint's parent has a lower index. Turning a pose from joint-local to model space (`LocalToModel`) is then one forward loop, each joint combined with its parent's result, which has already been computed.

What the rest pose implies is computed once, when the skeleton is built, rather than by everything that needs it every frame: each joint's model space rest transform and its inverse, and each joint's length (the distance to its first child, or for a leaf, half its parent's length; a root with no children has length 0). The skeleton view draws the lengths, and IK will need them.

A skeleton's model space is the space of the node its root joint hangs from, not of the model or the world. The `Animator` entity provides it in a scene.

## Skins

A skinned mesh's vertices each name up to four joints, with weights summing to 1 (`SkinVertex`, 24 bytes), and move with their weighted blend. The importer keeps these apart from `MeshVertex`, in a parallel array, because most meshes are not skinned and only the skinning pass reads them (see [AssetImport.md](AssetImport.md#geometry)).

The mesh asset's `MeshSkin` names the mesh's skeleton, says which skeleton joint each of the mesh's joint indices means, and keeps each joint's inverse bind matrix: the transform from the mesh's space, where it was modelled, to the joint's, in the pose it was bound in. A vertex in the current pose is then

```
skinned = Σ weight[i] × vertex × inverseBind[i] × modelJoint[i]
```

(row vectors, so the transform applied first is on the left), where `modelJoint` is the joint's transform in the pose, in the skeleton's model space. Several meshes (a body, its head, its clothes) can be bound to one skeleton and share its pose.

## Clips

A clip is how a skeleton's joints move over time: frames at a fixed rate, one transform per animated joint per frame, in the skeleton's joint order, so that sampling writes straight into a pose with no lookup by name. Clips are made on import by resampling a glTF animation's channels, whatever their timing and interpolation (see [AssetSystem.md](AssetSystem.md#clips)). A clip names the skeleton it was made for, and plays only on that skeleton until retargeting exists.

Each joint has three tracks, rotation, translation and scale, and each holds no values (the clip does not animate that part of the joint, which keeps its rest value), one value (it is animated but never changes) or a value per frame. Most joints of most clips animate only their rotation, so most tracks are empty or constant, and a clip is a fraction of the size a full transform per joint per frame would be. The values of every joint's tracks are kept in three arrays, one per kind, with each track a range of its array (`ClipTrack`). The `Clip` constructor checks every range, so sampling never needs to.

A clip of n frames lasting d seconds has its frames at 0, d / (n − 1), ..., d: the first frame at its start, the last at its end. A looping clip's first and last frames are then the same pose, as authored, and the loop joins without a jump or a repeated frame. A clip of one frame lasts no time and holds a single pose.

**Sampling.** `SampleClip(clip, skeleton, time, pose)` writes the clip's pose at a time, in seconds, into one joint-local transform per joint. It starts from the skeleton's rest pose and writes the clip's tracks over it, so that what the clip does not animate is at rest rather than left over from whatever the pose held before; doing this in the one function that every clip is sampled through means no caller can forget it. Between frames, translation and scale are interpolated linearly, and rotation by normalized linear interpolation (lerp, then normalize) the shorter way round. Normalized lerp rather than slerp: frames are close together, so the two differ by far less than can be seen, and nlerp is cheaper and is what blending will use. Times outside the clip are clamped to it: looping is the player's job.

This is the uncompressed reference form, short and exact at its frames. The Animation Compression Library is the planned next step once clips are many enough for their size to matter, behind the same `SampleClip`.

## Playback

A playing clip keeps its time as **normalized time**, the fraction played: 0 at its start, 1 at its end. Looping is then a wrap of [0, 1) whatever the clip's length, and blending and synchronisation will be able to compare and carry time between clips of different lengths. `AdvancePlayback(time, duration, deltaTime, speed, isLooping)` moves it along by deltaTime seconds at a speed (2 is twice as fast, negative is backwards), and says what happened in the step (`PlaybackStep`):

- **Looping.** A looping clip wraps past its end to its start, or past its start to its end when playing backwards, and the step counts the wraps. A long step through a short clip can wrap several times, and each counts, so that events at the loop point will fire for every one. The arithmetic is in double precision, so that many loops in one step still leave an accurate fraction.
- **Finishing.** A clip that does not loop stops at its end (its start, backwards), and the step that gets there reports that it finished. Later steps report nothing, so a finish is reported once.
- **Setting the time.** The time is clamped to [0, 1] before it moves, so a time set from outside (by scrubbing, or left by a longer clip) is always valid. Setting it directly counts as no playback at all: once clips have root motion and events, a time set directly will produce neither.

## In the scene

**Joints are not entities.** `InstantiateModel` turns a model's nodes into entities, except for joints: those are part of their skeleton. The skeleton gets an `Animator`, on the entity of the node its root joint hangs from (the model's root entity, if the root joint is a root node), so that the skeleton is placed exactly as it was in the model. The pose lives in the `Animator` and is read from there by whatever needs it.

Joints as entities would make attaching an object to a hand trivial (parent it to the hand's entity) and let the editor select joints like anything else. But every joint of every character would go through the transform hierarchy each frame, the pose would make a round trip through the ECS on its way to the GPU, and a character's dozens of joints would crowd the hierarchy panel. Attaching things to joints is what **sockets** will be for: a component naming an Animator, a joint and an offset, which the animation system resolves after posing. The editor shows joints through the skeleton view instead.

Until sockets exist, nodes below a joint that are not joints themselves (a prop in a hand, say), and meshes or lights on joints, become entities under the Animator's entity, where the joints' rest pose puts them. They do not follow the joints, and `InstantiateModel` says how many there are.

A skinned mesh is drawn by the nearest `Animator` at or above its entity that has a pose of the mesh's skeleton. glTF often places a skinned mesh beside its skeleton rather than below it, so `InstantiateModel` moves such meshes below their Animator's entity. That costs nothing in where the mesh is drawn: glTF ignores a skinned mesh node's own transform, since its joints place every vertex, and so does the engine.

An Animator's saved fields are its `Skeleton`, its `Clip`, its `Speed` and whether it loops (`IsLooping`). The skeleton is set from the model rather than chosen by hand, and kept so that a character goes on working if its meshes are swapped for others bound to the same skeleton. The clip starts as the skeleton's first, so that an animated model moves as soon as it is placed, and can be changed for another made for the same skeleton, or for none, which holds the rest pose. `Time` (normalized), `PlaybackRate`, `ModelPose` and `PoseSkeleton` are runtime state. `PlaybackRate` multiplies the speed, for tools to pause (0) or reverse (−1) playback without touching the saved speed, as the editor's timeline does.

## The animation system

`AnimationSystem::Update(scene, deltaTime)` updates every `Animator` in a scene: it finds the Animator's skeleton and clip through the `AssetManager` (loading them in the background the first time), advances the clip's time by deltaTime seconds at the Animator's speed (`AdvancePlayback`), samples it into a joint-local pose (`SampleClip`), and takes that to model space (`LocalToModel`) in `Animator::ModelPose`, each joint in the skeleton's model space. The joint-local pose is kept by the system between updates, and the model pose by the Animator, so neither allocates after the first frame.

An Animator whose skeleton has not loaded has no pose, and its meshes are not drawn until it has, as a mesh is not drawn before its materials are ready. One without a clip, or whose clip is still loading, holds the rest pose, and its time stands still. A clip made for another skeleton would move the wrong joints, or read past the end of the pose, so it is not played: the Animator holds the rest pose, and the clip is reported once. A deltaTime of 0 poses every Animator where it is, for when a scene has just been opened.

Call `Update` once a frame, before `Scene::UpdateWorldTransforms` (root motion will change Transforms) and before rendering. `LoadAssets` waits for a scene's skeletons and clips, for when a scene is opened, and `InvalidateAssets` and `ReleaseAssets` work as the renderer's do. `FindClip` gives tools a loaded clip, for its length and frames. ModelViewer and the editor both own one, and pass the time since the last frame, capped at a tenth of a second so that a long frame (a window being dragged, assets compiling) does not jump characters far ahead.

## On the GPU

The renderer skins each mesh instance in a compute pass into a vertex buffer of its own range, which every pass that draws the mesh then reads like any other vertices. See [SceneRenderer.md](SceneRenderer.md#skinned-meshes) for how.

Joint matrices go to the GPU as a 3×4 row-major matrix, 48 bytes each (`JointMatrix` in `SceneRenderer.cpp` and `Skinning.slang`): RTM's row-vector affine matrix transposed, so that each of the three rows gives one component of a transformed point and the always-(0, 0, 0, 1) column is dropped. The layout is written out field by field and checked with `static_assert`s on the C++ side, rather than copying RTM matrices and hoping they match.

## Seeing it

ModelViewer plays a model's first clip, looping, and lists the model's clips in its log. `--clip <name>` plays another (Fox has `Survey`, `Walk` and `Run`), and `--speed <factor>` plays it faster, slower or, negative, backwards. In the editor, the properties panel's Animator section chooses the clip, speed and looping, and the **Timeline** panel plays, pauses, steps and scrubs the selected character's clip (see [Editor.md](Editor.md#panels-and-shared-state)).

`ModelViewer --show-skeleton` and the editor viewport's **Skeletons** checkbox draw every posed skeleton over the scene: a line from each joint to its parent, and each joint's axes (x red, y green, z blue) a quarter of its length long. The glTF samples BrainStem, CesiumMan and Fox are skinned and animated.

## Tests

- `tests/Animation/SkeletonTests.cpp`: parent ordering is enforced, model space rest poses combine joints with their parents and match `LocalToModel`, the inverse rest pose undoes the rest pose, joint lengths, finding joints by name.
- `tests/Animation/ClipTests.cpp`: bad frame counts, durations and track ranges are rejected; sampling is exact at frames, interpolates between them (rotations the shorter way round), holds constant tracks, keeps the rest pose for what is not animated whatever the pose held before, clamps outside the clip, and refuses a skeleton of another size.
- `tests/Animation/PlaybackTests.cpp`: normalized time follows speed and duration; loops are counted, several in one step; playing backwards wraps at the start; a clip that does not loop stops and reports finishing once; a clip of no length, or a step of no time, stays put; a time set from outside is clamped.
- `tests/Asset/AnimationChannelTests.cpp`: glTF's linear, spherical, step and cubic spline interpolation.
- `tests/Asset/GltfImporterTests.cpp`: skins, inverse bind matrices, and joints and weights per vertex (normalised, with unweighted joints cleared); vertices bound to joints their skin lacks are rejected; animations keep their keys.
- `tests/Asset/ModelSplitterTests.cpp`: skins become skeletons, parents first, with the mesh's joints remapped; nodes between joints become joints; animations become clips at the sample rate, with constant tracks collapsed, a root joint scaled with the model, and channels on other nodes skipped.
- `tests/Asset/AssetFileTests.cpp`: skeletons, clips, mesh skins and model skeletons with their clips round-trip; skins that disagree with their mesh, and clips with tracks out of range, are rejected.
- `tests/Scene/SceneTests.cpp`: instantiating a skinned model creates no joint entities, puts the Animator where the skeleton hangs, playing its first clip, and moves the skinned mesh below it; the animation system plays, pauses and reverses a clip, and holds the rest pose without one.

## Not yet

The rest of the brief's build order, starting with root motion and events, then blending, graphs, IK and retargeting. Closer to what exists:

- **Animating ordinary entities.** Channels moving nodes that are not joints (a door, a prop, the node a skeleton hangs from) are skipped on import, and reported. BrainStem has one.
- **Choosing an animation's time span.** A clip runs from its animation's first key to its last. Clips whose first key is not at 0 start at that key, which is usually what is wanted, but cannot be told otherwise yet.
- **Sockets**, so that objects follow joints.
- **The skeleton view's selection**: highlighting the selected joint, which needs joints to be selectable in the editor.
- **Checking `JointMatrix` against Slang reflection.** The brief asks for the layout to be verified against the compiled shader. The engine has no shader reflection yet (see [Renderer.md](Renderer.md#current-limitations-and-next-steps)), so the C++ side is checked with `static_assert`s and the shader side by its comments.
- **More than four joints per vertex** (`JOINTS_1`/`WEIGHTS_1`), which is reported and ignored.
- **Morph targets.**
