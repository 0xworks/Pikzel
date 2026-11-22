# Inverse Kinematics

Inverse kinematics (IK) works a pose out backwards. Animation says how each joint turns and the hand lands wherever that takes it. IK starts from where the hand must be and turns the joints to put it there. Games use it to correct authored animation against a world the animator never saw: feet on uneven ground, a hand on a door handle, a head that follows the player, a weapon aimed at a target. IK is always a correction applied to a pose that animation has already made, not a replacement for it: the arm still swings as the clip says, and IK moves the hand the last few centimetres. That decides most of the design below.

## Pieces

| Type / function | Header | Responsibility |
|---|---|---|
| `IKResult`, `FindChain`, `IsChain`, `ChainToModel`, `WriteChainToPose`, `RotateChain` | `IK/IKChain.h` | Chains of joints, taking them into model space and back, and the one way solvers move joints. |
| `ShortestArc`, `AngleAbout` | `IK/IKMath.h` | The two rotations every solver is built from. |
| `SolveTwoBoneIK`, `TwoBoneIKSettings` | `IK/TwoBoneIK.h` | Arms and legs: exact, in closed form, with a pole. |
| `SolveAimIK`, `AimIKSettings` | `IK/AimIK.h` | Pointing an axis, or a ray offset from a joint, at a target, shared out along a chain. |
| `SolveFabrik`, `FabrikSettings` | `IK/Fabrik.h` | Chains of any length: tails, spines, tentacles. |
| `IKJointLimit`, `DecomposeSwingTwist`, `ApplyJointLimit`, `IKChainLimits`, `ClampChainJoint` | `IK/JointLimits.h` | Swing and twist joint limits: ball joints (a cone and a twist range) and hinges. |
| `SolveCcd`, `CcdSettings` | `IK/Ccd.h` | Chains of any length, one joint at a time, within joint limits. |
| `SolveDls`, `DlsSettings`, `IKConstraint` | `IK/Dls.h` | Damped least squares: several weighted position and orientation constraints on one chain, within joint limits. |
| `ApplyChainToModelPose` | `IK/IKChain.h` | Writing a solved chain into a whole model space pose, carrying its other joints along. |
| `AnimationIK`, `ResolveIKChains`, `ApplyIK` | `Animation/AnimationIK.h` | IK in animation graphs: a compiled IK node, its joints resolved per skeleton, and the adapter from a pose to the IK subsystem and back. |
| IK nodes (`TwoBoneIKNode`, `AimIKNode`, `FabrikNode`, `CcdIKNode`, `DlsIKNode`) | `Animation/AnimationNodes.h` | The graph nodes, as authored. |
| `TargetTransformNode`, `AnimationTargetTransform` | `Animation/AnimationNodes.h`, `Animation/AnimationGraph.h` | The node that gives an entity's position and rotation in the skeleton's space to IK nodes. |
| `Animator::Targets`, `Animator::TargetTransforms`, `Animator::Vector3Inputs`, `Animator::QuaternionInputs` | `Scene/Components/Animator.h` | What each target input of a character's graph follows, and its values for Vector3 and Quaternion inputs. |
| `AnimationSystem::InspectIK`, `IKDebugChain` | `Scene/AnimationSystem.h` | What each IK node solved, in world space, for tools to draw. |
| `MakeIKJointLimits`, `Animator::JointLimits` | `Scene/IKJointLimits.h`, `Scene/Components/Animator.h` | IK joint limits taken from a ragdoll asset, for one skeleton. |
| `FootPlacement`, `FootPlacementSystem` | `Scene/Components/FootPlacement.h`, `Scene/FootPlacementSystem.h` | Planting characters' feet on the ground physics finds. |

`IK/` depends on Core and RTM only: no skeleton, clip, graph or scene. A solver takes a span of model space transforms and a settings struct, and returns an `IKResult` saying whether it reached and by how far it missed. Gameplay code can call it with any joints it likes, without a graph. `Animation/AnimationIK` is the adapter between a skeleton and a joint-local pose, which the IK subsystem knows nothing of, and those spans.

