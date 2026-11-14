# IK Brief

This brief sets out the design of Pikzel's inverse kinematics: what it must do, how it is divided, the solvers and the mathematics behind them, how it meets animation graphs and the scene, and the order in which to build it. It is a plan for implementation, not documentation of existing code. As each part lands, its documentation moves into a subsystem document (`docs/IK.md`) and this brief is retired, as the animation and node graph briefs are.

It refines the IK section of [AnimationBrief.md](AnimationBrief.md#ik), which said what to start with and left the rest for this document.

## What IK is for

Forward kinematics, which is everything the animation system does so far, says how each joint turns and works out where the end of a limb lands. Inverse kinematics goes the other way: given where the end of a limb should be, it works out how the joints above it must turn. Games use it to make authored motion fit the world it is played in:

- **Reaching**: a hand onto a door handle, a ledge or a weapon's foregrip, wherever those happen to be.
- **Looking and aiming**: a head turning towards whatever the character is interested in, a spine and arms bringing a weapon onto a target.
- **Grounding**: feet planted on slopes and steps that the walk was not authored on, the hips lowered to keep the feet reachable.
- **Long chains**: tails, tentacles and spines that should curve towards a point.

In every case IK is a correction applied to a pose that animation has already made, not a replacement for it: the arm still swings as the clip says, and IK moves the hand the last few centimetres. That decides most of the design below.

## Goals

- An IK subsystem (`Pikzel/IK`) usable on its own, from gameplay code or a test, with no animation graph, scene or asset in sight.
- Two-bone IK, Look At, Aim IK and FABRIK as the first solvers, each exact where the problem allows, documented with the geometry that makes it work.
- IK nodes in animation graphs, so that IK is authored, blended and switched on and off like everything else a graph does.
- Targets given by gameplay as positions or as entities, resolved by the scene system before the graph runs, so that evaluation never reads the scene.
- Seeing it: targets, pole vectors and chains drawn in the editor, and targets moved with the existing gizmo.

Non-goals for now: full-body IK (solving a whole skeleton against several targets at once), physics-based or ragdoll IK, and foot placement against the ground, which needs raycasts and so waits for physics. The design should leave room for each, and Jacobian solvers and weighted constraints (below) are the route to full-body IK, but nothing is built speculatively for them.

## Subsystem layout

```
src/Pikzel/IK/          Solvers on chains of joints: Two-bone, Look At, Aim, FABRIK, and their helpers
src/Pikzel/Animation/   IK graph nodes: compile them, resolve their joints, call the solvers
src/Pikzel/Scene/       Targets on the Animator, resolved from entities before each update
src/PikzelEd/           Drawing chains, targets and pole vectors; choosing targets
```

**IK depends on Core and RTM, and nothing else.** It does not include `Pikzel/Animation`, not even `Skeleton`: a solver takes the transforms of the joints it moves and, where it needs them, their parents' indices, as spans. Animation depends on IK, never the other way round, so the dependency stays one way, and IK can be studied, tested and used (by a tool, or later by physics for a ragdoll's limbs) without the animation system.

The alternative, solvers taking a `Skeleton` and a pose, reads more simply at the call site, but would make the "usable on its own" goal a matter of convention rather than of the include graph. Animation's IK nodes are the one place that turns skeletons and poses into chains, and that adapter is short.

## Spaces and poses

**Solvers work in model space; poses are joint-local.** IK is geometry: "put the hand at this point" is a statement about positions, and positions are only comparable in one space. But graphs blend joint-local poses, and the renderer takes the model-space pose only at the very end (`LocalToModel`, in the animation system). An IK node therefore has to move between the two.

A whole-pose conversion for every IK node would cost a pass over every joint for a chain of two or three. Instead an IK node converts **only the chain and its ancestors**:

