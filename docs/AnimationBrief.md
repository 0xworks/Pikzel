# Animation Brief

This brief sets out the design of Pikzel's animation subsystem: what it must do, how it is divided, the main data structures and algorithms, and the order in which to build it. It is a plan for implementation, not documentation of existing code. As each part lands, its documentation moves into a subsystem document (`docs/Animation.md`) and this brief is retired, as the node graph brief was.

Several ideas below come from Hazel's animation system (`Hazel/src/Hazel/Animation`), which used a similar technology stack (RTM, the Animation Compression Library, glTF-style assets). Where an idea is taken from it, the brief says what made it worth keeping; where Hazel went wrong, the brief says what to do instead and why.

## Goals

- Skeletal animation of glTF characters, skinned on the GPU, from clip playback through to layered, blended, state-driven animation graphs.
- Animation graphs authored in the existing node graph framework (`Pikzel/Graph`) and compiled to a fast runtime form, following the pattern the math compiler established.
- Root motion, animation events, synchronised blending, blend spaces, masks and additive layers.
- IK and procedural adjustments as graph nodes, backed by an IK subsystem that is usable on its own.
- Retargeting between skeletons with different proportions and bone names.
- Evaluation that runs headlessly (no graphics device), touches no asset manager or scene during evaluation, and can run one character per job once the job system exists.

Non-goals for now: motion matching, physics-driven animation (ragdoll blending), facial animation beyond morph target weights, and animation compression beyond what ACL provides. The design should not prevent them, but nothing is built speculatively for them.

## Subsystem layout

```
src/Pikzel/Animation/      Runtime: Skeleton, Pose, Clip sampling, blending, graph compiler and instance
src/Pikzel/IK/             Runtime: IK solvers, independent of animation graphs
src/Pikzel/Asset/          Import: glTF skins and animations -> Skeleton, Skin and Clip assets
src/Pikzel/Scene/          Components: Animator, and the system that updates it
src/Pikzel/Renderer/       Skinning: joint matrices -> skinned vertices
src/PikzelImGui/           Editor: preview, timeline, skeleton debug draw, graph debugging
```

`Animation` depends on `Core`, `Graph` and RTM. It does not depend on `Scene`, `Renderer` or `Asset`'s manager: the scene system hands it resolved clips and skeletons, and takes back a pose. This keeps animation testable with Catch2 alone and usable by the asset compiler (for example, to bake retargeted clips).

## Core data

### Skeleton

A skeleton is the hierarchy of joints that a pose describes. It is stored as parallel arrays (structure of arrays), indexed by joint:

```cpp
struct Skeleton {
   std::vector<std::string> jointNames;
   std::vector<uint16_t> parents;           // NoParent for roots
   std::vector<rtm::qvvf> restPose;         // joint-local (relative to parent)

   // Derived once, after loading:
   std::vector<rtm::qvvf> modelRestPose;        // joint -> model space
   std::vector<rtm::qvvf> inverseModelRestPose;
   std::vector<float> jointLengths;             // for debug drawing and IK
};
```

**Parents come before children.** The importer orders joints so that `parents[i] < i` for every joint. Converting a pose from joint-local to model space is then a single forward loop with no recursion and no visited flags, and so is any per-joint pass that needs its parent's result. Hazel relied on this ordering implicitly; Pikzel should make it an asserted invariant of `Skeleton`, checked once when it is built.