## Spaces

A pose is joint-local, each joint relative to its parent, because that is what blends well. A solver works in **model space**, the space of the skeleton's root, where a target is a point and a chain's joints can be compared with it directly. An IK node therefore:

1. Takes its chain into model space (`ChainToModel`), combining transforms down from the root only along the chain. The rest of the skeleton is never converted, which matters when a graph runs several IK nodes on a skeleton of a hundred joints.
2. Solves in model space, turning the chain's joints.
3. Writes back joint-local rotations (`WriteChainToPose`), each relative to its parent as solved, blended from the pose by the node's weight.

Blending joint-local rotations rather than the target is what makes a half-weight IK look right: blending the target would drag the hand along a straight line, through the body if need be, where blending rotations moves it on the arc the limb can follow.

Solvers only ever rotate. A joint's translation and scale, relative to its parent, are left alone, so bone lengths never change. That holds under non-uniform scale too: RTM's `vqvf` composes rotation, translation and scale separately, so turning a parent rotates its child's offset without stretching it. So non-uniform scale needs no warning. Negative scale, a mirror, is the one case RTM combines through matrices, and there the written-back rotation is not exact.

## Chains

A chain is a list of joints, root first, each an ancestor of the next. They need not be parent and child: a Two-bone chain on a rig with twist joints skips them, and the solver turns the joints between along with the joint above them. `WriteChainToPose` handles that by working out each chain joint's solved parent from how far the solve turned the chain joint before it, which turned everything between them rigidly.

`RotateChain` is the only way solvers move joints: it turns one joint and everything after it rigidly about that joint. Every solver is then a sequence of rotations, which is easy to reason about and cannot change a bone's length by construction.

## Solvers

Each header explains its algorithm in full. In brief:

- **Two-bone IK** (`TwoBoneIK.h`) bends the middle joint by the law of cosines until the limb is as long as the distance to the target, swings the root joint to point the limb at it, then twists about that line to put the elbow or knee towards the pole. Without a pole it keeps the bend the pose had. A straight limb has no bend plane, which is where careless solvers flip the elbow from frame to frame, so the axis then comes from the pole or, failing that, from the joint's **rest bend axis**: the bend of the skeleton's rest pose, in the middle joint's frame, worked out once when the chain is resolved. Out of reach, the limb straightens towards the target, kept a hair short of fully straight.
- **Aim IK** (`AimIK.h`) turns joints so that a ray carried by the last points at the target. For one joint with no offset that is a look-at: the shortest rotation from its aim axis to the target. For a chain, each joint from the root takes its weight's share of what is left to turn, and the ray may be offset from the last joint (a muzzle, an eye). The header derives the geometry: turning about a joint moves the ray's points on spheres around it, so the right rotation takes the point of the ray at the target's distance onto the target. A maximum angle stops the ray turning too far from the pose (a head looking behind the character), by first moving the target round, about the first joint, to where the turn cut short would point; exact for one joint, close for a chain. With a pole, an up axis is rolled towards it.
- **FABRIK** (`Fabrik.h`) moves the joints' positions in alternating passes from the end to the root and back until the end is within a tolerance of the target, then turns each joint by the shortest arc onto its solved bone, root first, which keeps the authored twist. It allocates only for chains longer than 32 joints.
- **CCD** (`Ccd.h`, Cyclic Coordinate Descent) turns one joint at a time, from the one before the end back to the root, each by the shortest arc that swings the end towards the target (at most `maxStepAngle` per step), and repeats. Each step is a single joint's rotation, so a joint limit can be applied right after it: CCD is the natural solver for limited chains. It favours the joints nearest the end, so a long chain curls at its tip, and against one-sided limits it can stop at a local minimum short of a reachable target; a smaller step angle with more iterations spreads the turn along the chain.
- **Damped least squares** (`Dls.h`) linearises the chain. The Jacobian J says how each constraint's position and orientation move for a small turn of each joint about each axis, and the step Δθ = Jᵀ(JJᵀ + λ²I)⁻¹e best reduces the error e; it is found by Cholesky on the small square matrix, clamped to `maxStepAngle` and then to the joint limits, applied, and repeated. The damping λ, scaled by the chain's length, keeps the step bounded near a singularity such as a straight arm, where the plain pseudo-inverse would turn joints wildly; the price is slower convergence. DLS takes a list of `IKConstraint`s, each a position, an orientation or both on any joint of the chain, with weights: a constraint's rows are scaled by the square root of its weight, so a hand reaching and an elbow held clear trade off by weight, and orientation errors are scaled by the chain's length to be comparable with distances. Its scratch memory comes from a `std::pmr::monotonic_buffer_resource` over a stack buffer, so a typical solve allocates nothing. An exactly straight chain aimed along itself has no gradient to follow and does not move; any bend at all is enough.

