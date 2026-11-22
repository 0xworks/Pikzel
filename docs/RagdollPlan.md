# Ragdoll Plan

This plan sets out how ragdolls are added to Pikzel: what the first milestone covers, where each part lives, and the order to build it in. It is a plan, not documentation of existing code. As each part lands, its description moves into [Physics.md](Physics.md) and [Animation.md](Animation.md), and this file is retired once the milestone is done, as the job system plan was.

## Goals for this milestone

- A character switches to a limp ragdoll mid-animation, keeping the velocities its limbs had, so a running character falls forwards rather than dropping on the spot.
- It blends back from the ragdoll to animation (a get-up clip, say), over a time gameplay chooses.
- Ragdolls are described per skeleton, generated automatically from the skeleton and its skinned meshes, and adjusted by hand in the editor.
- While animated, a character's ragdoll bodies can follow the pose kinematically, so rays and sphere casts hit limbs and report which joint they hit.
- A limp ragdoll moves like a body rather than a puppet: its joints slow as they near their limits, and drift towards a relaxed pose (see [Weight and tension](#weight-and-tension)).
- Gameplay and C# scripts switch ragdolls on and off and push or spin individual limbs.
- The editor draws ragdoll shapes and limits, and the Sandbox has a scene that shows it all.

Not in this milestone: **powered ragdolls** (joint springs driven towards the animated pose each frame, for hit reactions and stumbles), elliptical swing limits, self-collision between a ragdoll's own limbs, and ragdolls of non-humanoid skeletons beyond what hand-editing allows. The design leaves room for each, and powered ragdolls are the next milestone. They use the same joint springs as the relaxed pose below, with the animated pose as the target instead, and can hand body parts to physics one at a time (upper body first, legs last) by a bone mask, so a character stumbles before it falls.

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
3. **Give each joint default limits** by its role: ball joints for hips, spine, neck and shoulders, hinges for knees and elbows, with angles from Box3D's sample as a starting point. Box3D limits a cone to 90°, and a shoulder swings further than that from the arm hanging down, so the shoulder's cone axis is aimed out and forwards from the body, between the arm's extremes, and the 90° cone covers the range around it. Hips are treated the same way, aimed down and forwards.
4. **Give each joint a relaxed rotation** (see [Weight and tension](#weight-and-tension)): hinges a bend (knees about 50°, elbows about 30°), ball joints their rest pose until a designer sets better.

The designer then adjusts it in a ragdoll editor panel, beside the bone mask editor.

### Weight and tension

A plain ragdoll, hard limits and nothing else, looks weightless: within its limits a joint swings at any speed, stops dead or bounces off the limit, and stays wherever it ends up, so a ragdoll settles with its arms over its head, a pose no unconscious body holds. Three small additions make it read as a body, following Lincoln Margison's video "Improving ragdolls forever" (2026):

**A relaxed pose.** Each joint is pulled gently towards a relaxed rotation, standing in for muscles at rest. The reference is the neutral body posture NASA measured in microgravity: knees and hips bent, shoulders rolled forwards, arms forwards with elbows bent, feet relaxed. Box3D gives this for free: its spherical and revolute joints have a spring with a target (`b3SphericalJoint_SetTargetRotation`), so each bone gets a relaxed target and the ragdoll a weak spring (well under 1 Hz, heavily damped). Under gravity it barely shows while falling, but changes how the body lands and the pose it comes to rest in. It is also exactly the mechanism powered ragdolls will use, with the animated pose as the target instead, so building it now is the first half of that milestone.

Generated relaxed rotations are rough, since rest poses (T or A) and joint axes differ from rig to rig. The editor sets them from a pose instead: choose a clip and a time, or pose the character, and **Set Relaxed Pose** stores each bone's rotation relative to its parent.

**Soft limits.** A joint slows as it nears a limit, as ligaments and tendons stretch, rather than hitting it at full speed. Box3D's limits are hard, and its per-joint softness (`constraintHertz`) also softens the joint's hold on its anchor, letting limbs pull apart, so it is not the tool. Instead, before each step, the `RagdollSystem` reads each joint's angles (`GetConeAngle`, `GetTwistAngle`, a hinge's angle) and raises its friction, the maximum torque of a motor held at zero speed, as the angle enters a band near its limit: from the ragdoll's `jointFriction` to a stronger `limitFriction` at the limit. A few lines per joint per step, done in plain sight, and it keeps Box3D's limits as they are for what is past them.

**Spin on impact.** When gameplay knocks a ragdoll (an explosion, a hit), a push to the body alone moves it as one piece. Adding a turn to the shoulders and hips (arms thrown back, legs swung forwards because the feet were planted), with a little randomness so the limbs do not move alike, makes the flight look natural. The physics API takes an angular impulse per bone; the choice of which bones and how much is gameplay's, with a helper for the common case of a blast from a point.

The asset gains a per-bone `relaxedRotation` and, ragdoll-wide, `relaxedHertz`, `relaxedDampingRatio`, `limitFriction` and the width of the soft band (`softLimitAngle`). All are optional, with defaults that leave a file from step 1 meaning what it meant, so the format stays at version 1. (They landed in step 2, which needs `relaxedRotation`; see below.)

### A RagdollSystem in Scene bridges animation and physics

Physics must not need skeletons or the asset manager. `PhysicsWorld` gains a small ragdoll API that knows only bodies, shapes and joints placed in the world:

- create a ragdoll for an entity from a description already in world space; destroy it;
- set its bodies kinematic and give them target transforms (following animation), or make them dynamic (simulating), keeping their velocities;
- read its bodies' interpolated transforms after the step;
- push a bone with an impulse, or spin it with an angular impulse;
- read its joints' angles, and set each joint's spring target and friction, before a step;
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
2. **Fitting.** *Done.* `FitRagdoll` from a skeleton and its skinned meshes, including shoulder and hip cone axes aimed to fit Box3D's 90° cone, and default relaxed rotations. The relaxed pose and soft limit fields in the asset (moved here from step 3, since fitting fills `relaxedRotation`). Tests on a small procedural skeleton and on a Sandbox character: the expected joints chosen, capsules containing most of their vertices, hinges on knees and elbows.
   What landed, and where it differs from the sketch above:
   - `FitRagdoll` is in `Asset/RagdollFitting.h`. It needs a skeleton (Animation), skinned meshes (`MeshAsset`) and `RagdollDefinition` (Physics); Asset already depends on all three, while Physics must not know skeletons or meshes and Animation must not know meshes or physics.
   - **The head's body is on the neck joint**, carrying the head, as in Box3D's sample, so the head turns about the base of the neck. A rig with no neck joint gets the body on its head.
   - **A cone can be aimed off the bone: `RagdollJoint::coneAxis`**, a new optional field. Step 1's joints had the cone centered on the bone's bind direction, which cannot aim a shoulder's cone between the arm's extremes. `coneAxis` is the cone's center, in the bone's joint frame at the bind pose, fixed to the parent: the parent's side of the joint is the bone's frame turned by the shortest rotation from `axis` to `coneAxis`. The bind pose must lie inside the cone (checked). Without it, a joint means what it did in step 1. The shoulder's cone is 85°, aimed out, forwards and a little down (the arm can hang straight down and reach forwards and up, but not fully overhead or far behind); the hip's is 60°, aimed 45° down and forwards. A cone that would leave an unusual bind pose outside it is widened, or left on the bone's axis.
   - **`relaxedRotation` is a change from the bind pose**: a unit quaternion in the bone's joint frame, applied after the bind pose's rotation of the bone relative to its parent. Identity is the bind pose, so a step 1 file relaxes to its bind pose. Step 3 turns it into Box3D's spring target in the joint frames it builds.
   - **Hinge limits are anatomical, not Box3D's.** Box3D's sample measures its hinge limits (±30° knee, ±35° elbow) from an already bent reference, so they do not carry over. Fitted knees run from straight to 140°, elbows to 145°, measured from however bent the limb is in the bind pose. The axle is signed so that a positive angle bends the limb the natural way. Ball joint numbers do come from the sample: spine 35° cone and ±17.5° twist, neck 30° and ±17.5°, shoulder twist ±20°, hip twist ±10°.
   - **Torso capsules lie across the body**, left to right, as in Box3D's sample, rather than along the spine: a torso is wider than it is deep, and a capsule standing up the spine would have to be as deep as the torso is wide. Limbs and the neck run along their bones.
   - **Vertices far from a body's bone are left out** (more than 0.25 m, or three quarters of the bone's length). A cloak or strap skinned to the chest that hangs to the floor, or a slung weapon, would otherwise make a capsule enormous. Clothing close to the body still widens it, so the fit is best given the body mesh alone. **Step 5's panel should let the designer choose which meshes to fit to**, defaulting to all.
   - Capsule radius takes in 90% of a body's vertices, and its ends are as far in as they can be while still holding the vertices inside that radius, leaving out the furthest 2% at each end.
   - The character's up, left and forward are worked out from the skeleton (hips to neck, right limb to left limb), so the fit works whichever way the model faces, in a T or an A pose.
   - Shapes and joint frames are in the joint's frame: its bind position and rotation, not its scale, so sizes stay in metres.
   - Fitted ragdolls turn the relaxed spring and soft limits on, at 0.5 Hz with a damping ratio of 1, and friction rising to 20 N·m over the last 0.25 rad before a limit. These are starting points that nothing simulates until steps 3 and 4.
   - The compiled asset format went to version 23 for the new fields; `.pkragdoll` stays at version 1.
3. **Physics API.** *Done.* Ragdoll bodies and joints in `PhysicsWorld`, kinematic following, simulating with velocities kept, readback with interpolation, linear and angular impulses, joint angles, spring targets and friction, bone in hits. Tests: a ragdoll dropped on the ground comes to rest with every joint within its limits; with gravity off, a relaxed spring brings a bent joint back to its relaxed rotation; kinematic bodies follow targets; results identical on 0, 1, 3 and 8 workers.
   What landed, and where it differs from the sketch above:
   - **The description is the definition plus a placement per bone**, not a separate world-space copy of it: `CreateRagdoll(entity, definition, placements, settings)`. Each `RagdollBonePlacement` gives the bone's world pose (its joint's position and rotation, without scale), its **bind rotation relative to its parent bone**, which the joint frames need and only the skeleton knows, and optional starting velocities (for switching on without kinematic following). `RagdollSettings` gives the layer, a uniform `scale` for the definition's shapes (a character scaled from its skeleton's units; densities are kept) and whether it starts kinematic. Physics resolves parent names to indices itself; the definition is checked again (`CheckRagdollDefinition`), and a placement count that does not match throws.
   - Bodies are built in bone order the moment `CreateRagdoll` is called (it creates the Box3D world if no `Update` has yet), so queries see them at once. A ragdoll whose entity is destroyed is destroyed at the next `Update`; `Clear` destroys them all.
   - **Joint frames**: on the bone, Z along `axis` at the joint (the bone's origin); on the parent, `bindRotation * coneTurn * axisRotation`, where `coneTurn` is the shortest rotation from `axis` to `coneAxis`. **The anchor on the parent is where the bone's joint is as built, not in the bind pose**, so a ragdoll built in a pose whose bone lengths differ from the bind pose's (a stretched or scaled joint) does not jump. In the bind pose a ball joint reads zero twist and a swing equal to the angle from `axis` to `coneAxis`; a hinge reads zero.
   - **Spring targets use the relaxed rotation's convention**: `SetRagdollJointTarget(entity, bone, rotation)` takes a change from the bind pose in the bone's frame, exactly what `RagdollBone::relaxedRotation` holds, and turns it into Box3D's frame-B-relative-to-frame-A target (`inverse(coneTurn * axisRotation) * rotation * axisRotation`). A hinge takes the twist of that about its axle. So step 4 passes `relaxedRotation` as it is, and powered ragdolls will pass the animated pose's change from bind.
   - `SetRagdollJointTarget`, `SetRagdollJointSpring` and `SetRagdollJointFriction` do nothing when the value is unchanged, so step 4 can call them every step without keeping a ragdoll awake; the first two wake the ragdoll on a change, friction does not. `GetRagdollJointAngles` returns a `RagdollJointAngles` (`coneAngle` and `twistAngle` for a ball, `hingeAngle` for a hinge).
   - Kinematic targets are given for all bones at once (`SetRagdollTargets`), kept until changed, and followed with `b3Body_SetTargetTransform` over the frame's steps; while paused they are teleported to. Making a ragdoll kinematic sets its targets to where it is. `GetRagdollBonePose` interpolates kinematic bones as well as dynamic ones, and `GetRagdollLinearVelocity` and `GetRagdollAngularVelocity` read a bone's velocity (for the switch, and for step 4's tests).
   - Ragdoll bones are `PhysicsBody` records with a `ragdollBone` index, owned by the ragdoll, so queries, contacts and sensor events name the character entity with no new code, and `PhysicsHit::bone` comes from the same record. A query ignoring the character entity passes through its ragdoll too.
   - **For step 4: the ragdoll's layer must not collide with the character's own capsule.** The group index keeps bones apart from each other, not from the character's `CharacterController` (a dynamic character's body, or a kinematic one's sweeps), which would otherwise push against its own kinematic limbs.
   - The "gravity off" test lets the ragdoll fall freely with nothing to land on, which is the same thing for its joints: the world's gravity is fixed, and adding a gravity scale for one test was not worth it.
4. **Ragdoll component and RagdollSystem.** *Done.* The component, its registration and serialization, the two `World` steps, controller suspension, following the pelvis, blending both ways, sockets, the relaxed spring targets and soft limit friction set before each step. Tests: soft limits lower a joint's speed as it nears its limit, against the same fall with them off; a ragdoll whose bone names a missing joint, or whose parent bone is not an ancestor, is reported and not built (moved from step 1); a kinematic ragdoll writes back the pose it was given; switching on mid-run keeps momentum; blending out ends exactly on the animated pose.
   What landed, and where it differs from the sketch above:
   - **The component is declared in Scene, registered with the physics components.** `Ragdoll` is in `Scene/Components/Ragdoll.h`, beside the `Animator`, since it names an asset, which Physics knows nothing of; `RegisterPhysicsComponents` registers it, after `CharacterController`, since a program without physics has no use for it. `Weight` is shown but neither saved nor editable. The build's generated C# wrappers (`Components.g.cs`) gained a `Ragdoll` struct with it, so scripts can already flip `IsSimulated`; step 6 adds the rest.
   - **Binding to the skeleton is `BindRagdoll`** (`Scene/RagdollSystem.h`), a free function that throws `std::invalid_argument` naming the bone, as `CheckRagdollDefinition` does, so the check is testable on its own. It also works out each bone's bind rotation relative to its parent bone, from the skeleton's rest pose, which stands for the bind pose here as it does in fitting. The system binds each (ragdoll, skeleton) pair once, logs a pair that fails once, and builds no ragdoll for any character with it.
   - **The ragdoll's own capsule: a collision layer, not a filter.** `Ragdoll::Layer` defaults to Debris, which the default layers already keep from colliding with Player and Character, and the system logs, once, a Ragdoll whose layer collides with its own `CharacterController`'s. Sharing the ragdoll's Box3D group index with the character would cover a dynamic character's body, but not a kinematic one, whose mover is queries, not a shape; a custom pair filter would cost a callback for every pair Box3D considers. The price is that limp bodies pass through other characters' capsules too, which many games want anyway. The reasoning is in `RagdollSystem.h`.
   - **Suspending the controller is `PhysicsWorld::SetCharacterSuspended`**, a new call: a suspended character is treated as having no controller (its capsule or body leaves the world, its contacts end, and its Transform is left alone) and is rebuilt where its Transform is when put back. The system zeroes `VerticalSpeed` on putting it back.
   - **Joints without bodies keep the local transform they had when the ragdoll took over**: the root above the hips, fingers, and a spine joint between two bones (it rides with the bone above it, and the bone below it is placed by its body). The pose is written in model space from the bodies, joint by joint, and turned joint-local for blending.
   - **Velocities from two poses** are the joint's movement plus the turn about it carried to the body's center of mass (Box3D's linear velocity is the center of mass's), from the two latest frames that advanced: so the frame of the switch counts, and a paused frame does not zero them.
   - **Following the pelvis moves the character, not its rotation**: under the pelvis, on whatever a ray straight down finds within the height the pelvis had above the character's origin when the ragdoll took over, or that far below the pelvis if nothing is found, so a body falling from a height takes the camera with it. Turning the character to lie along the body would suit some get-up clips, but which way depends on the clip, so it is left to gameplay with `GetFacing`, which says Up or Down: the character's forward when the ragdoll took over, carried by the pelvis's body.
   - Blending is joint-local both ways (`BlendPoses`), over `BlendInTime` from animation's pose to the ragdoll's and over `BlendOutTime` back. At a weight of 0 the system leaves animation's pose untouched, which is how blending out ends on it exactly. A ragdoll switched back on while blending out blends in from the weight it had.
   - **Soft limits** raise friction in a straight line from `jointFriction`, `softLimitAngle` from the nearest of a joint's limits (cone or twist for a ball, either end for a hinge), to `limitFriction` at it, from the angles of the last step: a frame behind the steps they are used in, too little to see. The relaxed spring and target are set every frame, which the physics world ignores when unchanged.
   - Settings that change how bodies are built (`Layer`, the character's scale, `IsKinematicWhenAnimated`) rebuild the ragdoll while animated, and are ignored while simulated. A recompiled ragdoll or skeleton releases the character's ragdoll and builds it again from the animated pose, simulated or not.
   - `World` runs 6a and 6b only while simulating, so previewing builds no ragdolls, and `World::GetRagdolls` reaches the system. 6b updates sockets again (`AnimationSystem::UpdateSockets`, now public) only when a ragdoll changed a pose. The system's state is cleared with the world's runtime state, and its assets with the scene's.
   - Not yet: `GameplayContext` does not carry the `RagdollSystem`, so a gameplay system reaches `GetFacing` through the world it was made with; step 6 or 7 should pass it, as the physics world is passed.
   - Tests are in `tests/Scene/RagdollSystemTests.cpp`, through `World`, as a game runs them: those listed above, plus binding on its own, the character following the pelvis to the ground and its controller suspended and put back, and identical poses on 0, 1, 3 and 8 workers.
5. **Editor.** *Done.* Ragdoll shapes and limits in the viewport's Physics view; the ragdoll editor panel (create from a skeleton, fit, edit bones, shapes and limits, Set Relaxed Pose from a clip frame, preview on the selected character); the component in the properties panel, flippable while playing.

   What landed, and where it differs from the plan:

   - **Drawing is `AddRagdollLines`** (`PikzelEd/PhysicsDebugLines.h`), beside the other physics lines, reusing their shape and arc helpers. Each bone's shape is drawn in its joint's frame from the skeleton's pose (`SkeletonPose::ModelPose`, or the rest pose before animation has run), and each joint's cone, twist or hinge range on the parent's frame, framed exactly as `PhysicsWorld::CreateRagdollJoint` frames it (including Box3D's choice of axis for `b3ComputeQuatBetweenUnitVectors` with opposite vectors). Drawing from the pose rather than from the bodies means the ragdoll shows while the scene is edited, and while it simulates it follows the bodies through the pose the system writes back. Ragdolls are drawn with the Physics view, and always while the ragdoll editor has one open.
   - `RagdollSystem::FindRagdoll` and `FindSkeleton` are new, public loaders for tools, as `AnimationSystem::FindSkeleton` is.
   - **The panel is `RagdollEditorPanel`**, following the material editor: an edited copy, Apply (save and compile) and Revert. A ragdoll that `CheckRagdollDefinition` rejects cannot be applied, and the panel says why; one that does not bind to its skeleton (`BindRagdoll`) can, with a warning, since a ragdoll names joints rather than belonging to a skeleton. Settings of the whole ragdoll, a bone list as a tree, Add Bone (a joint chosen from the skeleton; the bone hangs from the nearest bone above, taking over the bones below it that hung from that bone, or becomes the new root above the old one) and Remove Bone (children move up to its parent), and each bone's shape, joint and relaxed rotation (as Euler angles, through the properties panel's `RotationEditor`). Axes are made unit vectors again as they are dragged.
   - **No preview of its own: the viewport is the preview.** The edited copy is drawn (`GetPreview`, `RagdollPreview`) on every character whose `Ragdoll` uses the asset, and on the selected character, whether or not it has a `Ragdoll`, with the selected bone highlighted. A separate preview scene, like the clip viewer's, would have shown the ragdoll on a character in its bind pose, but not on the character as it stands in the scene, which is what it is fitted against. The simulation uses the compiled asset, so edits reach a playing ragdoll when applied; the system already rebuilds a ragdoll whose asset was recompiled (step 4).
   - **Creating**: New Ragdoll on a skeleton's menu in the asset browser fits a ragdoll to every mesh skinned to it (`PikzelEd/RagdollMeshes.h`: the meshes compiled from the skeleton's own source whose skin names it), writes it beside the model, and opens it. A skeleton that cannot be fitted still gets a file, with no bones. Double-clicking a `.pkragdoll` opens it, and ragdolls can be dragged onto a `Ragdoll` component's Asset.
   - **Fit** in the panel lists those meshes with a tick box each, all ticked to begin with, and replaces the bones, keeping the ragdoll's own settings.
   - **Set Relaxed Pose** works from a clip at a time (any clip in the project, chosen or dragged in), from the selected character's pose as it stands, or back to the bind pose. The relaxed rotation is `B⁻¹ P`, both from the pose's own skeleton, with joints matched by name, so a clip made for another skeleton with the same names and bind pose works too.
   - **The component needed nothing new**: the properties panel edits components while playing, so `Simulated` flips the ragdoll on and off live, and `Weight` shows the blend.
   - Not done: no tests for the panel (the editor has none), and the editor was built and run but not exercised by hand in this step.