**Derived data is computed once.** Model-space rest transforms and their inverses are needed by retargeting, additive blending and IK every frame; computing them on load is cheap and removes repeated hierarchy walks. Joint lengths (distance to the first child, half the parent's length for leaf joints, since a leaf has no child to measure to) are what a skeleton debug view draws and what IK chains need.

**Skeleton is separate from mesh.** glTF puts joints in the node hierarchy and lists, per skin, which nodes a mesh is bound to and their inverse bind matrices. Pikzel separates:

- **Skeleton asset**: joints, hierarchy and rest pose, derived from the glTF nodes a skin uses (plus their ancestors up to a common root). It is a sub-asset produced automatically when a model is imported, like the model's meshes and materials, and is never imported or managed by hand. Skins in one file that use the same joints share one skeleton.
- **Skin**: per skinned mesh, the mapping from the mesh's joint indices to skeleton joint indices, and the inverse bind matrices. A skin belongs to a mesh asset.
- **Clip asset**: refers to the skeleton it was authored for.

Several meshes (body, head, clothing) can then share one skeleton and one pose, which is how characters are usually assembled. Clips are stored in their skeleton's joint order, and the asset compiler can process them without a mesh.

**Hazel had a skeleton asset and removed it.** It started as a Skeleton asset, was renamed Rig with the intention of adding IK chains and joint constraints, and was then removed (commit `10c8b3e`), with clips and graphs linked to a mesh and the skeleton read from it. By then the Rig held nothing of its own: it was a handle to the source file that the user had to import and keep track of separately. And because Hazel had just added retargeting to whatever skeleton a graph runs on, binding a graph to one authored rig was in the way of playing it on other meshes. Pikzel keeps the skeleton as an asset but avoids both problems: it is created automatically on import rather than by hand, and a graph's skeleton is only a reference that its joint names come from, not a requirement on the characters it drives (see *Retargeting*). Data such as IK chains, joint limits and retarget profiles is added beside the skeleton when there is real content for it, not reserved for in advance.

### Transforms

Use `rtm::qvvf` (rotation, translation, non-uniform scale) directly for joint transforms, matching the scene's `Transform` and RTM's own blend and multiply functions. Hazel defined its own uniform-scale `Transform` struct and later noted it should switch to RTM's type; Pikzel starts there. Non-uniform scale costs a little and glTF allows it, and squash-and-stretch rigs use it.

Joint transforms combine part by part (`rtm::qvv_mul`), consistent with `CombineTransforms` in `Scene/Components/Transform.h`, so a pose and the scene agree about what a hierarchy of transforms means.

### Pose

A pose is one transform per joint, in joint-local space, plus the root motion delta for the update that produced it:

```cpp
struct Pose {
   std::span<rtm::qvvf> joints;     // joint-local, one per skeleton joint
   rtm::qvvf rootMotion;            // movement of the character this update
};
```

Hazel stored root motion as an extra "track 0" in front of the joints, so every joint access was `index + 1`, a source of off-by-one bugs and comments warning about it. It also allocated a pose's joints in memory trailing the struct, to fit a type-erased value system. Pikzel keeps root motion as a named field and joints as an ordinary span.

**Pose memory.** The joints' storage comes from the graph instance, not from each pose: the compiler knows how many poses are alive at once (see *Compiling*), so an instance allocates one block for all of them when created and never allocates during evaluation. Poses are passed by reference to their storage, never copied between nodes.

**Poses start at the rest pose.** A clip need not animate every joint, and sampling writes only the joints it has tracks for, so a pose is reset to the skeleton's rest pose before a clip is sampled into it. This was an important detail in Hazel, noted at every sampling site; Pikzel puts it in one function, `SampleClip`, so callers cannot forget.

## Clips

### Import

The glTF importer reads animations into **clips**. glTF stores per-node channels with linear, step or cubic-spline interpolation and independent key times per channel. The importer resamples every channel at a fixed rate (30 Hz default, an import setting) into one transform per joint per frame. Resampling makes all three interpolation modes, and channels with different key times, into one uniform representation, which simplifies everything downstream and is what compression needs.

Import settings per clip:

- **Root motion extraction**: which joint carries the character's movement (usually the hips or a dedicated root), and a per-axis mask for translation and rotation (typically extract horizontal translation and yaw, leave vertical translation and pitch/roll in the pose). Extracted motion is removed from the joint and stored as a separate root track.
- **Discard root motion**: make the clip "in place" by removing the extracted motion and keeping nothing, for clips whose movement the game drives itself.
- **Additive reference**: for additive clips, the pose they are relative to (first frame of the clip, a frame of another clip, or the rest pose). Hazel always used the rest pose; a chosen reference pose is more useful (an additive lean authored on top of an idle) and costs nothing extra at runtime, since the difference is baked at import.
- **Events** (see *Events*).

Clips are stored with the skeleton's joint order, so sampling writes straight into a pose without any name lookup.

Root motion extraction happens at import, not at runtime, so the runtime only ever sees "joint tracks" and "root track". Hazel did the same, with the same masks, and it worked well.

### Storage and compression

Start with **uncompressed resampled frames**: per joint per frame, rotation (quaternion), translation and scale, with constant tracks collapsed to a single value. Sampling is then: find the two frames around the time, interpolate (lerp translation and scale, normalized-lerp rotation, with hemisphere correction), write into the pose. This is short, obviously correct, and the version worth studying first.

The **Animation Compression Library** (ACL, by RTM's author) is the natural next step and was used by Hazel with good results. It compresses clips to a fraction of their size with bounded error, and decompresses into a caller-supplied writer. Two things to keep from that integration:

- Keep ACL types out of the public headers. The clip holds its compressed data opaquely, and only `ClipSampling.cpp` includes ACL.
- Write through a track writer that skips "default" (rest pose) tracks, relying on the pose already being at rest, so constant tracks cost nothing.

Introduce ACL behind the same `SampleClip(const Clip&, float time, Pose& pose)` function, as a compression option on import, once there are enough clips for size to matter. The uncompressed path remains as the reference implementation and for tests.

### Time

A clip player keeps time as **normalized time** in [0, 1] (fraction of the clip's duration), not seconds. Synchronisation (below) compares and transfers normalized time between clips of different lengths, and looping is a wrap of [0, 1]. This was Hazel's convention throughout its nodes and should be kept.

Playback handles:

- **Looping and finishing.** A large step can loop more than once (count the wraps, and fire events for each). A non-looping clip clamps at the end and reports that it finished.
- **Negative speed.** Playing backwards is valid; wraps and finishing happen at 0 instead of 1.
- **Offset changes.** Changing the start offset of a playing clip shifts its time without firing loop events.

### Root motion during playback

Root motion for an update is the change in the root track between the previous and current time, expressed relative to the previous root transform. The cases that need care, each of which Hazel handled explicitly and documented:

1. **Looping forwards**: motion = (end − previous) + (current − start), using the root transform at the clip's end, stored with the clip at import so it need not be sampled.
2. **Looping backwards**: the mirror of the above.
3. **Several loops in one update**: add a whole clip's motion per extra loop.
4. **Scrubbing** (the editor setting time directly): produce no root motion, so scrubbing a preview does not move the character.

Root motion is put in the pose and blended with it, then applied to the character's entity, or handed to a character controller once physics exists, rotated from the root joint's frame into the entity's frame.

## Blending

Blending functions work on whole poses and are free functions in `Animation/Blend.h`:

- **Interpolate** two poses by weight: lerp translation and scale, normalized lerp of rotation with the shortest-path sign fix. Normalized lerp rather than slerp because blend weights are rarely exact and nlerp is cheaper and commutative across several poses; the difference at the angles poses blend between is negligible.
- **Root motion blending preserves speed.** Lerping two root motion vectors pointing in different directions (forward and strafe) shortens the result, so a character slows down mid-blend. Hazel blended direction and magnitude separately: lerp the vectors, normalize, then scale by the lerped lengths. Keep this, and document it with the forward/strafe example, because the artefact is easy to miss in testing and obvious in play.
- **Additive**: `result = base + weight × (additive − reference)`, where the clip already stores `additive − reference` from import, so the runtime is `base ∘ scaled(delta)`: translation added, rotation multiplied by the delta's rotation scaled toward identity, scale multiplied.
- **Masked blending** by a per-joint weight array (a **bone mask**), rather than by "this joint and everything under it". Hazel masked from a single joint downward by relying on joints being stored depth-first, so a subtree was a contiguous range; that breaks for masks like "both arms but not the spine", and depends on an ordering the importer may not guarantee. A per-joint weight array covers every case, allows soft edges (spine joints at 0.3, 0.6, 1.0), and is just as fast. Masks are small assets edited against a skeleton, but they store their weights by joint name, not by index, so that like any other joint reference they can be resolved and remapped for a character whose skeleton differs (see *Retargeting*).

**Skipping negligible weights.** A blend whose weight is near 0 or 1 does not evaluate the side that does not contribute. Blend spaces skip any sample below a minimum weight (Hazel used 1%). This saves sampling clips that would not visibly change the result, and matters more than micro-optimising the blend itself.

## Synchronisation

Blending a walk and a run only looks right if their feet move together. Two clips are **synchronised** when they play at the same normalized time, so a contact in one coincides with the contact in the other even though their durations differ.

A synchronised blend's duration is the weighted average of its inputs' durations, and its normalized time advances by `deltaTime / blendedDuration`; every input is then sampled at that one normalized time. An unsynchronised blend lets each input keep its own time.

Transitions in state machines can also synchronise: the destination state starts at the source's normalized time instead of at zero.

This is Hazel's model, and is enough for locomotion between similar cycles. Its limitation is that cycles must be authored with their contacts at the same normalized times. **Sync markers** (named events such as left-foot-down, matched between clips) lift that limitation and are the documented next step, not part of the first version.

*Done, as a Synchronise option on blend space nodes (first on a two-pose Blend node, since replaced by Blend Space 1D), with one change: a group's time advances at the weighted average of its clips' rates (speed / duration) rather than the inverse of their averaged durations, which copes with paused and reversed clips, and each sample can be left out of its blend space's synchronisation, for an idle among walks (see [Animation.md](Animation.md#synchronised-blending)).*

## Animation graphs

Animation graphs are authored with the node graph framework (`docs/NodeGraph.md`) and compiled by an animation compiler, following the math compiler's pattern: a **compiled graph** shared by every character using it, and a **graph instance** per character holding all mutable state.

### What Hazel did, and what to change

Hazel's runtime instantiated the graph as a tree of heap-allocated node objects, each with a virtual `Process` function, inputs and outputs held in hash maps keyed by name, values stored in a type-erased value library, events as `std::function` callbacks, and default input values as static members of each node type. It worked, and its node behaviours are worth copying, but the runtime form had costs that Pikzel's graph framework was designed to avoid:

- Every character got its own copy of every node object, so memory and creation time scaled with graph size × character count.
- Name-keyed maps and type-erased values meant lookups and casts on every evaluation.
- Static default values were global mutable state shared by all graphs.
- Nodes looked clips up in the asset manager during evaluation.
- Renaming a node's member broke saved graphs ("changing the names of these variables will break saved graphs"), which Pikzel's migrations now handle.

Pikzel keeps the node catalogue and behaviours, and changes the runtime form.

### Graph kinds and pin types

- Graph kinds: `anim` (a blend tree, acyclic), `anim.states` (a state machine, cyclic, links carry transition properties), `anim.transition` (a condition graph that produces a Bool).
- Pin types: `anim.Pose`, plus the core value types (`Float`, `Bool`, `Uint32`, `Vec3`) and `anim.Clip` (an asset reference) and `anim.Joint` (a joint of the skeleton the graph runs on).

A distinct `anim.Joint` pin type, rather than a plain integer, was a good idea in Hazel: every joint reference can be found, validated and remapped when the graph is used with another skeleton. Joint references are saved by name and resolved to indices when an instance is created for a character (see *Compiling*).

**A graph has a reference skeleton, but does not require it.** Each graph saves a reference skeleton: the one it is previewed on in the editor, and the one whose names its joint references (IK targets, masks, aim bones) are written in. The skeleton a graph actually runs on is the character's, which may be a different one. When they differ, the graph's joint references are remapped from the reference skeleton to the character's through the same joint map used to retarget clips, so a reference to `mixamorig:LeftHand` still finds a rig's `hand_l`. Hazel did this by linking each graph to the mesh it was authored on and remapping joint inputs when the graph ran on another mesh (commit `8c566b26`); Pikzel refers to the skeleton directly rather than going through a mesh.

### Node catalogue (first version)

| Node | Purpose |
|---|---|
| Clip Player | Plays a clip: speed, loop, start offset; outputs pose; reports loop and finish |
| Sample Clip | Samples a clip at a given normalized time (for aim offsets and scrubbing-driven poses) |
| Blend | Interpolates two poses by weight, optionally synchronised |
| Ranged Blend | Blends N clips by where a parameter falls among their positions (1D blend space) |
| Blend Space 2D | Blends clips placed in a 2D parameter space (see below) |
| Additive | Applies an additive pose to a base, by weight and optional mask |
| Layered Blend | Blends a pose over a base through a bone mask (upper-body layer) |
| Conditional Blend | Cross-fades between two poses when a Bool changes, over a duration |
| One Shot | Plays a clip over a base once when triggered, blending in and out |
| State Machine | Owns an `anim.states` child graph (see below) |
| Aim IK, Two-Bone IK, Look At | Procedural adjustments, delegating to `Pikzel/IK` |
| Math and logic | Compare, and/or, arithmetic on parameters, for transition conditions |

Each of these existed in Hazel and proved useful in practice; One Shot and Conditional Blend in particular cover common gameplay needs (a hit reaction, a crouch toggle) without building a state machine.

### Blend space 2D

Clips are placed at points in a 2D parameter space (for example, speed and direction). At compile time the points are **Delaunay-triangulated**. At runtime the input point is located in a triangle and the three clips are blended by its **barycentric coordinates**. Points outside the triangulation are projected to the closest point on the closest triangle edge. If every point is collinear, there are no triangles, and the blend falls back to the closest segment of the sorted line, as in a 1D blend.

Hazel also **smoothed the input**: the blend position moves toward the input at a set rate per axis rather than jumping, which prevents pops when a gameplay parameter snaps. Keep this as a node option (rate 0 = no smoothing). Critically damped springs are a better smoothing function than a linear rate and should replace it when there is a reason to; the simple version is easier to understand first.

The triangulation and the barycentric lookup are good candidates for detailed documentation and unit tests: weights always sum to one, are all non-negative inside the hull, and reproduce a sample's clip exactly at its point.

### State machines

A State Machine node owns an `anim.states` child graph. Its nodes are **states**; its links are **transitions**, with link properties (duration, synchronise, blend curve) declared by the graph kind, as the node graph framework already supports.

- A **State** owns an `anim` child graph whose output is the state's pose. A **Clip State** (Hazel's "quick state") plays one clip with no child graph, which is most states in practice and keeps graphs small.
- A transition owns an `anim.transition` child graph that decides when it fires. An **automatic** transition fires when the source state is within the transition's duration of its end, for "play this, then that".
- **During a transition**, both states are evaluated and their poses blended by the transition's progress. A transition that completes partway through an update carries the remaining time into the destination state, so a 0.5 s transition updated by 0.7 s leaves the destination 0.2 s in rather than losing time.
- State machines nest: a state's graph can contain another state machine.

**Only active states are evaluated.** Inactive states cost nothing, which is the main reason a state machine is cheaper than a blend tree with the same clips.

Transitions are evaluated in a fixed priority order (their order in the graph, adjustable in the editor), and at most one fires per update from a given state. Interrupting a transition with another is the first refinement to add when needed; the first version does not allow it.

### Compiling

Unlike the math graph, an animation graph cannot be evaluated as a flat topological loop over every node, because large parts of it are inactive at any time (non-current states, zero-weight blend inputs), and evaluating them would be wasteful and, for clip players, wrong (their time would advance).

The compiled form is therefore a **tree of nodes in flat arrays**, evaluated by recursion from the output:

- Each runtime node is a small struct of indices: its inputs' node indices, its value slots, and its state offset in the instance. Node types are an enum and evaluation is a `switch`, or a per-type function pointer as in the math compiler, not virtual calls on heap objects.
- **Graph inputs and value inputs** (floats, bools) are resolved to slots in the instance, as in the math compiler, so evaluation does no lookups.
- **Clips and joints** are resolved when the instance is created, not when compiling, so the compiled graph is independent of any skeleton. Clip asset handles are held by the instance, so evaluation never touches the asset manager, and joint names become indices against the character's skeleton, through the joint map from the graph's reference skeleton when the two differ. If a joint the graph names has no match in that skeleton, the instance is not created and the problem is reported as a diagnostic, as Hazel did: a graph silently missing an IK target or mask joint would not behave as authored, and the failure would be hard to trace.
- **Pose buffers** are assigned by the compiler: it computes the maximum number of poses alive at once along any evaluation path and gives each pose output a buffer index, reusing buffers whose values are no longer needed. The instance allocates that many poses once.
- **Per-node state** (clip times, the current state of a state machine, transition progress, smoothed blend-space positions) lives in the instance, at offsets the compiler assigns. The compiled graph is never written to during evaluation, so it can be shared across characters and threads.

### Evaluation phases

Each update runs in two passes:

1. **Update**: from the root, compute weights, advance times, fire transitions and events, and decide what is active. Synchronised groups are resolved here, since a sync group's time must be known before any of its members are sampled.
2. **Evaluate poses**: from the root, sample active clips and blend into the assigned pose buffers.

Separating the passes keeps time and decision logic (cheap, branchy) apart from pose work (heavy, data-parallel), makes synchronisation straightforward, and allows the pose pass to be skipped or reduced when a character is off screen (still advancing time so it is in the right place when it reappears). Hazel combined both in one `Process` call per node and had to special-case synchronisation through each node's duration and time getters.

A recorded list of pose operations from the update pass (sample this clip into buffer 2, blend buffers 2 and 3 into 1) is a natural refinement for threading and LOD, but recursion over the compiled tree is clearer and should come first.

### Hot reload

When a graph asset is recompiled in the editor, instances are rebuilt from the new compiled graph and carry over what they can: graph input values by name, and the current state of state machines by state node id. Hazel did this (`Init(oldGraph)`), and it is what makes graph editing pleasant while a scene is playing.

## Events

Two kinds of events leave the animation system:

- **Clip events**, authored as named markers at times in a clip (footstep, weapon release), stored with the clip at import.
- **Graph events**: loop and finish of players, state entered and exited.

An update collects the events it crosses into a list on the instance: crossing detection follows the same loop-and-reverse logic as playback, and events from states blended at low weight can be filtered by a threshold so that a fading-out walk does not fire footsteps. The scene system reads the list after the update and dispatches it to scripts.

Hazel pushed graph events into a fixed-size lock-free queue that had to be flushed regularly or it would overflow. A list owned by the instance and cleared each update is simpler and cannot overflow, and is enough while each character is updated by one thread at a time.

## Retargeting

Retargeting plays animation authored for one skeleton on another. It is always between a **source skeleton** and the **character's skeleton**, and there are two kinds of source:

- **Clips.** Each clip records the skeleton it was authored for. When a graph instance is created, every clip it uses whose skeleton differs from the character's is retargeted when it is sampled. Everything after sampling (blending, state machines, IK) works in the character's layout and does not know retargeting happened, and one graph can mix clips from several source skeletons. Synchronisation and blend spaces are unaffected, since they work in normalized time.
- **The graph's joint references.** IK targets, aim bones and masks name joints of the graph's reference skeleton (see *Graph kinds and pin types*), and are remapped to the character's skeleton when the instance is created.

Both use the same joint maps.

**Joint mapping.** A map from source joint index to target joint index, built by matching names after normalising them (case, common prefixes such as `mixamorig:`, separators), with a manually editable **retarget profile** asset to fix or complete it. Hazel built the map automatically and cached it in a function-local static keyed by skeleton pointers, which was global mutable state, could not be corrected by hand, and was never invalidated when a skeleton was reloaded. Pikzel makes the map an explicit object, one per pair of source and target skeletons, held by the animation system and shared by every instance that needs that pair, so a crowd of identical characters builds it once. It is rebuilt when either skeleton or the retarget profile is reloaded. Sharing is safe because a map is not changed after it is built.

**Algorithm.** Rotation is retargeted as a model-space delta from the rest pose, which is robust to differences in bone orientation between rigs:

```
sourceModel = sourceParentRest × sourceLocal
delta       = sourceModel × inverse(sourceModelRest)
targetModel = delta × targetModelRest
targetLocal = inverse(targetParentRest) × targetModel
```

Translation is copied only for the root/hips and scaled by the ratio of the skeletons' hip heights, so a short character does not slide. Other joints keep the target's rest translations, which preserves the target's proportions. This is the method described by Wicked Engine ([Animation Retargeting](https://wickedengine.net/2022/09/animation-retargeting/)), which Hazel adapted.

**Root motion is scaled too.** A clip's root motion is scaled by the same hip-height ratio as the hips' translation. Otherwise a short character playing a tall character's walk covers the tall character's distance per stride, and its feet slide. Hazel played source root motion unchanged on the target; this is a deliberate difference. Rotation in root motion is not scaled.

**Skeleton orientation.** Two skeletons can both be in a T-pose and still face different axes. Hazel computed each skeleton's orientation (the rotation that aligns its first bone with +Y) and corrected for the difference. Keep this, with the orientation computed at import with the skeleton's other derived data.

Retargeting is done when sampling, into a temporary pose in the source skeleton's layout, then mapped into the target pose. It can also be done offline by the asset compiler, baking a clip for a target skeleton, which costs nothing at runtime; the runtime path is for flexibility and editor preview.

**Cost.** Retargeting each clip as it is sampled means a blend space of three clips from another skeleton retargets three times. When every input of a blend shares one source skeleton, blending in the source layout and retargeting the result once gives the same pose for less work. This is an optimisation for later, when profiling shows retargeting matters; the per-clip version is simpler and is the first implementation.

## IK

IK is its own subsystem (`Pikzel/IK`), usable from gameplay code without animation graphs; graph nodes call into it. IK solvers work in model space on a chain of joints and write back joint-local rotations.

Start with:

- **Two-bone IK** (analytic, law of cosines, pole vector for the bend plane): arms and legs. Exact, single-pass, and the right tool for most limbs.
- **Aim IK** along a chain with an aim axis, an offset (aiming a weapon's muzzle rather than the hand), a pole vector and a per-joint weight distribution. Hazel translated this from ozz-animation, where it is well documented ([ozz-animation](https://guillaumeblanc.github.io/ozz-animation/)); Pikzel should reimplement it against RTM and explain the offset geometry, which is the non-obvious part.
- **FABRIK** for longer chains (tails, spines, tentacles), which Hazel used for its general limb IK, with an iteration limit and convergence threshold.

Joint limits, CCD, Jacobian and damped least squares solvers, multiple weighted constraints and collision avoidance follow the plan in `AGENTS.md`, and are added when a use needs them. How IK was built, and what is left of this section, is in [IK.md](IK.md).

IK nodes in a graph take a target in model space or as an entity reference resolved by the scene system before evaluation, so the graph never reads the scene during evaluation.

## Scene integration

### Components

```cpp
struct Animator {
   AssetHandle<AnimationGraphAsset> Graph;   // or a single clip, for simple props
   AssetHandle<SkeletonAsset> Skeleton;      // filled from the entity's skinned meshes when instantiated
   // runtime: graph instance, current pose, model-space joint transforms
};
```

The `Skeleton` is set when a model is instantiated, from its skinned meshes' skeleton, rather than chosen by the user; it is stored so a character keeps working if its meshes are swapped for others on the same skeleton.

The **animation system** (in `Scene`) updates every `Animator`: it writes graph inputs from gameplay, updates the graph instance, applies root motion to the entity's `Transform`, computes model-space joint transforms, and dispatches events. Characters are independent, so this loop is the first candidate for the job system.

### Joints as entities, or not

glTF import currently turns every node into an entity, which includes a character's joints. Hazel kept this, with the animation system writing every joint's transform to its entity each frame. It makes attaching objects to bones trivial (parent them to the joint entity), and lets the editor select and inspect joints. But it puts hundreds of entities per character through the transform hierarchy every frame, and joint transforms make a round trip through the ECS before reaching the skinning shader.

Recommendation: **the pose is the source of truth and lives in the `Animator`**; skinning reads it directly. Joint nodes are imported into the skeleton, not as entities. Objects attach to joints through a **Socket** component (`{animator entity, joint index, offset}`) that the animation system resolves after updating poses. The editor shows joints through the skeleton debug view rather than the entity hierarchy. This is fewer entities, no per-frame entity writes, and the attachment use case remains straightforward.

### Skinning

The renderer receives, per skinned mesh instance, the joint matrices `modelJoint × inverseBind` for the skin's joints, and the vertex format gains joint indices and weights (glTF `JOINTS_0`/`WEIGHTS_0`; `ModelData.h` already notes they are to come).

Skin in a **compute pass** into a per-instance vertex buffer, rather than in the vertex shader. Every pass that draws the mesh (depth, shadows, main) then reads ordinary vertices; the ray tracing plans need skinned vertices to refit bottom-level acceleration structures; and keeping last frame's skinned positions gives correct motion vectors for temporal techniques. Vertex shader skinning would repeat the work per pass and give the ray tracer nothing to use.

The GPU layout of joint matrices (3×4, row-major, 48 bytes each) is defined explicitly and checked against Slang reflection, per the mathematics guidance in `AGENTS.md`, rather than copying RTM matrices into the buffer and hoping.

## Editor

- **Animation preview**: a viewport showing a skeleton or skinned mesh playing a clip or graph, independent of any scene.
- **Timeline**: scrub, step frames, play backwards. Scrubbing sets time directly and so produces no root motion or events (see *Root motion during playback*).
- **Skeleton debug draw**: joints drawn as bones scaled by their lengths, the selected joint highlighted, optional joint axes.
- **Graph debugging**: in the graph editor, while a scene is running, highlight the active state and transition, show blend weights on links and the current value of graph inputs. The compiled graph records which authored node each runtime node came from, as the math compiler records constants' origins, so this is a lookup.
- **Clip import settings**: root motion joint and masks, additive reference, events, with a preview of the extracted root motion path.
- **Bone mask and retarget profile editors**: a joint tree with weights; a two-column joint mapping with suggestions.

## Testing

Catch2 tests for the parts that are pure functions and easy to get subtly wrong:

- Skeleton: parent ordering enforced; model-space rest transforms invert to identity.
- Clip sampling: exact at frame times; interpolates between; constant tracks; rest pose for unanimated joints.
- Playback: loop counting with large steps; negative speed; finish events; offset changes.
- Root motion: forwards and backwards loops; several loops in one update; zero when scrubbing.
- Blending: weights 0 and 1 return the inputs; root motion speed preserved; additive with zero weight is identity; masks.
- Blend space: weights sum to one; exact at sample points; outside the hull; collinear samples.
- State machines: transition timing including carried-over time; automatic transitions; nested machines.
- Retargeting: a skeleton retargeted onto itself is unchanged; joint map name normalisation; graph joint references and masks remapped to another skeleton; root motion scaled by hip height; an unmapped joint reference refuses the instance.
- IK: two-bone reaches reachable targets exactly and points at unreachable ones.

## Build order

Each step ends with something visible in the `ModelViewer` example or the editor, using sample glTF models.

1. **Skeleton and skin import; GPU skinning of the rest pose.** Joint indices and weights in the vertex format, compute skinning, skeleton debug draw.
2. **Clips and playback.** Clip import with resampling, `SampleClip`, an `Animator` that plays one clip with loop and speed. Timeline in the editor.
3. **Root motion and events.** Import extraction settings, root motion during playback, clip events.
4. **Blending and the graph compiler.** Pose buffers, Clip Player, Blend, Additive, Layered Blend with bone masks, the compiled graph and instance, graph debugging. *The compiled graph and instance, with Play Clip and Sample Clip nodes, graphs as assets and the Animator playing them, are done (see [Animation.md](Animation.md#animation-graphs)); so is the Blend node, with speed-preserving root motion blending and skipping of inputs at no weight (see [Animation.md](Animation.md#blending)); so are the Additive and Layered Blend nodes, additive clips with a chosen reference pose, and bone masks as assets with an editor (see [Animation.md](Animation.md#layers-and-additive-poses)); and so is graph debugging, showing a character's graph as it plays on the graph's nodes (see [Animation.md](Animation.md#debugging)).*
5. **Blend spaces and synchronisation.** *Done: synchronisation (see [Animation.md](Animation.md#synchronised-blending)), and Blend Space 1D and 2D nodes, whose samples are pose inputs of the node rather than clips in an asset (see [Animation.md](Animation.md#blend-spaces)). Smoothing the blend position is not done yet.*
6. **State machines.** States, Clip States, transitions with condition graphs, automatic transitions, hot reload of running instances. *Done (see [Animation.md](Animation.md#state-machines)), with changes: transitions carry groups of conditions on graph inputs (any group holding, each when all its conditions do) rather than an `anim.transition` condition graph, which would need math nodes in animation graphs first; a Trigger input type for one-update conditions such as a jump; the destination plays from the start of the transition, so there is no leftover time to carry when it ends; fades are linear, and a transition is interrupted only when marked Interruptible, fading from a held pose; an Any State node was added for transitions from every state. Hot reload also carries clip times, matched by authored node.*
7. **IK.** Two-bone, Aim and Look At nodes backed by `Pikzel/IK`. *Done (see [IK.md](IK.md)): Two-Bone IK, Aim IK (which covers Look At) and FABRIK nodes, targets from entities, and viewport drawing; joint limits and the Jacobian solvers follow when needed.*
8. **Retargeting.** Shared joint maps, retarget profiles, runtime retargeting of clips and graph joint references, root motion scaling, and offline baking. *Done in part (see [Animation.md](Animation.md#retargeting)): shared joint maps matched by normalised name, with Hazel's synonyms and chain pairing, skeleton orientation (chosen among axis-aligned rotations rather than from the first bone), the hips and root motion scaled by hip height, and clips retargeted, a whole clip at once the first time it plays on a skeleton rather than each pose as it is sampled. Graph joint references (IK nodes) and bone masks are remapped from the skeleton they were authored against through the same joint map, but an unmapped reference leaves the node or joint out, with a warning, rather than refusing the instance, as IK nodes and masks already did for missing names. Retarget profiles and offline baking are not done yet.*
9. **Compression.** ACL as a clip import option.

Later, when requirements exist: sync markers, transition interruption, a recorded pose-operation list for threading and LOD, morph target weight curves, physics-driven animation and motion matching.

## Open questions

- **Clip storage when uncompressed.** Per-frame transforms for every joint are simple but large; whether to quantise before ACL arrives depends on how many clips the samples use.
- **Triggers.** Gameplay often wants a one-frame signal ("jump"). The simplest form is a Bool graph input the instance clears after the update that reads it; event pins in the graph are more expressive but add a second kind of link to the framework. Start with trigger inputs.
- **Where retargeting happens by default.** Offline baking is free at runtime but multiplies clip assets; runtime retargeting is flexible. Probably runtime in the editor and offline in shipped builds, decided when packaging exists.