### Joint limits

`JointLimits.h` limits a joint by **swing and twist**. The joint's rotation relative to its rest pose is split into a twist about the bone's own axis and a swing of that axis (`DecomposeSwingTwist`), and each is clamped: a **ball** joint's swing to a cone and its twist to a range, a **hinge**'s angle to a range, with no swing at all. A ball's cone can be aimed off the bone (`coneAxis`), for a shoulder that swings further than 90° from hanging down. That is exactly how ragdolls describe their joints to Box3D, so IK takes its limits from the same `.pkragdoll` asset: `MakeIKJointLimits`, in Scene, converts a ragdoll's per-bone constraints into per-joint `IKJointLimit`s for a skeleton (see [Physics.md](Physics.md#the-ragdoll-asset)), while `IK/` itself knows nothing of physics. One set of limits, edited once in the ragdoll editor, keeps a knee from bending backwards under IK and under simulation alike. A ragdoll limits only the joints with bodies, and measures each from its parent bone, which may skip skeleton joints between (a spine joint riding with the bone below it); IK applies the limit relative to the skeleton parent, which is the same as long as those skipped joints stay near their rest rotation.

A solver works in model space, but a limit is relative to the joint's parent, which the solve may be turning too. `IKChainLimits` carries each chain joint's limit and its parent's model rotation before the solve. `ClampChainJoint` works out the parent's rotation now from how far the chain joint above it has turned, takes the joint into its parent's space, clamps it, and turns the joint, and what hangs from it, back within its limit. Only CCD and DLS take limits: two-bone and Aim IK have closed-form answers that a clamp afterwards would simply break, and FABRIK's position passes have no joint rotations to clamp until the end.

### Choosing a solver

| Solver | Use for | Limits | Cost |
|---|---|---|---|
| Two-bone | Arms and legs | No (a pole sets the bend) | Closed form |
| Aim | Heads, eyes, weapons, spines that look | A maximum angle | Closed form per joint |
| FABRIK | Long chains, smooth curves | No | A few cheap iterations |
| CCD | Long chains that must respect limits | Yes | Many cheap iterations |
| DLS | Several weighted goals, position and orientation, within limits | Yes | Fewer, dearer iterations: a small linear solve each |

Every solve starts from the pose as given, never from the last frame's answer, so a result depends on nothing but its inputs: scrubbing in the editor gives the same pose every time.

## In animation graphs

An IK node takes a pose and gives it back with one chain corrected, so it composes with everything else: after a state machine it corrects whichever state plays, inside a state only that state, and several in a row each start from the last one's result.

| Node | Joints | Settings |
|---|---|---|
| **Two-Bone IK** | End Joint, and an optional Middle Joint overriding its parent | A Target Rotation input: linked, the end joint takes it, for a hand that must grip a handle the right way round. |
| **Aim IK** | First Joint, Last Joint; no First Joint for the last joint alone (a head, an eye) | Aim Axis, Up Axis, Offset, Max Angle, Chain Weight. |
| **FABRIK** | First Joint, Last Joint | Iterations, Tolerance. |
| **CCD IK** | First Joint, Last Joint | Iterations, Tolerance, Max Step Angle, Is Limited. |
| **DLS IK** | First Joint, Last Joint | Iterations, Tolerance, Damping, Max Step Angle, Rotation Weight, Is Limited. A Target Rotation input, when linked, turns the last joint to it, weighted against the position by Rotation Weight. |

**Is Limited** applies the character's joint limits. An `Animator`'s **Joint Limits** names a ragdoll asset, whose limits the animation system converts once per ragdoll and skeleton and passes to the graph (`AnimationIKInputs::jointLimits`). Without one, a limited node solves unlimited.

There is no separate Look At node: a look-at is Aim IK of one joint, and one node means one set of settings to learn. Each has a Pose input, a **Target** input, a **Pole** input (Two-Bone and Aim IK) and a Weight, and a Pose output. What they reach for are ordinary values, in the skeleton's model space: the target and pole are Vector3s, Two-Bone IK's target rotation a Quaternion. So, like any value input:

- an unlinked **Target** is the point written on the node;
- linked to a **Vector3 graph input**, it is the input's default, set in the graph editor, or whatever each Animator sets it to in the properties panel, or gameplay through `AnimationGraphInstance::SetVector3Input`;
- linked to a **Target Transform** node, it is an entity's position.

The pole and target rotation are optional, so they can only be linked: unlinked, the bend is left as the pose has it, and the end joint keeps its rotation relative to the limb. A fixed pole is a Vector3 graph input with a default. Giving them a value on the node would need a second setting to say whether to use it, and a link already says that.

A **Target Transform** node reads a graph input of the pin type `anim.Target` and outputs its position and rotation. A target input has no default: the graph says only that it follows something called "hand", and each character's Animator names an entity for it. Splitting the entity from the IK node keeps the IK nodes about values, so they work the same whether a point comes from an entity, the graph or gameplay, and so that values computed by other nodes can feed them once the graph has such nodes.

Model space is the space of the skeleton's entity, which carries the model's import scale and axes: values typed into a graph for a model imported in centimetres, Z up, are in centimetres, Z up. The IK view (below) shows where they land.

The compiled form is the same pattern as blend spaces and state machines: one flat `AnimationGraphNode` of kind `IK`, whose `ik` indexes the graph's `AnimationIK`s, holding the solver, the joint names, where its position, rotation and pole come from, and the settings. Each of those is an `AnimationIKValue`: the first of its value slots (three floats for a Vector3, four for a Quaternion, laid out as described in `AnimationGraph.h`), and, for a Target Transform's output, which Target Transform it is, since its value is there only while the target has an entity. A Target Transform's outputs are slots among the constants, which the instance overwrites from the targets handed to `EvaluatePose`; putting them after the constants would mean renumbering them once the constants were all known. Joints are kept **by name**, as bone masks are, because one graph plays on several skeletons and a re-exported skeleton may number its joints differently. The names are those of the graph's own skeleton; on a character of another rig, named differently, each is found through the retargeting joint map from the graph's skeleton to the character's (see [Animation.md](Animation.md#retargeting)), so a graph authored on a Mixamo rig reaches with an Unreal rig's arm. `ResolveIKChains` turns the names into a chain for a skeleton, once per graph and skeleton (the animation system caches them), or a reason it cannot: a joint the skeleton lacks, a first joint that is not above the last, a Two-bone end joint without two joints above it. A node without a chain, whose position comes from a target with no entity, or at a negligible weight passes its pose through, so the character keeps animating while a problem is fixed. A rotation or pole from a target with no entity counts as unlinked.

Aim IK takes one Chain Weight for every joint but the last, which takes the rest, rather than a weight per joint: one number distributes a turn the way it is usually wanted and keeps the node as simple to author as the others.

## Foot placement

Animation authored on flat ground leaves a foot floating over a step down and sinks the other into a step up. A `FootPlacement` component on a character (the entity with the `Animator`) corrects that each frame: it names the two ankles and the pelvis, and `FootPlacementSystem` (`Scene/FootPlacementSystem.h`, whose header gives the algorithm in full) does the rest. It is a post-process on the pose rather than a graph node, because it needs physics: it runs as World step 6c, after physics and ragdolls (see [Scene.md](Scene.md)), so it sees where the `CharacterController` really left the character this frame.

1. A ray is cast down under each ankle, from `RayHeight` above it to `RayDepth` below the character's feet (not below the ankle, so a foot high in its swing over lower steps still finds them), as the component's collision `Layer`, so the character's own capsule and ragdoll bodies are not taken for ground. The ground's height above the character's origin is how far the ankle should move: the animation's floor is the plane through the origin, so an ankle 8 cm above it belongs 8 cm above the ground under it, or h / cos(slope) on a slope, where the sole tilts with the ground.
2. The pelvis is lowered by the lower foot's offset (at most `MaxPelvisDrop`) so that the leg reaching down can reach; it rises at most `MaxPelvisRaise`, since a straight leg cannot push the body up.
3. Each leg is solved by two-bone IK, its knee bending the way the animation bent it (or, straight, about the chain's rest bend axis), and the ankle is turned by the ground's tilt, at most `MaxFootAngle`, so the foot lies on the slope.

Offsets and normals are smoothed exponentially, a fraction 1 − e^(−speed·dt) of the way each frame at `PelvisSpeed` and `FootSpeed`, so a foot eases up the edge of a step rather than snapping, and the result is blended by `Weight` and by how much of the pose is not a ragdoll's. Gameplay turns `Weight` down in the air, where planting a tucked foot on the ground below would be wrong: the Sandbox's `FootPlacementPlayer.cs` does it from `CharacterController.IsGrounded`. The smoothed offsets and normals, and whether each foot found ground, are on the component as runtime state, for gameplay and scripts to read.

**Threading.** Physics queries are not safe from several threads at once, and each character needs only two rays, so the update casts every character's rays serially, then smooths and solves the characters on the job system in parallel, each writing only its own pose and component. As in animation, the result does not depend on the number of threads.

Two-bone IK suits legs: it is exact and needs no iterations. CCD or DLS with the ragdoll's limits would do the job too, more slowly; they earn their keep on longer chains. The legs are resolved by the same `ResolveIKChains` as graph nodes, so a missing joint is reported once and the character is left as animated.

## Targets

The graph never reads the scene. An `Animator` names an entity for each target input (`Animator::Targets`, saved with the scene), or gameplay gives a fixed world transform (`Animator::TargetTransforms`, not saved, and taking precedence). Between the graph's two passes, after `Update` and before `EvaluatePose`, the animation system turns each into the skeleton's model space, the space of the entity holding the `SkeletonPose`, for the Target Transform nodes:

```
target in model space = target world · (skeleton world)⁻¹ · (root motion)⁻¹
```

(row vectors, as everywhere in Pikzel). The last factor is why the conversion happens there and not earlier. Root motion moves the character after its pose is made, so a target converted through where the character was would be a whole update's motion off, and a hand held on a rail would slide along it as the character walked. The root motion is known only once `Update` has run, so the conversion waits for it. `AnimationSystem::Update` takes `willApplyRootMotion`, since only the caller knows whether it will apply the motion: the editor applies it only in play mode.

World transforms are worked out from the `Transform`s for each target (`Scene::ComputeWorldTransform`) rather than read from `WorldTransform`, so a target moved by gameplay earlier in the frame is followed without a frame's lag, without having to update every world transform before animation. Updating every world transform before animation would also work; the walk up a target's few ancestors is cheaper and keeps the frame's order as it was. A target attached to a joint of another character (one hand reaching for a weapon held in the other) still lags a frame, as attachments follow joints only after posing. Ordering characters by such dependencies is left until a game needs it.

## Debugging

- The **graph panel**, watching a character, shows each IK node's weight and what it did: *Reached*, *Missed by* a distance in model units, *No target*, *No chain on this skeleton*, or *Skipped* at a negligible weight. The instance records an `AnimationIKState` per IK node during `EvaluatePose`: its status, the solve's result, and the target and pole it used. `isReached` and `error` describe the solve at full weight; the weight is the graph's choice, not the solver's failure.
- The viewport's **IK** checkbox draws every solved chain joint to joint, green if it reached and red if not, a cyan cross on its target, and a magenta cross on its pole with a line to it from the chain's middle joint. For a `FootPlacement` character it draws each foot's ray in grey, a cyan cross where it hit, and the ground's normal there in yellow (`FootPlacementSystem::Inspect`). The lines come from `AnimationSystem::InspectIK` and reach the renderer as `SceneView::debugLines`, generic world space lines drawn over the scene, which any tool can use.
- The **properties panel** lists an Animator's target inputs with its graph inputs: each chooses an entity from the scene, or takes one dropped from the hierarchy. Vector3 inputs are edited as three numbers and Quaternion inputs as angles, each with Reset to go back to the graph's default. Values for inputs the graph no longer has are listed to be removed.
- The graph panel shows the current value of each Vector3 and Quaternion input on the nodes reading it.
- Problems resolving a chain are logged once per graph and skeleton.
- **Choosing joints.** An animation graph names the skeleton it is authored against (`AnimationGraphProperties`, shown in the graph panel's details while nothing is selected; drop a skeleton from the asset browser onto it). The graph panel then lists that skeleton's joints, as its tree and searchable, for the IK nodes' joint fields (hinted `FieldHint::Joint`), both in the details and from the node, and warns about names the skeleton does not have. The skeleton is only for authoring: the compiled graph does not keep it, and plays on any skeleton that has the joints it names, which is why the compiler cannot check names and the graph panel does.

## Tests

- `tests/IK/IKChainTests.cpp`: chains are found from first joint to last, refused upwards, across branches and off the skeleton, and may skip joints; a chain's model space transforms are exactly `LocalToModel`'s, under non-uniform scale and with gaps; turning a chain is rigid about the joint; writing a solve back changes nothing at weight 0, reproduces the solve exactly at weight 1 (joints between chain joints carried along), and leaves translations and scales alone. The shortest arc handles opposite directions, and the angle about an axis is signed.
- `tests/IK/TwoBoneIKTests.cpp`: a target in reach is reached exactly, one out of reach straightens the limb towards it, one too close folds it; the elbow bends towards a pole, or keeps the pose's bend without one; a straight limb bends about its rest bend axis, mirrored for the opposite axis, the same every time; the end joint keeps its rotation relative to the limb, or matches the target's by weight; bone lengths never change; a bone of no length leaves the limb as it is.
- `tests/IK/AimIKTests.cpp`: Aim IK of one joint points its axis at the target, stops at its maximum angle, rolls its up axis towards the pole, and does nothing for a target on the joint; a chain's ray stops near its maximum angle, and is unaffected by it within reach; Aim IK puts the target on an offset ray (where pointing the joint's axis would miss by the offset), and shares the turn by weight, all to the last joint at 0 and all to the first at 1.
- `tests/IK/FabrikTests.cpp`: a target in reach is reached within the tolerance, with bone lengths kept and each joint's rotation following its bone; one out of reach straightens the chain; the iteration limit holds; chains beyond the inline buffers work.
- `tests/IK/JointLimitTests.cpp`: swing and twist recompose to the rotation; a ball limit clamps the swing to its cone, aimed or not, and the twist to its range, and leaves rotations within them alone; a hinge drops swing and clamps its angle; clamping a chain joint respects a parent the solve has turned.
- `tests/IK/CcdTests.cpp`: CCD reaches a target in reach, keeping bone lengths, and points the chain at one out of reach; its iteration limit holds, and a maximum step angle spreads the turn; joints stay within their limits while reaching a target the limits allow.
- `tests/IK/DlsTests.cpp`: DLS reaches a position, an orientation or both, on the end joint or one in the middle; goals that conflict are met in proportion to their weights; a nearly straight chain stays sane; joints stay within their limits.
- `tests/Scene/FootPlacementTests.cpp`: on flat ground nothing moves; a step under one foot raises it, bending its knee, while the pelvis stays; lower ground lowers the pelvis, up to its maximum drop; a slope tilts the foot, up to its maximum angle; weight blends; smoothing moves the stated fraction; missing joints leave the pose alone; `MakeIKJointLimits` converts a ragdoll's limits.
- `tests/Animation/AnimationIKTests.cpp`: IK nodes compile with their joints, settings and value slots, an Aim IK without a first joint turning the last alone, a Target Transform's outputs among the constants; an unlinked target is the point written on the node, a Vector3 graph input's default or value as set, a linked target rotation turns the hand; chains resolve by name, with a reason when they cannot; an IK node solves the pose beneath it, by its weight, reporting its state; without an entity for its target (even one it had last time), a chain or a weight it passes its pose through; a pole from a target without an entity counts as unlinked; IK nodes in a row share one Target Transform, each starting from the last's pose. CCD and DLS nodes solve the pose beneath them, within an elbow's hinge limit when limited.
- `tests/Scene/SceneTests.cpp`: a target entity is taken into the space of a skeleton under a turned, centimetre-scaled character, followed as it moves before world transforms are updated, overridden by a fixed transform, and gone with its entity; `InspectIK` gives the chain in world space. An Animator's Vector3 input value overrides the graph's default, and the default returns when it is removed.
- `tests/Scene/SceneSerializerTests.cpp`: an Animator's Vector3 and Quaternion input values are saved.
- `tests/Asset/AssetFileTests.cpp`: compiled graphs round-trip with their IK nodes (a DLS node's settings among them), Vector3 and Quaternion inputs and Target Transforms.
- `tests/Animation/AnimationGraphTests.cpp`: an animation graph saves and loads its skeleton, and saves none until one is set; IK nodes' joint fields are hinted as naming joints.

## Not yet

Each of these is added when a character needs it, not before.

- **Elliptical cones.** A shoulder moves further forwards than backwards; a cone aimed off the bone covers most of that, as Box3D's spherical joint does, but an ellipse would fit better, on both sides of the boundary at once.
- **Full-body IK and collision avoidance.** DLS already takes several weighted constraints on one chain; a tree of chains (both hands and the spine between them), and constraints that keep a limb out of the body, are the next steps on that road.
- **More from foot placement.** A softened two-bone IK, slowing the approach to full extension so a knee does not visibly snap straight; toes that bend over an edge; feet planted during the stance phase only, from foot-contact curves on the clips, so a swinging foot is not pulled to the ground; and placing feet on moving platforms.
- **Stretching**, letting a limb grow slightly past full extension to reach a target. It hides small gaps but changes bone lengths, so it would be an option of Two-bone IK rather than a solver of its own.
- **Smoothing targets.** A target that jumps (a new enemy picked) makes the solved pose jump. Smoothing belongs with the target, as a rate or a spring, and should share one implementation with smoothing a blend space's point.
- **IK outside graphs.** Gameplay can already call the solvers directly, but asking the animation system for a one-off reach on a character, without a graph node, would need a second path for resolving targets. Graph nodes only, until a game needs it.
- **Per-joint weights for Aim IK**, if one chain weight proves too coarse. The graph editor would need list editing of plain node fields first.
- **A gizmo for targets** in the viewport. A target entity is moved by the transform gizmo already; a gizmo for Vector3 inputs, in the skeleton's space, would make typed-in points easier to place than numbers.
- **Nodes that compute values** (an offset added to a Target Transform's position, a blend between two points). The IK nodes take plain values so these can feed them; whether a value is there (a target without an entity) would then have to flow through them too.
