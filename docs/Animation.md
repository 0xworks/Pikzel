# Animation

This document describes Pikzel's skeletal animation as it stands: skeletons, skins and animations imported from glTF, clips and their playback, animation graphs and their compiler, the `Animator` that plays a graph or a clip on a skeleton in a scene, and skinning on the GPU. The design it is heading towards (blending, state machines, IK, retargeting) is set out in [AnimationBrief.md](AnimationBrief.md), whose sections move here as they are built. So far that is the first three steps of its build order and the start of the fourth: a character can be imported and drawn playing one of its clips, looping or not, at any speed, forwards or backwards, with the editor's clip viewer to pause, step and scrub it and to place its events; a clip's root motion can be taken out of it on import and moves the character instead; a clip's events are reported as playback passes them; and an animation graph, so far of clip players only, can be authored in the editor, compiled as an asset, and played by a character.

## Pieces

| Type / function | Header | Responsibility |
|---|---|---|
| `Skeleton`, `LocalToModel`, `NoParent` | `Animation/Skeleton.h` | A hierarchy of joints and its rest pose, with derived data computed once. |
| `Clip`, `ClipJoint`, `ClipTrack`, `ClipEvent`, `SampleClip`, `SampleRootMotion` | `Animation/Clip.h` | A clip's frames, root track and events, and sampling it into a pose at any time. |
| `AdvancePlayback`, `PlaybackStep`, `PlaybackSpan`, `FindCrossedEvents` | `Animation/Playback.h` | Moving a clip's normalized time along: speed, direction, looping and finishing; and which events a step of it passes. |
| `ExtractRootMotion`, `GetRootMotion`, `RootMotionMask` | `Animation/RootMotion.h` | Taking root motion out of a joint at import, and how far a step of playback moves the character. |
| `RegisterAnimationNodes`, `PlayClipNode`, `SampleClipNode`, `OutputPoseNode` | `Animation/AnimationNodes.h` | The animation graph kind and its node types, as authored. |
| `CompileAnimationGraph`, `CompiledAnimationGraph`, `AnimationGraphNode` | `Animation/AnimationGraph.h` | Turns an authored graph into a flat runtime form, shared by every character that plays it. |
| `AnimationGraphInstance`, `AnimationGraphEvent` | `Animation/AnimationGraphInstance.h` | One character's playing of a compiled graph: its times and graph inputs, updated and posed in two passes. |
| `SkinVertex`, `SkinData`, `AnimationData`, `SampleAnimationChannel` | `Asset/ModelData.h` | A vertex's joints and weights, a glTF skin, and a glTF animation's channels, as the importer reads them. |
| `SkeletonAsset`, `ClipAsset`, `AnimationGraphAsset`, `MeshSkin`, `ModelSkeleton` | `Asset/AssetTypes.h` | The skeleton, clip and graph assets, a mesh's binding to a skeleton, and which of a model's nodes are joints and which clips are theirs. |
| `SplitModel`, `RootMotionSettings`, `ClipImportSettings` | `Asset/ModelSplitter.h` | Turns glTF skins into skeleton assets and mesh skins, and animations into clips, with root motion and events as the import settings say (see [AssetSystem.md](AssetSystem.md#skeletons)). |
| `Animator`, `AnimationEvent` | `Scene/Components/Animator.h` | Plays a graph or a clip on a skeleton, and poses the skinned meshes bound to it, in a scene; and what it did in the last update. |
| `AnimationSystem` | `Scene/AnimationSystem.h` | Advances each `Animator`'s graph or clip and works out its pose, root motion and events every frame; owns the graph instances; moves characters by their root motion. |
| `SceneRenderer` | `Renderer/SceneRenderer.h` | Skins meshes in a compute pass, and draws skeletons (see [SceneRenderer.md](SceneRenderer.md#skinned-meshes)). |
| `ClipViewerPanel` | `PikzelEd/Panels/ClipViewerPanel.h` | The editor's preview of one clip on its model: playing, scrubbing, stepping, and authoring its events. |

`Animation/` depends on RTM, and on the node graph framework (`Graph/`) for authoring graphs, and nothing else in the engine: no scene, renderer or asset manager. A compiled graph names its clips by `AssetId`, an alias of Core's `Guid`, but never loads them. `AnimationSystem` in `Scene/` is where it meets the scene and the asset manager.

## Data flow

```
glTF skins, animations ──ImportGltf──► SkinData + SkinVertex per vertex, AnimationData
                                          │
                                SplitModel│ skins ──► skeletons (joints parents first)
                                          │ animations ──► clips, resampled, in joint order,
                                          │   root motion extracted, events added
                                          ▼
          SkeletonAsset, ClipAsset, MeshAsset::skin, ModelAsset::skeletons (with their clips)
                                          │
                        InstantiateModel  │ joints become no entities; an Animator per
                                          │ skeleton, playing its first clip
                                          ▼
   each frame:  AnimationSystem::Update ──► AdvancePlayback, SampleClip, LocalToModel
                                          │       ──► SkeletonPose::ModelPose
                                          │   GetRootMotion, FindCrossedEvents
                                          │       ──► Animator::RootMotion, Animator::Events
                 AnimationSystem::        │
                   ApplyRootMotion        │ RootMotion ──► the Animator entity's Transform
                            SceneRenderer │ joint matrices ──► skinning compute pass ──► every draw pass
```

## Skeletons

A `Skeleton` holds joints as parallel arrays: names, parents and rest pose (each joint relative to its parent, as RTM `vqvf`, the engine's transform type). **Parents come before children**: the constructor throws unless every joint's parent has a lower index. Turning a pose from joint-local to model space (`LocalToModel`) is then one forward loop, each joint combined with its parent's result, which has already been computed.

What the rest pose implies is computed once, when the skeleton is built, rather than by everything that needs it every frame: each joint's model space rest transform and its inverse, and each joint's length (the distance to its first child, or for a leaf, half its parent's length; a root with no children has length 0). The skeleton view draws the lengths, and IK will need them.

A skeleton's model space is the space of the node its root joint hangs from, not of the model or the world. In a scene, that is the entity holding its `SkeletonPose` (see [In the scene](#in-the-scene)).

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
- **Setting the time.** The time is clamped to [0, 1] before it moves, so a time set from outside (by scrubbing, or left by a longer clip) is always valid. Setting it directly counts as no playback at all: a time set directly produces neither root motion nor events (see below).

## Root motion

A moving clip, a walk authored to cover ground, keeps the feet planted: the character travels exactly as far as its stride does. Played as it is, though, it walks away from its entity and snaps back each time it loops, and the entity, which is what the game moves, collides and follows with a camera, stays where it was. **Root motion** fixes both. On import, the movement is taken out of one joint (the root, or the hips) and kept as a separate **root track**. The pose then plays in place relative to the entity, and each update the entity is moved by however far the root track moved.

**Extraction happens at import** (`ExtractRootMotion`), so the runtime only ever sees joint tracks and a root track, as the brief asks. The import settings (`RootMotionSettings`, see [AssetSystem.md](AssetSystem.md#where-a-sources-id-lives-the-meta-file)) name the joint and a mask of what to extract:

- **Translation** by axis, in model space. The default takes x and z, the horizontal, and leaves y in the pose, so a walk's bob and a jump's height stay where they are while the character moves across the ground. A climb would take y too.
- **Rotation**: none, **yaw** (the default: turning about the model's up axis, +y, glTF's up), or all of it. Yaw is the rotation's *twist* about the up axis: keep the quaternion's y and w and renormalize. This splits any rotation into a turn about up and a remaining tilt, and works whatever the joint's resting orientation, which matters because rigs exported from z-up tools often have a root lying a quarter turn on its back.
- **Discard**, which extracts and throws the movement away, for clips whose movement the game decides itself.

The model has one set of these for all its clips, since clips exported together usually share a rig, and any clip can have its own instead (`ClipImportSettings`).

For frame f, with M the joint's transform in model space (from the joint and its ancestors' frames), extraction computes

```
E[f] = the masked part of M[f]          (its yaw, and its x and z, by default)
R[f] = inverse(E[0]) then E[f]          the root track
M[f] = M[f] then inverse(R[f])          the joint, relative to where the character now is
```

and writes the joint's new transform relative to its parent back into the clip. Measuring from the first frame leaves the first frame's pose untouched: hips that start a little forward of the character's origin stay there rather than being pulled back to it. Extracting in model space, rather than from the joint's own channels, means any joint can carry the motion, a root or hips below a rotated root, and "horizontal" means the model's horizontal rather than the joint's.

**The mask's axes are the model's, not the skeleton's.** A skeleton's model space is that of the node its root joint hangs from (see [Skeletons](#skeletons)), and that node often carries an axis change: an FBX file's "Armature" lies z-up, with ufbx's conversion to y-up put on the scene's root nodes, above the skeleton; some glTF exporters leave a skeleton lying on its back too. Masking in the skeleton's own axes there would take its forwards for up, and turn yaw into a roll. So `SplitModel` measures the movement turned by U, the rotation from the skeleton's space to the model's (that node's rotation and its ancestors', combined), and turns the root track back, U then R then inverse(U), since the runtime plays the track in the skeleton's space (see below). The same settings then mean the same thing for an FBX file and a glTF one.

**At runtime**, `GetRootMotion` turns a step of playback into how far the character moved in it. Between two times a and b of the clip, the movement is

```
R[b] then inverse(R[a])
```

which is relative to where the character was at a: the transform to apply *before* the entity's own, so that "forwards" is wherever the character faces, and a character that turns while it walks curves rather than sidestepping. A step that loops is followed piece by piece, each piece relative to where the last left the character:

- **forwards**: a to the end, then a whole clip for each further loop, then the start to b;
- **backwards**: a to the start, then whole clips backwards, then the end to b.

A clip's end is its last frame, so the root track there is exact without sampling between frames. A step of no movement gives nothing, and that is how scrubbing produces no root motion: the step after a time is set starts from the time set (see below).

`AnimationSystem::Update` puts each Animator's movement in `Animator::RootMotion`. **Applying it** is separate: `AnimationSystem::ApplyRootMotion` combines it with the `Transform` of each Animator's own entity, before it, and is called after `Update` and before world transforms are computed. Not everything that plays clips wants the scene changed by them. The editor plays clips while the scene is edited, and moving characters there would change the scene being saved, behind the back of undo; it calls it only while the scene is played (see [Editor.md](Editor.md#play-mode)), so characters with root motion walk in place while the scene is edited, and walk off when it is played. A character controller, once there is physics, will want to take the movement and decide itself where the character can go.

### From the skeleton's space to the Animator's

The motion is measured in the skeleton's model space, which is the space of the skeleton's entity, the one holding its `SkeletonPose` (see [In the scene](#in-the-scene)), but applied to the Animator's own entity, the character. Often these differ: the skeleton hangs from a node such as "Armature" that carries the exporter's axis change and unit scale (lying on its back, in centimetres), so a step forwards is 100 units along the armature's −y and must become 1 m along the character's forwards.

If R is the transform from the skeleton's entity's space to the Animator's (the Transforms between them, combined), applying M to the skeleton's entity's own Transform would take a point p of the skeleton to p M R in the Animator's space (row vectors). Moving the Animator's entity by M' takes it to p R M'. For the skeleton to end up in the same place:

```
R M' = M R,   so   M' = R⁻¹ M R
```

This is M seen from the character: its translation turned and scaled into the character's axes and units, and its rotation turned about the same axis but pivoting about the skeleton's origin (its feet) rather than the character's. R is worked out afresh each update, by walking up from the skeleton's entity to the Animator's, so it is right whatever turned or moved the entities in between, a script, a gizmo or physics. The alternative, caching R on the Animator, would mean every piece of code that moves or turns an entity has to remember to update the cache; walking a few parents per character each frame costs less than that bookkeeping. Nor is it enough to turn only M's translation by R and apply its rotation as it is: that is right only when nothing between the two is rotated, and an exporter's axis change is exactly such a rotation. With non-uniform scale between them, M' would need shear, which a `Transform` cannot hold (see `CombineTransforms`); the result is then approximate, as it is for any child of a non-uniformly scaled parent.

## Events

An **event** is a named moment in a clip, a footstep or a weapon release, for gameplay, audio and effects to react to. glTF has no way to carry them, so they are authored in the model's import settings, by clip, as a name and a time in seconds (an event outside its clip is moved to its nearest end, and reported). A clip keeps its events sorted by time.

Each update, the animation system finds the events the step of playback passed (`FindCrossedEvents`) and lists them, in the order they were passed, in `Animator::Events`, which is cleared at the start of the next update. Scripts and audio, when they exist, will read the list after the update; for now ModelViewer logs it and the editor's clip viewer shows the last one passed.

A step's stretch of the clip is a `PlaybackSpan`: the normalized time it started from, the one it ended at, how many times it wrapped and in which direction. Finding the events it passes is easiest on an unwrapped time line, on which loop n of the clip covers [n, n + 1]: playing forwards from 0.75, looping twice, to 0.25 covers (0.75, 2.25], and an event at normalized time e happens at e + n for every n. An event fires for each of its times in the stretch, which counts every loop, as `AdvancePlayback` does. Two rules decide the ends:

- **The stretch is open at its start and closed at its end** (forwards; mirrored backwards). An event at the time a step starts from fired on the step that arrived there, and one at the time a step stops at fires now, so a non-looping clip that reaches its end fires an event placed there.
- **The two ends of a looping clip are the same moment**, so an event at its start or its end fires once at each wrap.

Scrubbing passes no events, for the same reason it produces no root motion. When the editor's clip viewer sets the time, the next step starts from the time set, not from where the clip was before: the span covers only the playback after the scrub.

Graph events (players looping and finishing, states entered and exited) and filtering events of clips blended in at low weight come with blending and graphs.

## In the scene

**Joints are not entities.** `InstantiateModel` turns a model's nodes into entities, except for joints: those are part of their skeleton.

Joints as entities would make attaching an object to a hand trivial (parent it to the hand's entity) and let the editor select joints like anything else. But every joint of every character would go through the transform hierarchy each frame, the pose would make a round trip through the ECS on its way to the GPU, and a character's dozens of joints would crowd the hierarchy panel. Attaching things to joints is what **sockets** will be for: a component naming a skeleton, a joint and an offset, which the animation system resolves after posing. The editor shows joints through the skeleton view instead.

**A skeleton and what animates it are separate components.**

- `SkeletonPose` is the skeleton in the scene: the skeleton asset, and the current pose, each joint in the skeleton's model space. It goes on the entity the skeleton hangs from, often an "Armature" node that carries the exporter's axis change and unit scale (lying on its back, in centimetres), so its entity's space *is* the pose's space, with nothing to name or keep in step. The renderer reads the pose from here.
- `Animator` plays a clip on a skeleton. It goes on the character, the entity that root motion moves and that tools, scripts and, later, a collider look for. It does not name its skeleton: it plays the `SkeletonPose` on its own entity or, if there is none, the first one below it, depth-first, that no other Animator is nearer to (`FindAnimatedSkeleton`).

Each update every skeleton is put in its rest pose, and Animators play their clips over that. So a skeleton with no Animator, because it was removed or never added, stands in its rest pose, and its meshes are still drawn. Later, IK, procedural animation and ragdolls will read and write the same pose, which is why it should not belong to clip playback. Unity divides the work the same way: its skinned mesh renderer and root bone draw a skeleton whatever animates it, and its Animator, on the character, is optional.

The earlier design kept the pose in the Animator, with a reference to the entity the skeleton hangs from. It needed two fields that meant little to anyone placing a character, could go stale when entities moved, and removing the Animator removed the pose, so the character vanished. Finding the skeleton rather than naming it costs a short walk below the Animator each update; a character has only a few entities, and that walk is cheaper than keeping a reference right.

`InstantiateModel` puts each skeleton's `SkeletonPose` on the entity of the node its root joint hangs from (giving it an entity of its own, in the same place, if another skeleton already hangs there), so that the skeleton is placed exactly as it was in the model. The first skeleton reached has its Animator on the model's root entity, playing the skeleton's first clip; nodes are visited depth-first in child order, as `FindAnimatedSkeleton` searches, so that Animator finds it. Any other skeleton's Animator goes on its own `SkeletonPose`'s entity. A file with several characters thus gives one character the model's root and the others their own Animators where their skeletons hang.

Until sockets exist, nodes below a joint that are not joints themselves (a prop in a hand, say), and meshes or lights on joints, become entities under the skeleton's entity, where the joints' rest pose puts them. They do not follow the joints, and `InstantiateModel` says how many there are.

A skinned mesh is drawn by the nearest `SkeletonPose` at or above its entity that has a pose of the mesh's skeleton. glTF often places a skinned mesh beside its skeleton rather than below it, so `InstantiateModel` moves such meshes below their skeleton's entity. That costs nothing in where the mesh is drawn: glTF ignores a skinned mesh node's own transform, since its joints place every vertex, and so does the engine.

A `SkeletonPose` saves its `Skeleton`, which is set from the model rather than chosen by hand, and kept so that a character goes on working if its meshes are swapped for others bound to the same skeleton; `ModelPose` and `PoseSkeleton` are runtime state. An Animator saves its `Graph` (see [Animation graphs](#animation-graphs)), its `Clip`, its `Speed` and whether it loops (`IsLooping`). The clip starts as the skeleton's first, so that an animated model moves as soon as it is placed, and can be changed for another made for the same skeleton, or for none, which leaves the rest pose. `Time` (normalized), `PlaybackRate`, `RootMotion` and `Events` are runtime state. `PlaybackRate` multiplies the speed, for tools to pause (0) or reverse (−1) playback without touching the saved speed, as the editor's clip viewer does.

## The animation system

`AnimationSystem::Update(scene, deltaTime)` first puts every `SkeletonPose` whose skeleton has loaded in its rest pose (a copy of the skeleton's precomputed model space rest pose), finding skeletons through the `AssetManager` and loading them in the background the first time. Then, for each `Animator`, it finds its skeleton and clip, advances the clip's time by deltaTime seconds at the Animator's speed (`AdvancePlayback`), samples it into a joint-local pose (`SampleClip`), and takes that to model space (`LocalToModel`) in the skeleton's `SkeletonPose::ModelPose`. It also sets `Animator::RootMotion` and `Animator::Events` to what the step of playback did (see [Root motion](#root-motion) and [Events](#events)); an Animator with no clip playing gets none of either. `ApplyRootMotion` then moves each Animator's entity by its root motion, for programs that want characters moved; ModelViewer calls it, and the editor does in play mode. The joint-local pose is kept by the system between updates, and the model pose by the `SkeletonPose`, so neither allocates after the first frame.

A skeleton that has not loaded has no pose, and its meshes are not drawn until it has, as a mesh is not drawn before its materials are ready; its Animator's time stands still meanwhile. An Animator without a clip, or whose clip is still loading, leaves its skeleton in the rest pose, and its time stands still. A clip made for another skeleton would move the wrong joints, or read past the end of the pose, so it is not played: the skeleton stays at rest, and the clip is reported once. An Animator with no skeleton at or below it is reported once and does nothing. A deltaTime of 0 poses every skeleton where it is, for when a scene has just been opened.

Call `Update` once a frame, then `ApplyRootMotion` if characters should move, before `Scene::UpdateWorldTransforms` and before rendering. `LoadAssets` waits for a scene's skeletons and clips, for when a scene is opened, and `InvalidateAssets` and `ReleaseAssets` work as the renderer's do. `FindClip` gives tools a loaded clip, for its length and frames. ModelViewer and the editor both own one, and pass the time since the last frame, capped at a tenth of a second so that a long frame (a window being dragged, assets compiling) does not jump characters far ahead.

## Animation graphs

An **animation graph** says what a character plays. It is authored with the node graph framework (see [NodeGraph.md](NodeGraph.md)) as a graph of kind `anim`, saved as a `.pkgraph` file in the project's Assets folder, and compiled by the asset compiler into an `AnimationGraphAsset`, like any other source. A character plays it through its `Animator`. It has the structure that everything later builds on (authored nodes, a compiler, a compiled form shared by every character, an instance per character, two passes per update), two nodes that make poses, and three that combine them:

| Node | Inputs | What it does |
|---|---|---|
| Play Clip (`anim.playClip`) | clip; speed; loop | Plays the clip from its start, at the speed, looping or stopping at the end, as an Animator plays its clip. Gives the graph root motion and clip events. |
| Sample Clip (`anim.sampleClip`) | clip; time | Shows the clip at a normalized time, 0 its start and 1 its end. Has no time of its own, so, like scrubbing, moves nothing and fires nothing. |
| Blend (`anim.blend`) | a; b; weight; synchronise | Mixes two poses by the weight, clamped to [0, 1]: 0 gives a, 1 gives b. Blends their root motion too, keeping the character's speed. An input at no weight is neither played nor sampled, and keeps its time. Synchronised, every clip beneath it plays at one shared normalized time. Synchronise is a `Bool` input, so a graph input can switch it as the graph plays. |
| Layered Blend (`anim.layeredBlend`) | base; layer; weight; mask | Blends the layer over the base by the weight, joint by joint through a bone mask: an upper-body wave over a walk. Root motion and the sync group come from the base; the layer keeps its own time (see [Layers and additive poses](#layers-and-additive-poses)). |
| Additive (`anim.additive`) | base; additive; weight; mask | Adds an additive pose (a lean, a breath, a flinch) to the base, scaled by the weight and the mask. |
| Output Pose (`anim.output`) | pose | The graph's result: one per graph, its pose input linked. |

Poses flow along links of the pin type `anim.Pose`, which has no value of its own: a pose input can only be linked. Speed, time and weight are `Float` inputs, and a Blend's synchronise a `Bool` input, bound to the node's fields, so each is either a value written on the node or linked from a `graph.input` node, reading one of the graph's inputs, which gameplay (for now, the editor's properties panel) sets on each character. A node's clip is an input too, of the pin type `anim.Clip`: a `Guid` naming a clip asset, a pin type of its own so that a clip input links only to a clip, never to a Guid naming a mesh. Left unlinked, it is the clip chosen on the node, fixed when the graph is compiled. Linked to a clip graph input, it is whichever clip the character's Animator gives that input, so that one graph can serve characters that move alike but have clips of their own: a locomotion graph whose walk is a `Walk` input, given a soldier's walk on one character and a zombie's on another. An earlier version made the clip a property, so that every clip a graph plays was known when it was compiled and could be loaded before it first played; clip inputs give that up for clips chosen at run time, and the animation system copes with a clip that is still loading (see [In the scene](#in-the-scene)). The clip is saved as the same Guid either way, so graphs from before load unchanged.

The poses form a tree: each node's pose is used once. A Play Clip whose pose fed two blends would be asked to move its time on twice in one update, and which of the two times it ended with would depend on the order the blends were visited. Rather than give shared nodes a rule for that, the compiler refuses a pose used twice; a second Play Clip of the same clip does what was meant.

### Compiling

`CompileAnimationGraph` validates the graph, then follows the tree of poses down from the output, compiling each node it reaches into an `AnimationGraphNode`: a small struct of indices, its clip's index in the graph's list of clips (for a Blend, the indices of its two input nodes) and the slot of the number it reads. A node is added once its inputs have been, so inputs always come before the nodes that take them, as a skeleton's parents come before their children; the compiled graph's constructor checks this, and that no node is the input of two, so that following inputs from the root can neither loop nor reach a node twice, however the asset file was made. Nodes that do not lead to the output are left out, with a warning on each, since they cannot affect it. A node with no clip, and a pose used twice, are errors.

Every value a node reads is resolved here to a slot in one array of floats per instance, laid out as `[graph inputs | constants]`: a linked input reads its graph input's slot, an unlinked one a constant holding the value written on the node. Graph inputs are `Float` or `Bool` (`AnimationValueType`), and a `Bool` is held as 1 or 0 in a float slot, read as true when not zero. A second array of bools would make the slots carry their type, but would double the bookkeeping (two kinds of slot, two constant lists, two lookups by name) for one flag, and the Animator's values, saved in the scene as a map of name to number, would need a second map too. Instead each graph input keeps its type, so that tools can show a checkbox, and the compiled graph's constructor checks that a node reads only graph inputs of the type it expects; validation has already refused a link between pins of different types. The number of graph inputs is known before any node is compiled, so a constant's slot is final as soon as it is made, with no renumbering pass. Playing the graph then never asks where a value comes from, looks anything up by name, or touches a type-erased value.

Clips get **clip slots** of their own, in a second array, of `AssetId`s, laid out the same way: `[clip graph inputs | clips chosen on nodes]`. A Play Clip or Sample Clip names its clip slot. Clips are kept out of the float slots because an AssetId does not fit in a float, and because they are used differently: numbers are read as the graph plays, while clips must be found, loaded and checked against the skeleton by whoever plays the graph before it can play them. `GetClips` gives every slot's clip as authored (a clip input's default, which may be none: gameplay is then expected to give it one), and `GetClipInputs` the clip inputs' names. Nodes that choose the same clip share a slot; a clip input's slot is its own even when its default is that clip, since the input may be given another.

Unlike the math compiler (see [NodeGraph.md](NodeGraph.md#the-math-compiler-a-pattern-for-dataflow-compilers)), which evaluates every node in topological order, an animation graph is evaluated by recursion from its root. Large parts of a graph will be idle at any time (the states not active, the inputs of a blend at no weight), and evaluating them would waste work and, for a Play Clip, be wrong: its time would run on unseen. Compiling only what reaches the output, and walking down from the root, means only the nodes in use cost anything.

The compiled graph refers to clips by `AssetId` and to no skeleton, so one graph plays on any skeleton its clips were made for, and is never changed by playing it, so one copy serves every character. Its constructor checks its indices, so a damaged asset file is rejected when it is read rather than read out of bounds.

**Compiled as an asset.** The asset database compiles each `.pkgraph` source (importer `graph`) into an `AnimationGraphAsset` whose id is the source's own. A graph with errors fails to compile, listing every error, as a broken model does, and the last good version stays in use. Compiling at import, rather than when a character first plays the graph, means a broken graph is reported once, where it was made, instead of by every character that plays it, and the runtime never needs the node registry or the authored graph.

### Playing

An `AnimationGraphInstance` holds what changes as a graph plays: each Play Clip's normalized time (at the index the compiler gave it) and the graph input values, which start at the graph's defaults. Each update runs two passes from the root:

1. `Update` advances time: each Play Clip moves on by the step, as `AdvancePlayback` moves an Animator's clip, and adds the root motion and events of the stretch it passed over to the instance's results.
2. `EvaluatePose` samples each clip at its node's time into the joint-local pose.

Separating the passes keeps the cheap, branchy decisions apart from the heavy, uniform pose work. Synchronised blending will need it: a synchronised blend must work out its inputs' shared time before any of them is sampled. And a character no one can see can skip the second pass while its time goes on.

### Blending

`Animation/Blend.h` has the two blends, free functions on whole poses that know nothing of graphs. `BlendPoses` interpolates each part of each joint, joint-local: translation and scale linearly, rotation by normalized linear interpolation the shorter way round, as a clip interpolates between its frames. Nlerp rather than slerp: it turns a little faster mid-blend, which cannot be seen at the angles poses blend across, and it is cheaper and gives the same result whatever order several poses are blended in. `BlendRootMotion` blends the step of root motion each input made, but blends the direction and the distance apart, because interpolating movements in different directions shortens them: half of 1 m forwards and half of 1 m sideways is 0.71 m, so a character blending from walking to strafing would slow down by almost a third halfway through. Blending the direction, then scaling it to the interpolated distance, gives 1 m along the diagonal.

In a graph, a Blend's weight is clamped to [0, 1] and, within 0.001 of either end (`NegligibleBlendWeight`), the input that would not visibly contribute is skipped by both passes: not played, so a Play Clip blended out keeps its time and carries on from there when it is blended back in, and not sampled, which is where the time goes. Both passes make the same choice from the same weight, which holds as long as graph inputs are set before `Update`. The events of both inputs in use are reported, whatever their weights; filtering out events from inputs at a low weight, so that a fading walk does not fire footsteps, can come when there is a game to tune it for.

`EvaluatePose` evaluates a Blend depth first: input a into the Blend's own pose, input b into a pose buffer of the instance's, then blends the two into the Blend's pose. b's own blends use the buffers after b's, while a's are finished with before b starts and can share them, so the buffers form a stack whose depth is the deepest nesting of blends through b inputs. The compiled graph counts it (`GetPoseBufferCount`), and the instance keeps that many poses, allocated once for its skeleton, which is why `EvaluatePose` is not `const`.

### Synchronised blending

Unsynchronised, each Play Clip beneath a Blend keeps its own time, which suits poses that have nothing to do with each other, such as an idle and a wave. A walk and a run of different lengths blended that way drift apart, one's left foot landing as the other's right does. A Blend with **Synchronise** set plays every Play Clip beneath it at one shared normalized time, so contacts at the same fraction of each cycle happen together.

The outermost synchronised Blend keeps the shared time, in a state slot of its own, and starts a **sync group**: everything beneath it, nested Blends included, synchronised or not. In `Update` it first works out the group's **rate**, in clip lengths per second, by walking its subtree (`GetRate`): a Play Clip goes at its speed over its duration, so a 2 s walk at 0.5 and a 1 s run at 1, and a Blend goes at its inputs' rates blended by its weight, skipping an input at a negligible weight as playing does. It moves the shared time on by the rate times the step, with `AdvancePlayback` treating it as a one-second clip, and hands the stretch it played to its subtree. Each Play Clip there plays that stretch, not one of its own: it reports the events and root motion of the same span of normalized time, and is left at its end. Sample Clips have no time to keep, and neither contribute to the rate nor follow the group; a group of nothing that keeps time stays still.

**Switching synchronisation as it plays.** Synchronise is an input, so a `Bool` graph input can turn it on and off; every Blend therefore has a state slot for its shared time, whether or not it is ever synchronised, which costs a float per Blend and saves the compiler deciding. A Blend that does not start a group, being off or inside another's group, keeps its shared time following the Play Clip that leads its pose: the clip itself, or for a Blend, the leader of its heavier input (b at exactly half). When it is turned on, the group starts from there, so the clip that shows most carries on without a jump, and only the clips out of step with it are moved, as scrubbing moves them: nothing slides and no events fire. Turned off, each clip carries on from the group's time at its own rate. As with the weight, it must be set before `Update`, not between the passes.

A clip blended out keeps its old time, as unsynchronised. When it is blended back in, it is put at the group's time as scrubbing would put it, moving nothing and firing nothing, and plays on from there in step: events the group passed while it was out do not fire. The shared time loops only if every Play Clip in the group does (the compiler records this on the Blend), so a one-shot in a group stops the group at its end rather than restarting.

**Blending rates, not durations.** The brief, following Hazel, gives a group the weighted average of its clips' durations. A 2 s walk and a 1 s run, half and half, then last 1.5 s, a rate of 0.67, where blending rates gives 0.75. Both agree at weights 0 and 1, and neither is more right in between, since neither knows how the stride really changes. Rates were chosen because they cope with every speed: a paused clip has a rate of 0 but an infinite duration, and one playing backwards a negative rate that blends sensibly, where a negative duration would not.

This needs clips authored with their contacts at the same fractions of their cycles, as locomotion cycles normally are. **Sync markers**, named events matched between clips, lift that, and are a later step (see [AnimationBrief.md](AnimationBrief.md#synchronisation)).

### Layers and additive poses

A Blend mixes two poses of the whole character. Two more nodes put one pose *over* another: a **Layered Blend** replaces part of the base (the upper body waving while the legs walk), and an **Additive** adds a difference to it (a lean, or breathing, that works over whatever the base is doing). Both treat their two inputs unequally, and the base is in charge:

- **Root motion and time come from the base.** The character moves as its legs do; a wave layered over a walk must not drag it about, so the layer's root motion is dropped, though its events are reported. A sync group passes down only through the base, so the layer keeps its own time: a wave is not stretched to the walk's cycle. The rate, the leading clip and whether a group loops (`GetRate`, the leader, `AllPlayClipsLoop`) follow the base too.
- **A layer at no weight is skipped**, as a Blend's input is, neither played nor sampled. The base never is: it is the pose.
- **The pose buffers** grow the same way as for a Blend: the base is evaluated into the node's own pose and the layer into the next buffer.

**Bone masks.** A Layered Blend or Additive may name a bone mask, which gives each joint a weight from 0 to 1 that multiplies the node's weight: an upper-body mask is 1 from the spine up, 0 for the legs, and perhaps 0.5 on the lowest spine joint so the layer fades in rather than bending the character at one joint. A node without a mask applies to every joint. `BlendPoses` and `ApplyAdditive` take the per-joint weights as a span, empty for none, so they stay free functions on poses that know nothing of assets.

A mask is an asset of its own (`BoneMaskAsset`) rather than a list on the node, because the same upper-body mask serves every layer of every graph on that rig, and one edit should reach them all. It is authored as a `.pkmask` file in the Assets folder, JSON naming its skeleton and the weights of the joints it covers, and compiled by the `mask` importer. It names joints, not indices, as everything outside a skeleton's own data does: a skeleton compiled again from a re-exported model may number its joints differently, and a character on another skeleton of the same rig can share the mask. The skeleton it names is for the editor, to list its joints; the mask applies to any skeleton with joints of those names.

The compiled graph lists its masks as it lists its clips, in **mask slots** (`GetMasks`), one per distinct mask, and a node names its slot, or `NoBoneMask`. Turning names into a weight per joint is done once per mask and skeleton by the animation system (`ResolveBoneMask`), which hands the instance one span per slot as it hands it clips: a joint the mask does not name has a weight of 0, and names the skeleton lacks are reported once and left out. A mask that is still loading, or failed to, gives an empty span, and the node then leaves its layer out rather than applying it to every joint, which for an upper-body wave would move the legs too.

**Additive poses.** An additive pose holds, for each joint, the difference between a pose and a **reference pose**: what must be done to the reference to get the pose. For rotation `d = a · r⁻¹`, for translation `a − r`, and for scale `a / r`. `ApplyAdditive` adds it to a base, scaled by the weight: translation `base + w·d`, scale `base · lerp(1, d, w)`, and rotation `lerp(identity, d, w) · base`, where scaling a rotation toward identity is the same nlerp the blends use. The rotation difference is taken and applied on the parent's side of the joint's rotation, in the space the joint's rotation is expressed in, so a lean of the spine authored forward stays forward whichever way the spine is already turned by the base. Weight 0 leaves the base unchanged, and weight 1 over the reference gives back the authored pose exactly.

The difference is baked when the clip is imported, not computed as it plays: an **additive clip** (`Clip::IsAdditive`) stores differences rather than a pose, and costs no more to play than any other. Its import settings name the reference:

```json
"additive": { "reference": "frame", "clip": "Idle", "time": 0.0 }
```

The reference is either the skeleton's rest pose (`"rest"`, the default) or a frame of a clip of the same model (`"frame"`): the clip's own first frame when `clip` is left out, or another clip's, at `time` seconds. A reference other than the rest pose is what makes additives worth authoring: a lean made on top of the idle, whose difference from the idle is just the lean. Every reference is sampled before any clip is made additive, so a clip may be another's reference whatever order they are in. A reference clip that does not exist is reported, and the rest pose used instead. `MakeAdditiveClip` does the conversion, changing only the tracks the clip has: a joint the clip does not animate holds no difference. Sampling an additive clip therefore starts from identity, no difference, rather than from the rest pose.

**Additive kinds are checked by the compiler.** A pose input of an Additive's additive pin must be additive, and everything else must be a full pose. Rather than give poses a type of their own, the compiler passes the kind down as it compiles (the output wants a full pose; a Blend's and a Layered Blend's inputs are of the kind their node makes, as is an Additive's base; an Additive's additive input is additive) and records it on each node (`isAdditive`). So a Blend of two additive clips is a blended difference, which is what blending two leans should be. As clips can be chosen at run time, the kind of the clip played is checked when the graph plays: a clip of the wrong kind is treated as missing, and gives the rest pose where a full pose is wanted and no difference where an additive one is. Played on its own by an Animator, an additive clip is shown added to the rest pose.

The instance never loads anything, and holds no clip. It says which clip each clip slot plays (`GetClips`: the clip inputs' current clips, set with `SetClipInput`, then the clips chosen on nodes), and the clips are handed to each pass, one per slot, by whoever owns them: a null clip (none, still loading, or made for another skeleton) gives the rest pose and keeps its node's time where it is. A clip input given another clip changes what its nodes play, not where they are: a Play Clip keeps its normalized time, so one walk swapped for another carries on from the same point in its cycle. Holding pointers to clips would leave them dangling when a clip is recompiled and reloaded, which the editor does whenever a model is re-exported.

### In the scene

An `Animator` with a `Graph` plays it, and its `Clip`, `IsLooping` and `Time` are not used: the graph's nodes say what plays and how. Its `Speed` and `PlaybackRate` still apply, scaling the graph's time, so a tool can pause a graph as it pauses a clip. Without a graph, an Animator plays its clip as before, which suits a prop that only ever plays one.

The graph instances are runtime state, not part of the scene, so the `AnimationSystem` owns them, by the Animator's entity's `Id`. An instance is made the first time an Animator plays its graph once the graph has loaded, made again from the start when the Animator's graph changes or the graph is recompiled (`InvalidateAssets`), and dropped by the first update in which no Animator played it, because the Animator was removed, its entity destroyed, or its graph cleared. Each update, the system looks the instance's clips up afresh, checks each was made for the skeleton (reporting one that was not, once), and gives them to the instance. `FindGraphInstance` gives tools the instance, to show its state.

**Graph input values** are set on the Animator (`Animator::Inputs`, a map from input name to value), not on the instance: each update, the system gives every input of the graph the Animator's value for it, or the graph's default if the Animator has none. The Animator is part of the scene, so the values the editor sets are saved and undone with it, and gameplay sets them in the same place; play mode works on a copy of the scene, so nothing gameplay sets leaks back into it. Values are kept by name, so they survive the graph being recompiled, and only an Animator's own values are stored, so a graph's changed default reaches every Animator that has not set a value of its own. A value for an input the graph does not have (renamed, or removed) is kept, and ignored, so that undoing the change in the graph brings it back into use. Copying every input each update costs a map lookup per input, which is nothing beside evaluating the graph; a dirty flag would save it at the cost of something to keep in step.

**Clips for clip inputs** are set the same way, in `Animator::ClipInputs`, a map from input name to clip. `LoadAssets` waits for them along with the graph's own clips. A clip given while the graph plays loads in the background, which takes a few frames, and dropping the character to its rest pose for those frames, then snapping back, looks far worse than carrying on a moment longer: so each clip slot plays the clip it showed before until the new one has loaded (or failed to). The system remembers, per instance, the clip each slot last played, and moves a slot to its new clip when that is no longer loading. Events report the clip that was actually played.

**In the editor**, *New > Animation Graph* in the graph panel makes a graph, and saving it in the Assets folder compiles it. The graph panel shows the compiler's problems on the nodes they concern, not only validation's, so a Play Clip with no clip is marked before the file is saved. A node's clip is chosen by dragging a clip from the asset browser onto it in the node's properties, and cleared from its context menu. A Layered Blend's or Additive's mask is chosen by dropping a bone mask from the asset browser onto it. A graph source in the asset browser opens in the graph panel on a double-click, and is dragged onto an Animator's Graph row, or chosen there from the project's graphs, to play it. The properties panel lists the graph's inputs below the Animator section, and edits the Animator's values for them, a `Bool` input as a checkbox, and a clip input as the Animator's own clip is chosen: from the clips made for its skeleton, or dropped from the asset browser. A clip input's default, in the graph panel, is chosen by dropping a clip onto it.

### Debugging

A graph that does not do what was meant is hard to reason about from its pose alone: a wave that does not show might have a weight of 0, a mask still loading, or a clip of the wrong kind. So the graph panel shows a character's graph **as it plays**, on the nodes of the document:

- **What is in use.** Each node's share of the final pose is drawn on the links leaving it, thick and bright for all of it, thin and dim for a little, and a node at no share (blended out, so neither played nor sampled) is faded.
- **Time.** A Play Clip's or Sample Clip's normalized time, and a synchronised Blend's shared time, as a bar on the node.
- **Weights.** A node that takes poses shows its own weight as it is used (clamped), and whether a Blend is synchronised.
- **Inputs.** Graph input nodes show their input's value on the character, and a clip node fed by a clip input names the clip it is given.

The **Watch** combo above the graph chooses whose graph is shown: by default the selected character, if its Animator plays the graph, or else the first that does, so that opening a graph with one character in the scene just works; one character chosen from the list; or nobody. Characters are kept by their `Id`, which play mode keeps when it copies the scene. Characters play in the editor all the time, so a graph can be watched while the scene is edited as well as in play mode.

The runtime side is one read-only call, `AnimationGraphInstance::InspectNodes`, which gives each compiled node's `AnimationNodeState`: its share of the pose (the product of the weights on the way down from the root, making the same choices of inputs as the passes, so a node the passes skip has a share of 0), its time, its weight, and whether it is synchronised. It is computed when asked rather than recorded as the graph plays, so a graph nobody watches pays nothing, and it allocates, which a tool drawing once a frame does not mind. A bone mask is not counted in the share, as it weighs each joint differently; a layer whose mask cannot be used is left out of the pose though its share is not 0.

Compiled nodes are matched to the nodes drawn through `AnimationGraphNode::source`, the authored node each was compiled from. What plays is the graph as last compiled: the saved file or, if that failed to compile, the last version that did. Laid over a document that differs from it, its state would mislead (a node added since showing nothing, a relinked one showing its old share), so watching pauses while the document has unsaved changes or errors, and resumes once it is saved and compiles. The graph editor knows nothing of animation (see [NodeGraph.md](NodeGraph.md#the-editor)): the panel turns the instance's state into a `NodeDebugState` per node, a share, a progress and a line of text, which any kind of graph that runs could give.

Not yet: events and loops flashing on the nodes as they happen, a history of weights over the last seconds, and the active state and transition, which come with state machines.

**Bone masks** are made from a skeleton's context menu in the asset browser (*New Bone Mask*, beside its model) and edited when the `.pkmask` is selected: the skeleton is chosen by dropping one, and the mask's weights are edited on a tree of the skeleton's joints, one slider per joint, with a context menu that sets a joint and everything below it at once (the usual way to make an upper-body mask). Joints the mask names that the skeleton lacks are listed. *Apply* saves the file and compiles it, so every graph using the mask picks it up. A clip's import settings make it additive and choose its reference.

## On the GPU

The renderer skins each mesh instance in a compute pass into a vertex buffer of its own range, which every pass that draws the mesh then reads like any other vertices. See [SceneRenderer.md](SceneRenderer.md#skinned-meshes) for how.

Joint matrices go to the GPU as a 3×4 row-major matrix, 48 bytes each (`JointMatrix` in `SceneRenderer.cpp` and `Skinning.slang`): RTM's row-vector affine matrix transposed, so that each of the three rows gives one component of a transformed point and the always-(0, 0, 0, 1) column is dropped. The layout is written out field by field and checked with `static_assert`s on the C++ side, rather than copying RTM matrices and hoping they match.

## Seeing it

ModelViewer plays a model's first clip, looping, and lists the model's clips in its log. `--clip <name>` plays another (Fox has `Survey`, `Walk` and `Run`), and `--speed <factor>` plays it faster, slower or, negative, backwards. `--root-motion <joint>` extracts root motion from the joint named, and applies it: Quaternius' Universal Animation Library 2 (its root motion version) has a joint named `root` that carries its clips' movement, so `--clip Walk_Fwd_Loop --root-motion root` walks the character steadily forwards and away from the camera (pan to follow), and `Turn180_L` turns it on the spot, where without the option the walk snaps back at every loop. `--event <name>@<seconds>` adds an event to the clip, which the log reports each time it is passed. None of the Khronos samples has root motion: their walks are authored in place. In the editor, the properties panel's Animator section chooses the clip, speed and looping, and double-clicking a clip in the asset browser opens it in the **Clip Viewer**, which plays, pauses, steps and scrubs it on its model, and edits its events (see [Editor.md](Editor.md#panels-and-shared-state)).

`ModelViewer --show-skeleton` and the editor viewport's **Skeletons** checkbox draw every posed skeleton over the scene: a line from each joint to its parent, and each joint's axes (x red, y green, z blue) a quarter of its length long. The glTF samples BrainStem, CesiumMan and Fox are skinned and animated.

## Tests

- `tests/Animation/SkeletonTests.cpp`: parent ordering is enforced, model space rest poses combine joints with their parents and match `LocalToModel`, the inverse rest pose undoes the rest pose, joint lengths, finding joints by name.
- `tests/Animation/ClipTests.cpp`: bad frame counts, durations and track ranges are rejected; sampling is exact at frames, interpolates between them (rotations the shorter way round), holds constant tracks, keeps the rest pose for what is not animated whatever the pose held before, clamps outside the clip, and refuses a skeleton of another size. A clip made additive gives back the original over its reference, holds identity for what it does not animate, keeps its root track and events, and cannot be made additive twice.
- `tests/Animation/BoneMaskTests.cpp`: a mask resolves to a weight per joint by name, 0 for joints it does not name, clamped, with the names the skeleton lacks returned.
- `tests/Animation/PlaybackTests.cpp`: normalized time follows speed and duration; loops are counted, several in one step; playing backwards wraps at the start; a clip that does not loop stops and reports finishing once; a clip of no length, or a step of no time, stays put; a time set from outside is clamped. Events: kept in time order and refused outside their clip; passed after the start of a step and up to its end; every event of every loop, in order; latest first backwards; none for a span of no length.
- `tests/Animation/RootMotionTests.cpp`: extraction takes the masked translation from where the joint started and leaves the rest (a bob) in the pose; takes yaw out of a rotated root and leaves its tilt; is measured in model space through a rotated parent; with nothing masked changes nothing. The root track is checked and sampled between frames. Root motion over a span follows the track, forwards and backwards, is nothing for a span of no length, carries on across one or several loops, and turns with the character from one loop to the next.
- `tests/Asset/AnimationChannelTests.cpp`: glTF's linear, spherical, step and cubic spline interpolation.
- `tests/Asset/GltfImporterTests.cpp`: skins, inverse bind matrices, and joints and weights per vertex (normalised, with unweighted joints cleared); vertices bound to joints their skin lacks are rejected; animations keep their keys.
- `tests/Asset/ModelSplitterTests.cpp`: skins become skeletons, parents first, with the mesh's joints remapped; nodes between joints become joints; animations become clips at the sample rate, with constant tracks collapsed, a root joint scaled with the model, and channels on other nodes skipped.
- `tests/Animation/BlendTests.cpp`: blending poses at weights 0 and 1 gives the inputs, interpolates each part of each joint, takes rotations the shorter way round, works in place, and refuses poses of different sizes; a mask scales the weight per joint; an additive pose at weight 0 changes nothing, at weight 1 over its reference gives the pose it was made from, and applies its rotation on the parent's side; blending root motion keeps the character's speed between different directions, blends distances in one direction linearly, blends turning, and gives no movement for movements that cancel.
- `tests/Animation/AnimationGraphTests.cpp`: a Play Clip into the output compiles to one node reading a constant; graphs with no output, an unlinked output, or a node without a clip do not compile; nodes that do not lead to the output are left out with a warning. A Play Clip advances, loops and reports root motion and events; a Sample Clip follows a graph input and moves nothing; animation graphs allow only Float and Bool graph inputs, a Bool compiles as 1 or 0 and only where a Bool is read; a missing clip gives the rest pose and keeps its time; an empty graph gives the rest pose; compiled graphs check their indices. A Blend compiles its inputs before itself, a pose used twice does not compile, a Blend mixes poses and root motion and plays only the inputs it uses (an input blended out keeps its time, a weight beyond 1 counts as 1), nested blends get the pose buffers they need, and compiled graphs check their blends' inputs. A synchronised Blend keeps a time of its own, which loops only if all its clips do; plays its clips at one shared time at a blend of their rates (speeds included), with a clip blended back in rejoining at the shared time without moving the character; and keeps still with nothing beneath it to keep time. A Bool graph input turns a Blend's synchronisation on (from the leading clip's time, without moving the character) and off as it plays. A clip graph input gets a clip slot of its own, before the clips chosen on nodes (which share slots), and may have no default; an instance can give it another clip, which its Play Clip plays from the same normalized time; a clip input links only to a clip pin; compiled graphs check their clip inputs. An instance reports each node's share of the pose, its time and its weight, skipping the inputs the passes skip, and a synchronised Blend's shared time. A Layered Blend layers through its mask, takes root motion and its sync group from the base only, and leaves its layer out while its mask is unavailable; an Additive adds its additive input, needs an additive pose there and a full one elsewhere, and treats a clip of the wrong kind as missing; compiled graphs check their mask slots.
- `tests/Asset/AssetFileTests.cpp`: skeletons, clips (additive ones too), animation graphs (with layers and masks), bone masks, mesh skins and model skeletons with their clips round-trip; skins that disagree with their mesh, and clips with tracks out of range, are rejected.
- `tests/Asset/AssetDatabaseTests.cpp`: a graph file with errors fails to compile, saying why, and compiles into an animation graph asset once fixed; additive import settings are saved in the meta file; a `.pkmask` compiles into a bone mask asset.
- `tests/Asset/BoneMaskFileTests.cpp`: bone mask files round-trip, sorted by joint name, and files that are not bone masks, or hold weights outside [0, 1], are rejected.
- `tests/Asset/ModelSplitterTests.cpp` (additive): clips made additive against the rest pose, their own first frame or another clip's frame, with a missing reference clip falling back to the rest pose.
- `tests/Scene/SceneTests.cpp`: instantiating a skinned model creates no joint entities, puts the skeleton's pose where it hangs, moves the skinned mesh below it, and puts the Animator on the model's root entity, playing its first clip; the animation system plays, pauses and reverses a clip, and leaves the skeleton at rest without a clip, or without an Animator at all; it reports root motion and events, moves the model's root entity by the root motion when asked, carries on across a loop, and reports neither after scrubbing. Root motion from a skeleton hanging from a rotated, centimetre-scaled armature moves the skeleton exactly as applying it to the armature would, turns it about the skeleton's origin, and is applied unchanged without a skeleton. An Animator plays the skeleton on its own entity first, then the first below it, but not one below another Animator. An Animator with a graph plays the graph rather than its clip, at the Animator's speed, gives tools its instance, gives the graph's inputs the Animator's values or the graph's defaults, drops the instance when the graph is cleared, and leaves the skeleton at rest when the graph's clip is missing. A graph's clip inputs play the Animator's clips for them, or nothing without one, or with one that fails to load.
- `tests/Scene/SceneSerializerTests.cpp`: a `SkeletonPose` saves its skeleton and an Animator its clip, speed, looping, graph input values and clip input clips (sorted by name), without their runtime state; graph input values that are not an object of numbers are rejected.

## Not yet

The rest of the brief's build order, starting with blend spaces, state machines, IK and retargeting. Closer to what exists:

- **Nodes that compute numbers.** A value input takes a graph input or a value written on the node; arithmetic between them (scaling a speed, say) needs math nodes in animation graphs.
- **Graph input hints at run time.** A compiled graph keeps its inputs' names and defaults, but not their limits and units, so the properties panel edits them as plain numbers.
- **Carrying state over** when a graph is recompiled while it plays (graph input values by name), which the brief plans with state machines.

- **Root motion in the editor.** Characters play in place while a scene is edited (see [Root motion](#root-motion)). A play mode, which runs a copy of the scene, is where they will move.
- **A character controller** to hand root motion to, once there is physics, rather than writing it straight to the Transform. The animation system should go on producing the motion in the target's space; the physics subsystem, not animation, should decide how a target with a controller takes it.
- **Dispatching events** to scripts and audio, which do not exist yet. Events are listed on the Animator for whatever reads them.
- **A preview of the extracted root motion path** in the clip import settings.

- **Animating ordinary entities.** Channels moving nodes that are not joints (a door, a prop, the node a skeleton hangs from) are skipped on import, and reported. BrainStem has one.
- **Choosing an animation's time span.** A clip runs from its animation's first key to its last. Clips whose first key is not at 0 start at that key, which is usually what is wanted, but cannot be told otherwise yet.
- **Sockets**, so that objects follow joints.
- **The skeleton view's selection**: highlighting the selected joint, which needs joints to be selectable in the editor.
- **Checking `JointMatrix` against Slang reflection.** The brief asks for the layout to be verified against the compiled shader. The engine has no shader reflection yet (see [Renderer.md](Renderer.md#current-limitations-and-next-steps)), so the C++ side is checked with `static_assert`s and the shader side by its comments.
- **More than four joints per vertex** (`JOINTS_1`/`WEIGHTS_1`), which is reported and ignored.
- **Morph targets.**