1. Walk up from the chain's root to the skeleton's root, combining joint-local transforms, to get the chain root's parent in model space. Characters are rarely more than ten joints deep, so this is a few transforms, not a pose.
2. Combine down the chain to get each chain joint in model space.
3. Solve, producing new model-space rotations for the chain's joints.
4. Convert each back to joint-local (`parentModelInverse × model`) and write it into the pose.

Joints below the chain need nothing: they are stored relative to their parents, so the hand's fingers follow the hand without being touched. Joints the solver does not rotate keep their translation and scale, so a limb is never stretched or squashed by IK (stretching is an option some games want; see *Open questions*).

The parents-before-children ordering that `Skeleton` guarantees makes step 1 a short loop up the `parents` array, and means a chain is described by its first and last joint: the joints between are found by walking up from the last. A chain whose "first" joint is not an ancestor of its "last" is an error found when the chain is resolved, not every frame.

**Scale.** Solvers measure bone lengths in model space, so a uniformly scaled skeleton (a character at 1.5 times its size, or an armature in centimetres) works. Non-uniform scale on the chain's joints or their ancestors makes rotations and lengths interact (a rotated bone changes length), which no solver here handles; it is reported once when the chain is resolved, and the solve goes ahead treating the scale as uniform. The engine's transform hierarchy never shears (see `CombineTransforms`), which is what makes treating it this way sound.

**Weight.** Every solver takes a weight from 0 to 1, and the IK node blends the solved joint-local rotations with the input pose's by it, with the same normalized linear interpolation `BlendPoses` uses. A weight lets IK fade in as a hand approaches a handle and out as it leaves, which is most of what makes IK look intentional rather than snapping. Blending joint-local rotations rather than the target's position keeps the limb's shape in between: blending the target would drag the hand along a straight line through the body.

## Solvers

Each solver is a free function on spans, in the style of `Blend.h`: no state between calls, no allocation in the common case, and the same result for the same input. That keeps them testable one at a time, and lets the graph's instance hold whatever state a solver might later need (such as a previous solution to start from).

### Two-bone IK

Three joints, A (shoulder or hip), B (elbow or knee) and C (wrist or ankle), and a target T for C. The two bones have fixed lengths `a = |AB|` and `b = |BC|`; only the rotations of A and B change. This is the case worth solving exactly, because it covers every arm and leg, and it has a closed-form answer from the law of cosines:

```
d = |AT|, clamped to [|a − b| + ε, a + b − ε]

cos(angle at B)  = (a² + b² − d²) / (2ab)    the interior angle the elbow must make
cos(angle at A)  = (a² + d² − b²) / (2ad)    the angle between AB and AT
```

The solve, in model space:

1. **Bend B** about the bend axis until the interior angle ABC is the angle above. This sets the distance from A to C to `d`.
2. **Swing A** by the shortest rotation that takes the direction AC onto AT. C now lies on the line to the target, at the right distance.
3. **Twist A** about the axis AT until B lies in the plane through A, T and the **pole vector**: the point the elbow or knee should point towards. Without this the limb could reach the target with the elbow pointing anywhere around the AT axis; the pole is how an animator says "knee forwards".

**The bend axis** is the normal of the plane ABC as the input pose has it, so a slightly bent arm keeps bending the way it was authored to. When the limb is straight in the input pose that plane does not exist, and the axis comes from the pole vector instead: the normal of the plane through A, C and the pole. Both being degenerate (a straight limb with the pole on its line) falls back to the joint's own rest bend axis, which the skeleton's rest pose provides. These are the cases where naive implementations flip the elbow from one frame to the next, so they are tested explicitly.

**Unreachable targets.** Clamping `d` makes a target out of reach give a straight limb pointing at it, and one too close give a limb folded as far as the bones allow. The ε keeps the limb from locking perfectly straight, where the bend axis would be undefined on the next frame. A softening option, which slows the approach to full extension so that the knee does not visibly snap straight, is a common refinement (sometimes called soft IK) and is worth adding with foot placement, where it shows most.

**The end joint's rotation.** Moving the wrist to a target says nothing about which way the hand faces. An optional target rotation sets C's model-space rotation after the solve, weighted separately, for a hand that must grip a handle the right way round.

