# Physics

The physics subsystem puts a scene's entities into a rigid body simulation: crates that fall and tumble, floors and walls they land on, platforms that gameplay moves, and characters that walk over all of it without falling through or walking through walls. It also answers questions about the world for gameplay: what a ray hits, what a sphere would touch, what is near a point.

The code is in `src/Pikzel/Physics/`. The simulation itself is [Box3D](https://github.com/erincatto/box3d), Erin Catto's 3D successor to Box2D. Box3D's C API appears only in that directory: the rest of the engine sees components, Transforms and the `PhysicsWorld` interface, all in the engine's own types.

## Why Box3D

Box3D and Jolt were the candidates. Jolt is mature, has shipped in many games and is Godot's default; Box3D was released in 2026 and is at version 0.1. Box3D was chosen anyway:

- **It can be learned from.** Its solver is the same wide, SIMD, soft-step design as Box2D v3, which Catto explains in talks and on his blog, and its code is small and readable. That suits a codebase meant to be studied, where Jolt's size would hide how things work.
- **Its character mover is the right model.** Box3D provides the pieces of a geometric character controller (collision planes, a plane solver, a capsule cast) rather than a finished controller class. A character moved by gameplay and root motion, with physics only saying where it cannot go, falls out of them directly (see [Characters](#characters)).
- **It performs well.** Box2D v3's solver is fast, and Box3D carries its design over; published benchmarks put it ahead of Jolt on large scenes.

Being young has costs, managed as follows:

- **API churn.** Box3D is pinned to an exact commit in `cmake/Dependencies.cmake`, and upgraded deliberately. Its API is used only inside `src/Pikzel/Physics/`, so a breaking upgrade touches one subsystem, and the physics tests (stacking, queries, characters on walls, steps and slopes) show whether it still behaves.
- **Missing features.** Ragdoll tooling, which Jolt has, is the likely gap. What Box3D's joints support will be checked before ragdolls are designed.

## Components

Physics is set up with three components (`Physics/PhysicsComponents.h`), registered by `RegisterPhysicsComponents` so they are saved with scenes and edited in the properties panel like any other:

| Component | What it does |
|---|---|
| `Collider` | The entity's collision shape: a box, ramp, sphere, capsule, cylinder, cone or torus, in the entity's local space, with its density, friction and restitution. On its own it makes the entity static scenery. |
| `RigidBody` | With a `Collider`, makes the entity move: **dynamic** (moved by the simulation) or **kinematic** (moved by its Transform, pushing dynamic bodies aside). Damping, gravity scale and whether it may sleep. |
| `CharacterController` | A walking character: an upright capsule, the height of step it climbs and the steepest slope it stands on. It needs no `Collider` or `RigidBody`. |

The components hold settings. The Box3D bodies built from them are runtime state in the `PhysicsWorld`, which builds them when play starts and throws them away when it stops, so a scene can be saved, copied for undo and edited with no physics world. This is the same split as `MeshInstance` and the renderer's GPU meshes.

**Shapes.** Spheres and capsules are Box3D's own round shapes. Boxes, ramps, cylinders and cones are convex hulls: Box3D builds a hull from a set of points (`b3CreateHull`), here a box's eight corners, a ramp's six (a wedge in the box `HalfExtents` describes, rising towards local -Z), or rings of 16 points around a cylinder's ends or a cone's base, plus its tip. Box3D caps a hull at 128 half edges, which a 16-sided cylinder (96) fits within. A torus is not convex, and Box3D's triangle meshes only collide when they belong to static bodies, so a torus is a ring of 16 capsules end to end. A body with several shapes is a compound: Box3D sums the shapes' masses and collides each one separately, so a torus can fall, roll and be stacked like anything else. The capsules cut the ring's corners by about 2% of its radius.

**Scale** is taken from the entity's world transform when its body is built. Hulls (boxes, ramps, cylinders and cones) scale along each of their axes (a ramp scaled along Z is gentler, and one mirrored along Z faces the other way), so a cylinder scaled more along X than Z has an oval cross-section. Spheres and capsules stay round, taking the largest axis of the scale, since Box3D has no ellipsoids. A torus's ring scales along each axis, but its tube stays round. Because the hierarchy never shears (see [Scene.md](Scene.md#world-transforms)), a rotated child of a non-uniformly scaled parent still has a box-shaped collider.

**Mass** comes from density and volume, as in reality: a 1 m box of water, the default density, weighs a tonne. Setting masses directly is easy to get wrong in ways that make stacks unstable (a heavy box on a light one), and densities keep the ratios physical.

**Primitives.** The editor's Create Primitive menu adds an entity with a built-in primitive mesh (see [AssetSystem.md](AssetSystem.md#assets-without-files)) and a `Collider` sized to fit it (`InstantiatePrimitive` and `MakePrimitiveCollider`, in `Scene/PrimitiveInstantiation.h`). Each shape gets the collider of the same name, except the plane, which gets a box 10 cm thick with its top face level with the plane, so fast objects do not pass through it between steps. A new primitive has no `RigidBody`, so it is static until one is added.

**Fitting a collider to a model.** A `Collider` added to an entity in the properties panel starts out fitted around the meshes of that entity and everything below it (a model dragged into the scene, say), not as the default 1 m box at its origin. Changing its shape refits it, since a box's half extents say nothing about the radius of a capsule around the same model, and **Fit to Meshes** refits it on request. The editor measures the meshes in their bind pose (`ComputeMeshBounds`, in `Scene/MeshBounds.h`, an axis-aligned box in the entity's local space), and `FitCollider` (in `PhysicsComponents.h`) turns that box into the shape's fields. The bind pose, rather than the pose the model is animated in now, keeps the fit from depending on which frame of which clip happens to be showing, and is cheap: each mesh asset keeps the box around its vertices, in the bind pose for a skinned mesh, which is carried into the entity's space by its corners, so nothing is skinned. The renderer has bounds of its own, but they are wrong for this. It needs a box for every skinned mesh every frame, as it is animated, for culling and shadows, so it makes one cheaply: a box per joint, around every vertex the joint moves even slightly, carried with the joint. That never misses a vertex, but a box turned with its joint sticks out well past the mesh, below the sole of a turned foot by a good part of the foot's length, which is fine for culling and would put a character's feet 10 cm into the ground. A box or ramp takes the box as it is; a sphere touches its faces; a capsule, cylinder or cone stands along Y, as tall as the box and as wide as its wider side; a torus lies in XZ around it. The round shapes take in the whole width, so a character with its arms out gets a fat capsule: it is a starting point to adjust. The fitting divides out the entity's world scale the same way `PhysicsWorld` applies it (per axis for hulls, the largest axis for round shapes), so a fitted shape on a scaled entity comes out around the meshes. A box around a model is only a box: a tighter shape, such as a convex hull of the model's vertices, needs collider cooking (see "Not yet").

**Fitting a character to its model.** A `CharacterController` added in the properties panel is sized the same way, and **Fit to Model** resizes it (`FitCharacterController`). Its height is the top of the model above the entity's origin, and its radius is half the narrower of the model's width and depth: the thickness of its body, since the wider side usually includes arms held out, and a capsule around those would not fit through a door. A character's capsule is neither scaled nor turned with its entity, so the model is measured in world units. The ground spring needs no room of its own: at rest it holds the capsule's bottom `StepHeight` above the ground with the ground at the entity's origin, so the origin is where the feet stand, and the model's top is the capsule's top. What does matter is where the model's feet are. The capsule has no offset, so a model whose lowest point is not at its entity's origin floats above the ground, or sinks into it, by the difference; the panel warns, as of the last fit, when that is more than 2 cm (`GetCharacterFootOffset`), and the fix is to move the model's meshes, not the capsule.

**Collision shapes for models** are not here yet. The simple shapes cover blocking out a level and the props in it; convex hulls and triangle meshes built from models come with collider cooking in the asset pipeline.

## The physics world

`PhysicsWorld` (`Physics/PhysicsWorld.h`) owns the Box3D world and the records tying its bodies to entities. `World` owns one and runs it once a frame, as its own step:

1. Clock
2. Input
3. Gameplay
4. Animation
5. Root motion
6. **Physics**
7. Late gameplay
8. Transforms

It comes after root motion, so that physics has the final say on where characters go, and before late gameplay, so that a camera follows where a character really ended up. Gameplay's queries in step 3 see the simulation as it was left by the last frame's step 6.

### Keeping the simulation in step with the scene

The scene's components are the source of truth, and the physics world follows them. Each Update:

- **Builds and removes bodies.** An entity that has gained a `Collider` gets a body; one whose collider was removed, or that was destroyed, loses it. Entity handles carry a version (see [Scene.md](Scene.md#entity-handles)), so a body is never mistaken for a new entity in a reused slot.
- **Rebuilds changed bodies.** Each body remembers the settings it was built from: the collider, the rigid body and the world scale. If they differ, it is rebuilt. Box3D can change some settings in place, but rebuilding handles every change the same way, and changes are rare: a designer adjusting a collider while the game runs.
- **Notices Transforms set by something else.** A dynamic body remembers the local Transform the simulation last wrote. If the Transform differs, gameplay, the gizmo or undo set it, and the body is teleported there. A static or kinematic body remembers the world transform it was last placed at, so it also follows a moving parent.

That last point is what makes editing during play work without special cases: dragging a crate with the gizmo moves its body, and undo puts it back.

### Kinds of body

- **Static** bodies never move in the simulation. Moving one teleports it.
- **Kinematic** bodies follow their Transform, which gameplay or animation sets. Before the frame's steps, each is given the velocity that takes it from where it is to its Transform by the end of them (`b3Body_SetTargetTransform`), so it sweeps there, and contacts push dynamic bodies out of its way with unlimited force, as a moving platform or door should. While the world is paused they are teleported instead.
- **Dynamic** bodies are moved by the simulation, and their poses are written to their Transforms. Gameplay moves them with `SetLinearVelocity` and `ApplyImpulse`, or teleports them by setting the Transform.

A body is placed by its entity's world transform and its results written back relative to the parent, so bodies can be children of other entities. A dynamic body is simulated in world space, though: a parent that moves does not carry it along.

### The fixed time step

The simulation always advances in steps of `FixedDeltaTime` (1/60 s), each split into four sub-steps by Box3D's solver. A solver behaves differently with different step lengths: springs and contacts are stiffer or softer, stacks settle differently, and long steps let fast objects tunnel through thin ones. With a variable step, a game would behave differently on a fast computer than a slow one. Each Update adds the frame's time to an accumulator and takes as many whole steps as fit, carrying the remainder over (Glenn Fiedler's "Fix Your Timestep!" is the classic explanation).

A frame rarely ends exactly on a step, so the simulation and the frame differ by up to one step. Drawing bodies at the last step would show them moving unevenly: two steps one frame, none the next. Instead dynamic bodies are drawn **interpolated** between their last two steps, by how far the accumulator is into the next one. They are drawn up to one step (16 ms) behind the simulation, which is not noticeable, and move smoothly at any frame rate. The alternative, extrapolating ahead of the last step, would draw them on time but overshoot into walls when they hit something.

`World` limits a frame to 0.1 s, so a frame takes at most six steps; a long hitch slows the simulation down rather than making each frame do more and more work to catch up.

### Pausing

While the world is paused the physics step still runs, with no time passing: bodies are built, rebuilt and moved to match the scene, but nothing is simulated. Everything moved while paused is teleported, kinematic bodies and characters included, so that an entity can be dragged through a wall in the editor without sweeping into it.

### Runtime state

The physics world is runtime state, like the camera stack (see [Scene.md](Scene.md#the-world-running-a-scene)). `World::ClearRuntimeState` throws it away when play stops or a new scene is set, and the next Update builds it again from the scene. A previewed scene (the editor editing) runs no physics at all.

## Characters

A rigid body is the wrong tool for a character. Friction fights its walking, it topples over, it bounces off the edges of steps and slides down slopes it should stand on, and gameplay can only push it with forces and hope. Games instead move a character's shape themselves and use the physics world only to find out what it would hit. Box3D's term is a *geometric mover*; Unity's `CharacterController` and Unreal's `CharacterMovementComponent` work the same way.

`CharacterController` works with how characters already move. A character's Transform is moved by root motion, or by `PlayerCharacter` for clips made to play in place, exactly as before there was physics. The physics step takes the difference between where the character was and where its Transform now is as the move it *wants*, finds how much of that move the world allows, and puts the Transform there. Animation and gameplay keep full control of how the character moves; physics only says where it cannot go. Neither the animation system nor `PlayerCharacter` knows about physics, apart from the jump.

### Moving the capsule

The algorithm is in `Physics/CharacterMover.cpp`, after Box3D's own sample movers. Each frame:

1. **The ground spring.** The capsule floats `StepHeight` above the character's feet. A ray cast down from its lower hemisphere looks for ground; if it finds walkable ground within reach, a spring (Box3D's "pogo") pushes or pulls the capsule towards its rest height above it, and the character is grounded.
2. **Gravity**, in the air only. On the ground the vertical speed is zero, and the spring holds the character at the right height.
3. **Collide and slide.** Find the planes of the surfaces the capsule touches (`b3World_CollideMover`); find the position closest to the target that is on the right side of all of them (`b3SolvePlanes`); sweep the capsule towards it (`b3World_CastMover`), stopping at anything the planes did not know about. Repeat from where it got to, a few times at most.
4. **Push** dynamic bodies among the planes out of the way.
5. **Clip** the vertical speed against the planes, so a jump into a ceiling stops rising.

**Why float the capsule?** A capsule on the ground is stopped by the edge of every step, and catches on small bumps. Floating it lets a step lower than `StepHeight` pass beneath, and the ray, finding the higher ground, lifts the capsule onto it. The ray reaches `StepHeight` further than the rest height, so walking off a step or down a slope the spring pulls the character down to the ground below, rather than letting it launch off the edge.

**Slopes.** Ground steeper than `MaxSlopeAngle` is not walkable: the spring ignores it, so the character falls against it and slides down its plane. On walkable ground the move is tilted to follow the slope, by `-(n.x·x + n.z·z) / n.y` for a ground normal `n` and a move `(x, z)`. Without it the spring alone would carry the character up a slope, lagging behind and leaving the feet a few centimetres into the ground at a run.

**Why no gravity on the ground?** An early version applied gravity all the time, as Box3D's samples do. A spring holding up a constant force settles compressed, by `g·dt·(2ζ + ωdt)/ω`, which left characters standing 1.3 cm into the ground. With the ground holding the character, the spring rests at its rest length.

**The character's velocity.** The character has no velocity of its own apart from falling: its horizontal movement comes from its Transform each frame. That keeps root motion exact, and is why the mover runs once per frame with the frame's length rather than at the fixed step. Moving a character is a series of queries, not a simulation, so the length of the step does not change how it behaves.

**Pushing.** For each dynamic body it touches, the character applies the impulse that makes the body's velocity at the contact point, along the contact normal, match the character's: the solver's contact constraint, with the character treated as infinitely heavy. `impulse = -(v_rel · n) / k`, where `k = 1/m + (r × n) · I⁻¹ (r × n)` is how hard the body is to move along `n` at that point, its mass and its resistance to turning together. The character pushes at the speed it meant to go, not the speed it managed: pressed against a crate it has barely moved, and would push nothing.

**Jumping.** Gameplay sets `VerticalSpeed`, and gravity brings it back down. `PlayerCharacter` does this when the jump action is pressed and the controller says the character is on the ground, at `JumpSpeed` (rising `JumpSpeed² / 2g`, a little less with gravity applied once a frame).

**Limitations.** The character is not a body. Other bodies do not collide with it (it pushes them, but a falling crate passes through it), and queries do not find it. Giving it a kinematic capsule body is the obvious next step, with care that the mover ignores its own shape and does not push things twice. Moving platforms do not carry the character yet either.

## Queries

`PhysicsWorld` answers questions about the world, for gameplay (through `GameplayContext::physics`) and anything else that holds the world:

- `CastRay(origin, direction, maxDistance, ignored)`: the first collider a ray hits.
- `CastSphere(origin, radius, direction, maxDistance, ignored)`: the first collider a moving sphere touches, a ray with thickness.
- `OverlapSphere(center, radius)`: every entity with a collider touching a sphere.

A hit is a `PhysicsHit`: the entity, the point, the surface normal and the distance. Each Box3D shape's user data points at the record of the body it belongs to, which holds the entity, so turning a hit back into an entity costs nothing. The entity to ignore, usually the one asking, is skipped in Box3D's callback rather than by collision filters, which do not exist yet (see below).

Queries see the simulation as of its last step, which is where bodies really are, not the interpolated poses they are drawn at.

## The editor

The viewport's **Physics** toggle draws every collider: static grey, kinematic blue, dynamic orange, and characters' capsules green (`PikzelEd/PhysicsDebugLines.cpp`). The wireframes are built from the components, sized as the physics world sizes its shapes, rather than taken from the physics world, so they show while the scene is edited, with no physics world, and follow a collider's fields as they are dragged.

While the scene plays, the view also draws each character's ground spring, from `PhysicsWorld::InspectGroundProbe`: the ray down from the capsule's lower hemisphere to where it hit (green if that grounded the character, red if the ground was too steep, grey if it did not ground it, as while jumping), the rest of its reach in grey, and a yellow cross where the ground would be with the spring at its rest length. The gap between the yellow cross and the hit is how far the spring is squashed or stretched: on flat ground at rest they meet, and stepping up onto a ledge shows the hit jump above the cross for a few frames as the spring lifts the capsule. The ray is drawn where it was cast, at the start of the character's last move, so at a run it trails the capsule by a few centimetres.

## Threading

Everything runs on the calling thread. Box3D can spread a step across worker threads given a task system (`b3WorldDef::enqueueTask` and `finishTask`); when the engine has a job system, Box3D will be handed it without changing `PhysicsWorld`'s interface. Box3D's queries are not safe to run during a step, which suits the frame: queries happen in gameplay, before the physics step, or after it.

## Not yet

- **Collider cooking:** convex hulls and triangle meshes built from models by the asset pipeline, with no GPU needed.
- **Collision layers and filtering**, and queries that take them.
- **Contact and trigger events** delivered to gameplay systems: sensors (Box3D's triggers) and contact begin/end.
- **Joints and constraints**, then ragdolls and powered ragdolls driven towards an animated pose, once Box3D's joint support is checked.
- **The character as a body** (see [Characters](#characters)), moving platforms, and a spring arm for the third person camera using `CastSphere`.
- **Editing collider sizes in the viewport**, with handles on the wireframes.
- **Multithreaded stepping** through a job system.
