# Animation

This document describes Pikzel's skeletal animation as it stands: skeletons and skins imported from glTF, the `Animator` that poses a skeleton in a scene, and skinning on the GPU. The design it is heading towards (clips, blending, animation graphs, IK, retargeting) is set out in [AnimationBrief.md](AnimationBrief.md), whose sections move here as they are built. So far that is the first step of its build order: a character can be imported and drawn in its rest pose, and its skeleton shown.

## Pieces

| Type / function | Header | Responsibility |
|---|---|---|
| `Skeleton`, `LocalToModel`, `NoParent` | `Animation/Skeleton.h` | A hierarchy of joints and its rest pose, with derived data computed once. |
| `SkinVertex`, `SkinData` | `Asset/ModelData.h` | A vertex's joints and weights, and a glTF skin, as the importer reads them. |
| `SkeletonAsset`, `MeshSkin`, `ModelSkeleton` | `Asset/AssetTypes.h` | The skeleton asset, a mesh's binding to a skeleton, and which of a model's nodes are joints. |
| `SplitModel` | `Asset/ModelSplitter.h` | Turns glTF skins into skeleton assets and mesh skins (see [AssetSystem.md](AssetSystem.md#skeletons)). |
| `Animator` | `Scene/Components/Animator.h` | Poses a skeleton, and the skinned meshes bound to it, in a scene. |
| `AnimationSystem` | `Scene/AnimationSystem.h` | Works out each `Animator`'s pose every frame. |
| `SceneRenderer` | `Renderer/SceneRenderer.h` | Skins meshes in a compute pass, and draws skeletons (see [SceneRenderer.md](SceneRenderer.md#skinned-meshes)). |

`Animation/` depends on RTM and nothing else in the engine: no scene, renderer or asset manager. `AnimationSystem` in `Scene/` is where it meets them.

## Data flow

```
glTF skins ──ImportGltf──► SkinData + SkinVertex per vertex
                              │
                    SplitModel│ skins ──► skeletons (joints parents first)
                              ▼
          SkeletonAsset, MeshAsset::skin, ModelAsset::skeletons
                              │
            InstantiateModel  │ joints become no entities; an Animator per skeleton
                              ▼
   each frame:  AnimationSystem::Update ──► Animator::ModelPose
                              │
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

## In the scene

**Joints are not entities.** `InstantiateModel` turns a model's nodes into entities, except for joints: those are part of their skeleton. The skeleton gets an `Animator`, on the entity of the node its root joint hangs from (the model's root entity, if the root joint is a root node), so that the skeleton is placed exactly as it was in the model. The pose lives in the `Animator` and is read from there by whatever needs it.

Joints as entities would make attaching an object to a hand trivial (parent it to the hand's entity) and let the editor select joints like anything else. But every joint of every character would go through the transform hierarchy each frame, the pose would make a round trip through the ECS on its way to the GPU, and a character's dozens of joints would crowd the hierarchy panel. Attaching things to joints is what **sockets** will be for: a component naming an Animator, a joint and an offset, which the animation system resolves after posing. The editor shows joints through the skeleton view instead.

Until sockets exist, nodes below a joint that are not joints themselves (a prop in a hand, say), and meshes or lights on joints, become entities under the Animator's entity, where the joints' rest pose puts them. They do not follow the joints, and `InstantiateModel` says how many there are.

A skinned mesh is drawn by the nearest `Animator` at or above its entity that has a pose of the mesh's skeleton. glTF often places a skinned mesh beside its skeleton rather than below it, so `InstantiateModel` moves such meshes below their Animator's entity. That costs nothing in where the mesh is drawn: glTF ignores a skinned mesh node's own transform, since its joints place every vertex, and so does the engine.

`Animator::Skeleton` is the only saved field. It is set from the model rather than chosen by hand, and kept so that a character goes on working if its meshes are swapped for others bound to the same skeleton. `ModelPose` and `PoseSkeleton` are runtime state.

## The animation system

`AnimationSystem` updates every `Animator` in a scene: it finds the Animator's skeleton through the `AssetManager` (loading it in the background the first time) and writes its pose to `Animator::ModelPose`, each joint in the skeleton's model space. For now the pose is always the rest pose. An Animator whose skeleton has not loaded has no pose, and its meshes are not drawn until it has, as a mesh is not drawn before its materials are ready.

Call `Update` once a frame, before `Scene::UpdateWorldTransforms` (root motion will change Transforms) and before rendering. `LoadAssets` waits for a scene's skeletons, for when a scene is opened, and `InvalidateAssets` and `ReleaseAssets` work as the renderer's do. ModelViewer and the editor both own one.

## On the GPU

The renderer skins each mesh instance in a compute pass into a vertex buffer of its own range, which every pass that draws the mesh then reads like any other vertices. See [SceneRenderer.md](SceneRenderer.md#skinned-meshes) for how.

Joint matrices go to the GPU as a 3×4 row-major matrix, 48 bytes each (`JointMatrix` in `SceneRenderer.cpp` and `Skinning.slang`): RTM's row-vector affine matrix transposed, so that each of the three rows gives one component of a transformed point and the always-(0, 0, 0, 1) column is dropped. The layout is written out field by field and checked with `static_assert`s on the C++ side, rather than copying RTM matrices and hoping they match.

## Seeing it

`ModelViewer --show-skeleton` and the editor viewport's **Skeletons** checkbox draw every posed skeleton over the scene: a line from each joint to its parent, and each joint's axes (x red, y green, z blue) a quarter of its length long. The glTF samples BrainStem, CesiumMan and Fox are skinned.

## Tests

- `tests/Animation/SkeletonTests.cpp`: parent ordering is enforced, model space rest poses combine joints with their parents and match `LocalToModel`, the inverse rest pose undoes the rest pose, joint lengths, finding joints by name.
- `tests/Asset/GltfImporterTests.cpp`: skins, inverse bind matrices, and joints and weights per vertex (normalised, with unweighted joints cleared); vertices bound to joints their skin lacks are rejected.
- `tests/Asset/ModelSplitterTests.cpp`: skins become skeletons, parents first, with the mesh's joints remapped; nodes between joints become joints.
- `tests/Asset/AssetFileTests.cpp`: skeletons, mesh skins and model skeletons round-trip; skins that disagree with their mesh are rejected.
- `tests/Scene/SceneTests.cpp`: instantiating a skinned model creates no joint entities, puts the Animator where the skeleton hangs, and moves the skinned mesh below it.

## Not yet

The rest of the brief's build order, starting with clips: sampling and playback, then blending, graphs, root motion, IK and retargeting. Closer to what exists:

- **Sockets**, so that objects follow joints.
- **The skeleton view's selection**: highlighting the selected joint, which needs joints to be selectable in the editor.
- **Checking `JointMatrix` against Slang reflection.** The brief asks for the layout to be verified against the compiled shader. The engine has no shader reflection yet (see [Renderer.md](Renderer.md#current-limitations-and-next-steps)), so the C++ side is checked with `static_assert`s and the shader side by its comments.
- **More than four joints per vertex** (`JOINTS_1`/`WEIGHTS_1`), which is reported and ignored.
- **Morph targets.**