### Look At

One joint (a head, an eye, a turret) turns so that an axis of it points at the target. The rotation is the shortest arc from the joint's current aim axis, in model space, to the direction from the joint to the target. That leaves the joint free to roll about the aim direction, so an optional **up axis** with an up direction removes the roll, as a camera's look-at does.

Look At is also the degenerate case of Aim IK with a chain of one and no offset, and is implemented as that once Aim exists. It comes first because it is a single rotation, the smallest useful IK, and makes the graph integration testable before the harder solvers arrive.

**Limits.** A head turned 180° to look behind the character is a horror film, not a game. A maximum angle from the input pose's aim direction, beyond which the joint stops turning, is part of Look At from the start; general joint limits come later (see *Constraints*).

### Aim IK

Aim IK points something carried by the end of a chain, typically a weapon held in the hands, at a target by turning several joints a little each: the spine, then the neck, then the head, or the spine, shoulders and arms for a weapon. Three things make it harder than Look At:

- **Distribution.** Each joint of the chain takes a share of the correction (a weight per joint, summing to at most 1), from the root out, so the spine turns a little and the head does the rest. Each joint aims with what remains after the joints above it.
- **The offset.** What should point at the target is not the joint's axis but a ray from a point offset from the joint: a muzzle, an eye. When the ray does not pass through the joint, turning the joint so that its axis points at the target leaves the ray parallel to that line, missing the target by the offset. The correct rotation is the one that puts the target on the ray, which is found by working in the plane that contains the joint, the offset point and the target: the ray must touch the sphere around the joint whose radius is the offset's perpendicular distance from it. This is the non-obvious part of the solver, and the documentation should draw it.
- **The pole.** As with Look At, an up axis and pole remove the roll about the aim direction.

ozz-animation's aim IK job is a well-documented implementation of exactly this, offset included ([ozz-animation](https://guillaumeblanc.github.io/ozz-animation/)); Pikzel reimplements it against RTM rather than translating it, and explains the geometry as it goes.

### FABRIK

Forward And Backward Reaching IK (Aristidou and Lasenby, 2011) solves a chain of any length by working on joint **positions** rather than angles:

1. **Backward**: put the end joint on the target, then walk towards the root, putting each joint on the line to the joint after it, at its bone's length from it.
2. **Forward**: put the root back where it started, then walk out, putting each joint at its bone's length from the joint before it, on the line towards where it was.
3. Repeat until the end is within a tolerance of the target, or an iteration limit is reached.