6. **Scripting.** *Done.* The typed `Ragdoll` wrapper comes from the component registry; add pushing and spinning a bone, the blast helper, and the bone in query hits.

   What landed, and where it differs from the plan:

   - **Impulses wait for the bodies.** `RagdollSystem::ApplyImpulse` and `ApplyAngularImpulse` keep an impulse on the character and give it to the bone in the next `UpdateBeforePhysics`, after the ragdoll's bodies are made dynamic (or first built). Gameplay's usual move, switching a character to its ragdoll and pushing the bone that was shot in the same frame, would otherwise push a kinematic body, which ignores impulses, or no body at all when `IsKinematicWhenAnimated` is off. An impulse to a ragdoll still not simulating by then is dropped rather than kept, so that a push given while animated does not land seconds later when the ragdoll is switched on.
   - **The blast is `RagdollSystem::ApplyBlast`**, with a `RagdollBlast` of centre, radius, speed, spin, lift, layers and whether it switches ragdolls on. Its strength is a change of speed, not an impulse: each bone's impulse is its mass (from its shape's volume and density, as Box3D works it out) times the speed, falling linearly to nothing at the radius, so a hand and a torso fly alike, as they would in a shock wave. Each bone is also spun about the horizontal axis that tips it away from the centre, by an angular impulse from a rough radius of gyration (Box3D does not expose a body's inertia, and the spin need only look right), varied from bone to bone by a hash of the character's id and the bone, not a random number generator, so the same blast gives the same result every run. Dynamic bodies around it (found by `OverlapSphere`) are thrown at once, the same way; a character's own body is left to its ragdoll. A ragdoll is reached if any of its bones (or, before it has bones, its origin) is within the radius.
   - **Bones by name are the system's.** `RagdollSystem::GetBoneCount`, `FindBone` and `GetBoneName` read the character's ragdoll asset, which resolves the open question below: a hit carries the bone's index, and scripts turn it into a joint name through the `Ragdoll`.
   - **`GameplayContext` carries the `RagdollSystem`**, so C++ gameplay systems push ragdolls as scripts do, and the script system passes it to the native functions through `ScriptContext::ragdolls`.
   - **Scripts**: the generated `Ragdoll` wrapper has a hand-written half (`src/Pikzel.Managed/Physics/Ragdoll.cs`, beside `CharacterController`'s) with `BoneCount`, `FindBone`, `GetBoneName`, `TryGetBonePose`, `ApplyImpulse` (through the centre of mass or a point), `ApplyAngularImpulse` and `TryGetFacing`. `PhysicsHit.Bone` is the bone a cast hit, or -1; it takes the place of the padding `ScriptHit` already had, so the struct did not grow. `Physics.Blast` sets off a blast.
   - Tests: the system's queued impulses, dropped impulses, bone lookup and blasts (`tests/Scene/RagdollSystemTests.cpp`), and a C# script that finds bones, casts a ray at a character, switches it on and pushes the bone it hit, and sets off a blast (`tests/Scripting/ScriptPhysicsTests.cpp`).
7. **Sandbox and documentation.** A `Ragdoll` scene: the player character goes limp on a key or when a heavy ball hits it, and gets up; a flight of stairs to fall down; and a pair of ragdolls side by side, one with hard limits only and one with soft limits and a relaxed pose, to compare. Move the design into Physics.md and Animation.md, update the README, and retire this plan.

## Open questions

- ~~**Bone names in hits.**~~ Resolved in step 6: a hit carries the bone's index, and the `RagdollSystem` (from C#, the `Ragdoll`) turns it into the joint's name.
- **Mass.** Densities give realistic masses only if the capsules are close to the body's volume. A total mass on the asset, spread by volume, may be easier to tune. Step 1 stores a density per bone, as the sketch does; a total mass could be added later as an optional field that scales the densities. Fitted capsules hold most of a body's vertices, so they are a little larger than the body, and a fitted ragdoll is somewhat heavier than the character would be.
- **Several skeletons on one character.** A character with a weapon skeleton in its hand: the weapon is left out of the ragdoll and stays attached by its socket.
