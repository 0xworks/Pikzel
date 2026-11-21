# Ragdoll Plan

This plan sets out how ragdolls are added to Pikzel: what the first milestone covers, where each part lives, and the order to build it in. It is a plan, not documentation of existing code. As each part lands, its description moves into [Physics.md](Physics.md) and [Animation.md](Animation.md), and this file is retired once the milestone is done, as the job system plan was.

## Goals for this milestone

- A character switches to a limp ragdoll mid-animation, keeping the velocities its limbs had, so a running character falls forwards rather than dropping on the spot.
- It blends back from the ragdoll to animation (a get-up clip, say), over a time gameplay chooses.
- Ragdolls are described per skeleton, generated automatically from the skeleton and its skinned meshes, and adjusted by hand in the editor.
- While animated, a character's ragdoll bodies can follow the pose kinematically, so rays and sphere casts hit limbs and report which joint they hit.
- Gameplay and C# scripts switch ragdolls on and off and push individual limbs.
- The editor draws ragdoll shapes and limits, and the Sandbox has a scene that shows it all.

Not in this milestone: **powered ragdolls** (joint springs driven towards the animated pose each frame, for hit reactions and stumbles), elliptical swing limits, self-collision between a ragdoll's own limbs, and ragdolls of non-humanoid skeletons beyond what hand-editing allows. The design leaves room for each, and powered ragdolls are the next milestone.

## Decisions

### Bodies live inside the physics world, not as entities

A skeleton's joints are not entities (see [Animation.md](Animation.md#in-the-scene)): the pose is an array in `SkeletonPose`, read directly by the renderer. A ragdoll keeps it that way. A `Ragdoll` component on the character names a ragdoll asset, and the physics world builds one Box3D body per ragdoll bone, and one joint per bone to its parent bone, as runtime state, exactly as it builds bodies from `Collider`s today. Results are written back into `SkeletonPose::ModelPose`.