Each pass keeps every bone its length, and each iteration converges quickly for a reachable target. Unreachable targets are detected before iterating (the chain's total length is less than the distance to the target) and give a straight chain pointing at the target, as Two-bone does.

**From positions back to rotations** is the step the papers spend least time on and implementations most often get wrong. A joint-local pose needs rotations, and a bone's new direction does not say how the bone is twisted about itself. Pikzel takes, for each joint from the root out, the shortest rotation from the bone's direction before the solve to its direction after, and applies it on top of the joint's input rotation. That keeps the input pose's twist, which is what the animator authored, and turns each bone no more than it must. The documentation should show why the order matters: each joint's rotation moves every joint below it, so the directions must be compared after the joints above have been turned.

FABRIK suits tails, tentacles and spines, where an exact answer is not the point but a smooth, stable curve towards a target is. For arms and legs Two-bone IK is exact and cheaper, and is preferred.

**Iterations as a budget.** The iteration limit and tolerance are node properties, so that a distant crowd character can solve with two iterations and the hero with ten. Starting each frame's solve from the input pose rather than the last frame's solution keeps the solver stateless and the result independent of frame history, which matters for scrubbing in the editor; warm starting is the obvious optimisation if profiling shows it is needed.

### Later solvers

`AGENTS.md` names CCD, Jacobian-based IK and damped least squares. Each earns its place when a use appears:

- **CCD** (Cyclic Coordinate Descent) turns one joint at a time, from the end towards the root, to bring the end towards the target. It is simple and takes joint limits naturally, since each step is a rotation of one joint, but tends to curl the end of a chain. It is the natural second chain solver once joint limits exist, because FABRIK's position-based steps make limits awkward.
- **Jacobian transpose and damped least squares** linearise the chain (how the end moves for a small turn of each joint) and step towards the target. They handle several end effectors and targets at once, and weighted constraints, which is the road to full-body IK. Damped least squares adds a damping term that keeps the step sane near singular configurations (a straight arm), where the plain pseudo-inverse produces enormous rotations. They are the most mathematically involved solvers here and the most educational; they come when a character needs more than one IK chain solved together, not before.

## Constraints

The first solvers take the constraints that each needs, and no general framework:

- **Position** of the end joint: every solver.
- **Orientation** of the end joint: Two-bone's optional target rotation, applied after the solve.
- **Pole vectors**: Two-bone, Aim and Look At.
- **A maximum angle**: Look At.
- **Weight**: every solver, as above.

**Joint limits** come with CCD, the first solver that can respect them well. The representation to use is **swing and twist**: a rotation decomposed into a twist about the bone's own axis and a swing of that axis, the swing limited to a cone (or an ellipse, for a shoulder that moves further forwards than backwards) and the twist to a range. It matches how anatomical joints are described, and how physics engines describe ragdoll joints, so the same limits can serve both. Limits are data beside the skeleton, as `AnimationBrief.md` asks of IK chains and joint limits, added when there is content for them.

**Multiple weighted constraints** (a hand reaching for a target while the elbow avoids the body) and **collision avoidance** need the Jacobian solvers, and come with them.

Building a general constraint system first, with every solver accepting a list of constraint objects, would be the premature framework `AGENTS.md` warns about: two of the four first solvers have closed-form answers that no constraint list can feed.

## In animation graphs

### Nodes

| Node | Inputs | What it does |
|---|---|---|
| Two-Bone IK | pose; target; pole; weight | Moves the end joint to the target, bending the middle joint towards the pole. Properties: the end joint (the chain is its parent and grandparent), an optional middle-joint override, and whether to match the target's rotation. |
| Look At | pose; target; weight | Turns a joint's aim axis towards the target. Properties: the joint, the aim and up axes, the maximum angle. |
| Aim IK | pose; target; pole; weight | Turns a chain so that an offset ray from its end points at the target. Properties: the chain's first and last joints, the per-joint weights, the aim axis and offset. |
| FABRIK | pose; target; weight | Curves a chain towards the target. Properties: the chain's first and last joints, iterations and tolerance. |

Each takes a pose and gives the pose with its chain corrected, so IK nodes compose with everything else: placed after a state machine, they correct whatever state is playing; placed inside a state, only that state. Several IK nodes in a row run in order, each seeing the last one's result, which is the predictable choice when chains overlap (aim the spine, then reach with the hands).

In the compiled graph an IK node is one node with one input pose. It evaluates its input into its own pose, then solves in place, so it needs no pose buffer. It has no time, so the Update pass passes straight through it; its weight follows the same rule as a blend's, and at a negligible weight it is skipped, leaving its input as it is.

### Joints, resolved per skeleton

An IK node names joints, as a bone mask does, and for the same reasons (see `BoneMask.h`): a re-exported skeleton may number its joints differently, and one graph plays on several skeletons of the same rig. The compiled graph keeps the names, in **joint slots** alongside its clip and mask slots, and the animation system resolves them against each character's skeleton once, caching the result per graph and skeleton as it does mask weights.

A name the skeleton does not have, or a chain whose first joint is not an ancestor of its last, is reported once and leaves the node out: its input pose passes through unchanged. `AnimationBrief.md` proposed refusing to create the instance instead. Passing the pose through is what bone masks already do with joints a skeleton lacks, keeps a character animating while the problem is fixed, and makes the failure visible in the graph debugger (the node shows as not in use and says why) rather than as a character frozen in its rest pose. Once retargeting exists, names will go through its joint map first, so a node naming `mixamorig:LeftHand` finds a rig's `hand_l`.

### Targets

Targets are where IK meets gameplay, and the graph's value slots, which hold floats, cannot carry them. Two ways were considered:

- **Vector graph inputs.** Add a `Vector3` value type, three floats in three slots, set by gameplay like any other input. Simple, but a target is usually something in the world (a handle, an enemy, a ledge) whose position gameplay would have to copy into the graph every frame, converted into the skeleton's model space, which gameplay should not have to know about.
- **Target inputs.** A graph input of a new pin type, `anim.Target`, holding a transform, kept in a **target slot** array of its own beside clips and masks. The Animator gives each target input either an **entity**, whose world transform the animation system reads, or a fixed **world-space transform**, and the system converts each into the skeleton's model space before updating the graph.

Target inputs are recommended. They keep the graph free of the scene, as the brief requires, and give the common case (point at that entity) no code at all. They follow the clip input pattern exactly: a pin type of its own so a target links only to target pins, values held on the Animator (`Animator::Targets`, by input name) and saved with the scene, resolved by the system each update. A target input with nothing given, or whose entity is gone, gives the node no target, and the node is left out, as a missing clip leaves the rest pose.

A pole is a target too, of the same type: a knee pointing at an entity placed in front of the character, or a world-space direction. A pole given no value uses the bend of the input pose, which is usually what is wanted.

**Model space, and root motion.** A target's world transform goes into model space through the inverse of the world transform of the entity holding the `SkeletonPose`, the space the pose is in. Root motion complicates this: the animation system works out this update's root motion and only then applies it to the character's entity, so a target converted with the entity's transform before the move is off by one step's motion. For a hand on a fixed handle as the character walks past, that is a hand sliding by a few millimetres a frame. The conversion therefore uses the entity's transform as root motion will leave it, which the system knows once the graph's Update pass has run, before EvaluatePose, where IK solves. This is the reason targets are resolved between the two passes, and is a case the tests should cover.

**Ordering in the frame.** Targets are read from `WorldTransform`, so entities moved by gameplay must have had their world transforms updated before the animation system runs. Today the editor and ModelViewer update world transforms only after animation, so that root motion is included. They will update them before animation too; it is a cheap pass, and the alternative, targets lagging a frame behind, shows as a hand trailing a moving handle. Sockets (objects following joints) are resolved after posing, so an IK target that is itself attached to a joint (one hand to a weapon in the other) lags a frame; solving that properly means ordering characters and their IK by dependency, which is left until a game needs it.

### Debugging

The graph debugger shows IK nodes like any other: in use or not, their weight, and, from `InspectNodes`, whether the target was reached and by how far it was missed. The editor viewport draws, for the watched character, each solved chain, its target and its pole as lines and points over the skeleton view. Targets that are entities are moved with the existing transform gizmo, which makes the editor the IK playground: drop a sphere in the scene, give it to an Animator's target input, and drag it.

## Testing

The solvers are pure functions on spans, the easiest things in the engine to test, and the easiest to get subtly wrong. Catch2 tests:

- **Two-bone**: reachable targets are reached exactly; unreachable ones give a straight limb pointing at them, and ones too close a folded limb; the middle joint bends towards the pole; bone lengths and the joints' translations are unchanged; a straight input limb, and a pole on the limb's line, do not flip the bend; weight 0 changes nothing and weight 1 reaches; the end joint's target rotation.
- **Look At**: the aim axis points at the target; the up axis removes roll; the maximum angle holds; a target on the joint does nothing.
- **Aim**: with no offset, as Look At; with an offset, the offset ray passes through the target; per-joint weights distribute the correction.
- **FABRIK**: converges on reachable targets within the tolerance, keeps bone lengths, gives a straight chain for unreachable targets, keeps the input pose's twist, and stops at the iteration limit.
- **Chains**: a chain is found from its first and last joints; a first joint that is not an ancestor of the last is refused; the partial model-space conversion matches `LocalToModel` for the chain's joints.
- **Graph**: IK nodes compile with their joint slots and target inputs; unresolved joints and missing targets pass the pose through; a negligible weight skips the node; IK after a blend corrects the blended pose.
- **Scene**: a target entity's position is converted into the skeleton's model space through a rotated, centimetre-scaled armature; with root motion, a hand reaching a fixed target stays on it as the character moves.

## Build order

Each step ends with something visible in the editor, using the glTF samples in `X:\PikzelProjects`.

1. **`Pikzel/IK` and Two-bone IK.** Chains from first and last joints, the partial model-space conversion, the Two-bone solver with pole vectors and weight, and its tests. No graph yet: a test, and a small example or ModelViewer option that reaches one hand to a point, prove it. *Done (see [IK.md](IK.md)), with steps 2 to 4 at once, so the editor, rather than a ModelViewer option, shows it.*
2. **Graph integration with Two-Bone IK.** Joint slots, target inputs and `Animator::Targets`, target resolution between the passes, the Two-Bone IK node, world transforms updated before animation, and the viewport drawing chains, targets and poles. *Done, with changes: a compiled IK node keeps its joint names itself (`AnimationIK`) rather than in joint slots shared between nodes, which bought nothing a cache per graph and skeleton does not; targets are converted through `Scene::ComputeWorldTransform` rather than by updating every world transform before animation, which keeps the frame's order and costs a short walk up each target's ancestors; `Animator::TargetTransforms` gives gameplay fixed targets; IK nodes take their target, pole and target rotation as Vector3 and Quaternion values in the skeleton's space rather than as target inputs, so a target can also be written on the node or set through a Vector3 graph input (with a default in the graph, and a value per Animator), and an entity's position and rotation come from a separate Target Transform node reading a target input (the two options under Targets below, combined); and non-uniform scale is not warned about, as RTM's `vqvf` keeps bone lengths under it (see [IK.md](IK.md#spaces)).*
3. **Look At and Aim IK.** Look At with its up axis and limit, then Aim with distribution and the offset. *Done, with changes: Look At takes a pole input for its up axis, as Aim does; Aim IK takes one chain weight for every joint but the last rather than a weight per joint, as the graph editor has no list editing for plain node fields and one weight is what is usually wanted. Later, Look At was merged into Aim IK, which gained the maximum angle (measured about the first joint) and turns the last joint alone when no first joint is named: two nodes for one solver was more to learn than it saved.*
4. **FABRIK.** With iterations and tolerance as properties, for a tail or a spine. *Done.*
5. **Joint limits and CCD.** Swing-twist limits as data beside the skeleton, and the CCD solver that respects them.
6. **Jacobian solvers.** Damped least squares, several end effectors, weighted constraints: when a character needs them.

Foot placement, which needs ground raycasts, follows the physics subsystem, and is where softened two-bone IK and lowering the hips will be added.

## Open questions

- **Stretching.** Some games let limbs stretch slightly past full extension to reach a target, which hides small gaps but changes bone lengths, and so joint translations. Leave it out until a game wants it; when added, it is an option of Two-bone IK, not a separate solver.
- **IK on the skeleton or in the graph.** Some engines let gameplay request IK directly on a character, outside any graph, for one-off reaches. The subsystem allows it, since it is usable on its own, but a second path through the animation system would duplicate target resolution. Start with graph nodes only.
- **Targets on other characters' joints.** Reaching for a joint of another character (a hand on a partner's shoulder) needs that character posed first. Ordering characters by such dependencies is left until a game needs it; until then the target lags a frame.
- **Smoothing targets.** A target that jumps (a new enemy picked) makes the solved pose jump. Smoothing belongs with the target, as a rate or a spring, and is the same smoothing planned for a blend space's point; the two should share one implementation when either is built.