The alternative, spawning an entity per bone with a `Collider`, `RigidBody` and `BallJoint`, would reuse existing components and editor UI, and is what [Physics.md](Physics.md#joints) once suggested. But it reverses the joints-not-entities decision for exactly the case it was made for: every bone would go through the transform hierarchy each frame, the pose would make a round trip through the ECS, and a character's bones would crowd the hierarchy panel. It would also put the ragdoll's setup in every scene that uses the character, rather than once per skeleton.

### A ragdoll is an asset, per skeleton

Which joints get bodies, their shapes and their limits belong to a skeleton, not to one character in one scene. So a ragdoll is a source file, `.pkragdoll`, in the project's Assets folder, compiled into a `RagdollAsset`, following the bone mask's pattern (`BoneMaskFile.h`): JSON, naming the skeleton it was authored against, referring to joints by name.

```
{
   "format": "Pikzel Ragdoll",
   "version": 1,
   "skeleton": "3fa2c0ffee0123456789abcdef0123e1",
   "bones": [
      { "name": "Hips", "shape": "capsule", "center": [...], "axis": [...], "radius": 0.12, "halfLength": 0.08, "density": 1000 },
      { "name": "LeftUpLeg", "parent": "Hips", "shape": "capsule", ...,
        "constraint": { "kind": "ball", "axis": [...], "coneAngle": 0.8, "lowerTwist": -0.3, "upperTwist": 0.3 } },
      { "name": "LeftLeg", "parent": "LeftUpLeg", ...,
        "constraint": { "kind": "hinge", "axis": [...], "lowerAngle": 0.0, "upperAngle": 2.4 } }
   ],
   "jointFriction": 5.0
}
```

Shapes and joint frames are in the joint's own space, so they move with it whatever the pose. A bone's parent is the nearest ancestor joint that has a body, not necessarily its skeleton parent: spine joints in between ride rigidly with the bone below them.

Only a subset of joints get bodies, around a dozen for a humanoid (pelvis, two spine, head, upper and lower arms and legs), as in Box3D's own ragdoll sample. Fingers, toes, twist joints and the like keep the local transform they had relative to their parent when the ragdoll took over.

Joint limits as swing and twist are the representation [IK.md](IK.md) proposed for IK joint limits, so this data is the first step towards limits that IK and physics share.

### Generated, then adjusted

Writing a ragdoll by hand is tedious, so the editor makes one from a skeleton (`FitRagdoll`):

1. **Choose the joints**, by their normalised names (`NormalizeJointName` from retargeting, which already makes different rigs' names agree): hips, a lower and upper spine, head, and the upper and lower limbs.
2. **Fit a capsule to each** from the skinned meshes' vertices that the joint, and the body-less joints riding with it, move most: along the line from the joint to its child body's joint, as wide as those vertices are from that line. The mesh assets already hold skin weights in the bind pose.
3. **Give each joint default limits** by its role: ball joints for hips, spine, neck and shoulders, hinges for knees and elbows, with angles from Box3D's sample as a starting point.

The designer then adjusts it in a ragdoll editor panel, beside the bone mask editor.

### A RagdollSystem in Scene bridges animation and physics

Physics must not need skeletons or the asset manager. `PhysicsWorld` gains a small ragdoll API that knows only bodies, shapes and joints placed in the world:

- create a ragdoll for an entity from a description already in world space; destroy it;
- set its bodies kinematic and give them target transforms (following animation), or make them dynamic (simulating), keeping their velocities;
- read its bodies' interpolated transforms after the step;
- push a bone with an impulse;
- and report which bone a query hit (`PhysicsHit` gains the bone index).

A `RagdollSystem`, in `Scene` next to `AnimationSystem`, does the rest: it loads ragdoll and skeleton assets, resolves joint names to indices, builds descriptions from the current pose, hands kinematic targets to physics before the step, and writes the bodies back into the pose after it, blending as it goes. `World` runs it in two places, around the physics step:

```
4. Animation
5. Root motion
6a. Ragdolls: build or update ragdolls, set kinematic targets from the animated pose
6.  Physics
6b. Ragdolls: write simulated bodies into the pose, blend, update sockets
7.  Late gameplay
8.  Transforms
```

### The Ragdoll component

On the character, the entity with the `Animator` (so it finds its skeleton the same way, with `FindAnimatedSkeleton`):

| Field | Meaning |
|---|---|
| `Asset` | The ragdoll asset. |
| `IsSimulated` | Off: animation drives the pose. On: physics does. Gameplay and scripts flip it. |
| `IsKinematicWhenAnimated` | While not simulated, keep bodies following the pose, for queries and for velocities to hand over. Off saves the bodies until they are needed. |
| `BlendInTime`, `BlendOutTime` | How long the switch takes each way. Blending in is short (the body takes over at once in physics; only the drawn pose eases). |
| `Layer` | The collision layer of its bodies. |
| `Weight` | Runtime: how much of the pose is the ragdoll's now. |

**Switching on.** If the bodies were following the pose kinematically, they turn dynamic with the velocities they already have. Otherwise they are built at the current pose and given velocities from the last two poses. The character's `CharacterController`, if any, is suspended: its capsule leaves the world, so it does not hold the body up.

**While simulated.** The character entity's `Transform` follows the pelvis across the ground, so the camera follows, and so that when animation takes over again it plays where the body lies. The pose is written relative to it.

**Switching off.** The pose the ragdoll was in is kept, and animation's pose is blended over it, joint-local, by a weight going from 1 to 0 over `BlendOutTime`, while the bodies return to kinematic following. Which clip plays, a get-up facing up or down, say, is gameplay's choice; `RagdollSystem` tells it which way the pelvis faces.

### Collision within a ragdoll

A ragdoll's bodies do not collide with each other in this milestone: each ragdoll gets a Box3D group index of its own, negative, which Box3D reads as "never collide within the group". Adjacent bones overlap at their joints anyway, and limits keep limbs out of the body well enough to start with. Box3D's sample enables some self-collision, filtering a few pairs; that is left until a ragdoll is seen passing through itself.

## Build order

Each step builds, passes its tests and is usable before the next.

1. **Ragdoll asset.** *Done.* `RagdollAsset`, the `.pkragdoll` file, reading, checking and compiling it, and the asset type. Tests: round trip, rejection of bad files (unknown joints, a parent that is not an ancestor, limits out of range).
   What landed, and where it differs from the sketch above:
   - The data is `RagdollDefinition` (bones of `RagdollShape` and `RagdollJoint`), plain data in `Physics/RagdollDefinition.h`, named by joint names, so physics still needs no skeleton. (`Ragdoll` is left for the component.) `CheckRagdollDefinition` checks everything that needs no skeleton; the file reader (`Asset/RagdollFile.h`) and the compiled asset's reader both run it.
   - Shapes are capsules, spheres and boxes (a box has `halfExtents` and a `rotation` quaternion). Each writes only its own fields to the file.
   - Bones are listed parents first, and the first bone is the single root. That makes "parent not declared" and "cyclic" one check, and lets step 3 build bodies in order. The root has no `constraint`; every other bone must have one.
   - A cone is limited to [0, π/2], not [0, π]: Box3D's spherical joint asserts a cone of at most π/2. Twist and hinge angles are within ±0.99π, lower ≤ upper.
   - Limits are measured from the skeleton's bind pose: the joint frame is the axis in the bone's joint space, and the parent's side is that frame carried into the parent bone in the bind pose. Step 3/4 builds the joint frames that way.
   - **Checking against the skeleton is deferred to step 4.** The skeleton is another source's compiled asset, which may not exist yet when the ragdoll compiles (sources compile in parallel), and a changed model would not recompile the ragdoll, so the check could go stale. The `RagdollSystem` resolves names to joints anyway; it reports a bone whose joint is missing, or whose parent's joint is not an ancestor, and does not build that ragdoll. Those two rejection tests move to step 4.
2. **Fitting.** `FitRagdoll` from a skeleton and its skinned meshes. Tests on a small procedural skeleton and on a Sandbox character: the expected joints chosen, capsules containing most of their vertices, hinges on knees and elbows.
3. **Physics API.** Ragdoll bodies and joints in `PhysicsWorld`, kinematic following, simulating with velocities kept, readback with interpolation, impulses, bone in hits. Tests: a ragdoll dropped on the ground comes to rest with every joint within its limits; kinematic bodies follow targets; results identical on 0, 1, 3 and 8 workers.
4. **Ragdoll component and RagdollSystem.** The component, its registration and serialization, the two `World` steps, controller suspension, following the pelvis, blending both ways, sockets. Tests: a ragdoll whose bone names a missing joint, or whose parent bone is not an ancestor, is reported and not built (moved from step 1); a kinematic ragdoll writes back the pose it was given; switching on mid-run keeps momentum; blending out ends exactly on the animated pose.
5. **Editor.** Ragdoll shapes and limits in the viewport's Physics view; the ragdoll editor panel (create from a skeleton, fit, edit bones, shapes and limits, preview on the selected character); the component in the properties panel, flippable while playing.
6. **Scripting.** The typed `Ragdoll` wrapper comes from the component registry; add pushing a bone and the bone in query hits.
7. **Sandbox and documentation.** A `Ragdoll` scene: the player character goes limp on a key or when a heavy ball hits it, and gets up. Move the design into Physics.md and Animation.md, update the README, and retire this plan.

## Open questions

- **Bone names in hits.** A hit's bone index is cheap; turning it into a joint name for scripts needs the ragdoll asset. Likely the `RagdollSystem` answers it, or scripts get the name through the component.
- **Mass.** Densities give realistic masses only if the capsules are close to the body's volume. A total mass on the asset, spread by volume, may be easier to tune. Step 1 stores a density per bone, as the sketch does; a total mass could be added later as an optional field that scales the densities.
- **Several skeletons on one character.** A character with a weapon skeleton in its hand: the weapon is left out of the ragdoll and stays attached by its socket.
