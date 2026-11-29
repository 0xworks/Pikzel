# Physics

The physics subsystem puts a scene's entities into a rigid body simulation: crates that fall and tumble, floors and walls they land on, platforms that gameplay moves, and characters that walk over all of it without falling through or walking through walls. It also answers questions about the world for gameplay: what a ray hits, what a sphere would touch, what is near a point.

The code is in `src/Pikzel/Physics/`. The simulation itself is [Box3D](https://github.com/erincatto/box3d), Erin Catto's 3D successor to Box2D. Box3D's C API appears only in that directory: the rest of the engine sees components, Transforms and the `PhysicsWorld` interface, all in the engine's own types.

## Why Box3D

Box3D and Jolt were the candidates. Jolt is mature, has shipped in many games and is Godot's default; Box3D was released in 2026 and is at version 0.1. Box3D was chosen anyway:

- **It can be learned from.** Its solver is the same wide, SIMD, soft-step design as Box2D v3, which Catto explains in talks and on his blog, and its code is small and readable. That suits a codebase meant to be studied, where Jolt's size would hide how things work.
- **Its character movers are the right model.** Box3D provides the pieces of a kinematic character controller (collision planes, a plane solver, a capsule cast) and of a dynamic one (mover and pogo joints) rather than a finished controller class. A character moved by gameplay and root motion, with physics only saying where it cannot go, falls out of them directly, and so does one that is part of the simulation (see [Characters](#characters)).
- **It performs well.** Box2D v3's solver is fast, and Box3D carries its design over; published benchmarks put it ahead of Jolt on large scenes.

Being young has costs, managed as follows:

- **API churn.** Box3D is pinned to an exact commit in `cmake/Dependencies.cmake`, and upgraded deliberately. Its API is used only inside `src/Pikzel/Physics/`, so a breaking upgrade touches one subsystem, and the physics tests (stacking, queries, characters on walls, steps and slopes) show whether it still behaves.
- **Missing features.** Ragdoll tooling, which Jolt has, was the likely gap. Box3D's joints turned out to have what ragdolls need (cone and twist limits, springs with a target rotation, motors that serve as friction), and the tooling is the engine's own (see [Ragdolls](#ragdolls)).

## Components

Physics is set up with three components, and joints (see "Joints" below) with one more for each kind (`Physics/PhysicsComponents.h`), registered by `RegisterPhysicsComponents` so they are saved with scenes and edited in the properties panel like any other:

| Component | What it does |
|---|---|
| `Collider` | The entity's collision shape: a box, ramp, sphere, capsule, cylinder, cone or torus, in the entity's local space, with its density, friction and restitution, its collision layer, and whether it is a sensor (a trigger volume). On its own it makes the entity static scenery. |
| `RigidBody` | With a `Collider`, makes the entity move: **dynamic** (moved by the simulation) or **kinematic** (moved by its Transform, pushing dynamic bodies aside). Damping, gravity scale and whether it may sleep. |
| `CharacterController` | A walking character: an upright capsule on a collision layer, the height of step it climbs and the steepest slope it stands on, moved kinematically or dynamically. It needs no `Collider` or `RigidBody`. |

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
- **Dynamic** bodies are moved by the simulation, and their poses are written to their Transforms. Gameplay moves them with velocities, impulses and forces (below), or teleports them by setting the Transform.

A body is placed by its entity's world transform and its results written back relative to the parent, so bodies can be children of other entities. A dynamic body is simulated in world space, though: a parent that moves does not carry it along.

### Moving dynamic bodies

`PhysicsWorld` reads and drives a dynamic body by its entity, for gameplay and for scripts (see "Physics from scripts" in [Scripting.md](Scripting.md)):

- `GetBodyType` (empty for an entity with no body) and `GetMass`, as Box3D worked it out from the colliders' densities.
- `GetLinearVelocity`, `SetLinearVelocity`, `GetAngularVelocity`, `SetAngularVelocity`.
- `ApplyImpulse`, at the centre of mass or at a world point, and `ApplyAngularImpulse`: an instant change of momentum, for a kick or a jump.
- `ApplyForce`, at the centre of mass or at a world point, and `ApplyTorque`: a push over time, for thrust or wind.

Impulses change the velocity at once. Forces need care, because of the fixed step: Box3D clears a body's forces at the end of every step, so a force applied once between frames would act for only the first of the frame's steps, and how far it pushed would depend on how many steps the frame took. Instead the world **accumulates** the forces and torques applied during a frame on the body's record, applies the total before *each* of the next Update's steps, and clears it at the end of that Update. A force applied every frame is therefore a steady force, whatever the frame rate, and one applied for one frame acts for that frame's time. A force at a point adds the torque `(point - centre of mass) x force` about where the centre of mass is when it is applied.

Each does nothing to an entity without a dynamic body: static and kinematic bodies are moved by their Transforms. The exception is an entity whose body has not been built yet: gameplay that spawns a projectile and sets its velocity in the same frame does so before the next physics step makes its body. `SetLinearVelocity` and `SetAngularVelocity` keep what they are given for such an entity, and the step gives it to the body if it builds a dynamic one, so a bullet leaves the gun at speed rather than dropping for a frame. What is kept lasts until that step: an entity that is still not given a body forgets it, so a velocity cannot wait to surprise a body added much later. A dynamic character's body (see "Characters") takes linear velocities and impulses, an upward one launching it off the ground; angular ones do nothing, since its rotation is locked.

### The fixed time step

The simulation always advances in steps of `FixedDeltaTime` (1/60 s), each split into four sub-steps by Box3D's solver. A solver behaves differently with different step lengths: springs and contacts are stiffer or softer, stacks settle differently, and long steps let fast objects tunnel through thin ones. With a variable step, a game would behave differently on a fast computer than a slow one. Each Update adds the frame's time to an accumulator and takes as many whole steps as fit, carrying the remainder over (Glenn Fiedler's "Fix Your Timestep!" is the classic explanation).

A frame rarely ends exactly on a step, so the simulation and the frame differ by up to one step. Drawing bodies at the last step would show them moving unevenly: two steps one frame, none the next. Instead dynamic bodies are drawn **interpolated** between their last two steps, by how far the accumulator is into the next one. They are drawn up to one step (16 ms) behind the simulation, which is not noticeable, and move smoothly at any frame rate. The alternative, extrapolating ahead of the last step, would draw them on time but overshoot into walls when they hit something.

`World` limits a frame to 0.1 s, so a frame takes at most six steps; a long hitch slows the simulation down rather than making each frame do more and more work to catch up.

### Pausing

While the world is paused the physics step still runs, with no time passing: bodies are built, rebuilt and moved to match the scene, but nothing is simulated. Everything moved while paused is teleported, kinematic bodies and characters included, so that an entity can be dragged through a wall in the editor without sweeping into it.

### Runtime state

The physics world is runtime state, like the camera stack (see [Scene.md](Scene.md#the-world-running-a-scene)). `World::ClearRuntimeState` throws it away when play stops or a new scene is set, and the next Update builds it again from the scene. A previewed scene (the editor editing) runs no physics at all.

## Characters

A plain rigid body is the wrong tool for a character. Friction fights its walking, it topples over, it bounces off the edges of steps and slides down slopes it should stand on, and gameplay can only push it with forces and hope. There are two ways round that, and `CharacterController` offers both, chosen by its `Movement` field:

- **Kinematic** (the default). Move the character's shape directly and use the physics world only to find out what it would hit: a *kinematic character controller*, as PhysX, Bullet and Godot call it, and as Unity's `CharacterController` and Unreal's `CharacterMovementComponent` work. Box3D's term is a *geometric mover*, since it is built from geometric queries. The character goes exactly where it is told unless something is in the way. It is not part of the simulation: nothing can push it, and it stops whatever runs into its capsule, while it shoves what it walks into with up to `MaxPushForce` (see "Pushing" below).
- **Dynamic.** Make the character a rigid body after all, but one that cannot rotate, with no friction, steered by joints rather than by forces gameplay applies: a *dynamic mover*. It is part of the simulation, with a mass and a limited strength, so it is knocked aside by a heavy ball, strains against a heavy crate, weighs down a seesaw and rides a lift. In exchange it goes only roughly where it is told.

The difference is in how the character meets other bodies, not in how it walks: on its own, on static ground, the two move almost the same. Side by side (`tests/Physics/CharacterMovementComparisonTests.cpp`):

| | Kinematic | Dynamic |
|---|---|---|
| A 1 m ball (524 kg) thrown at it at 6 m/s | Does not move; the ball bounces off | Knocked about a metre aside |
| Walking at 3 m/s into a 1 m cube weighing a tonne, for 2 s | Stopped by it: its 1,500 N do not overcome the cube's 5,900 N of friction (with no limit, it would shove the cube 5 m at walking speed) | Moves it about half a metre, straining |
| A crate dropped on its head | Holds it up | Holds it up |
| Standing on a kinematic platform that moves | Left behind | Carried along |

The names are `BodyType`'s, deliberately: a kinematic character behaves much as a kinematic body does (it goes where its Transform says, and pushes dynamic bodies aside without being pushed back, though only as hard as `MaxPushForce` allows), and a dynamic character as a dynamic body does. The one way a kinematic character differs from a kinematic body is that it has no body in the simulation, so queries do not find it.

Which to use is a design decision, not a quality one. A game that wants precise, predictable control (a platformer's jumps, a character whose feet must match its animation exactly) wants kinematic movement; one that wants its characters to be part of a physical world wants dynamic.

Both work with how characters already move. A character's Transform is moved by root motion, or by `PlayerCharacter` for clips made to play in place, exactly as before there was physics. The physics step takes the difference between where the character was and where its Transform now is as the move it *wants*. A kinematic character finds how much of that move the world allows; a dynamic character takes the move's horizontal speed as the velocity to aim for. Either way the Transform is then put where the capsule ended up. Neither the animation system nor `PlayerCharacter` knows about physics, apart from the jump, and neither knows which kind of movement a character has.

Both float the capsule above the ground on a spring along a ray, for the same reasons (see "Why float the capsule?" below), find that ray's ground the same way (see "The skirt" below), and share the controller's capsule, step height, slope limit and spring settings. The fields used by one kind only are marked in `PhysicsComponents.h`.

### Moving the capsule kinematically

The algorithm is in `Physics/KinematicCharacterMover.cpp`, after Box3D's own sample movers. Each frame:

1. **The ground spring.** The capsule floats `StepHeight` above the character's feet. A ray cast down from its lower hemisphere looks for ground, with a skirt of rays around it if it finds none walkable (see "The skirt"); if walkable ground is found within reach, a spring (Box3D's "pogo") pushes or pulls the capsule towards its rest height above it, and the character is grounded.
2. **Gravity**, in the air only. On the ground the vertical speed is zero, and the spring holds the character at the right height.
3. **Collide and slide.** Find the planes of the surfaces the capsule touches (`b3World_CollideMover`); find the position closest to the target that is on the right side of all of them (`b3SolvePlanes`); sweep the capsule towards it (`b3World_CastMover`), stopping at anything the planes did not know about. Repeat from where it got to, a few times at most. On the ground, if that lost some of the move, **step up** (below): slide again from the capsule's rest height and lower it back down, and keep that if it got further.
4. **Push** dynamic bodies among the planes out of the way, shoving with no more than `MaxPushForce`.
5. **Clip** the vertical speed against the planes, so a jump into a ceiling stops rising.

**Why float the capsule?** A capsule on the ground is stopped by the edge of every step, and catches on small bumps. Floating it lets a step lower than `StepHeight` pass beneath, and the ray, finding the higher ground, lifts the capsule onto it. The ray reaches `StepHeight` further than the rest height, so walking off a step or down a slope the spring pulls the character down to the ground below, rather than letting it launch off the edge.

**Stepping up.** Floating alone climbs a step only if the spring lifts the capsule before the capsule reaches the next riser, and on stairs it often cannot. With steps 0.2 m high and 0.35 m deep, and a capsule 0.6 to 0.73 m wide, by the time the ray is over a step, and the spring starts lifting, the front of the capsule is at the next riser, still as much as a whole step low. The riser's face stopped it, and a character running up at 5.3 m/s lost nearly all its speed for a frame at every step. Its measured speed (`GroundVelocity`, below) dropped to about 1 m/s, so the run blended towards a walk and back, and the legs visibly jerked. So when a grounded character's slide falls short across the ground, the move is tried again the way most character controllers climb steps: sweep the capsule up, by however far it is below its rest height above the ground the ray found; slide from there; and sweep back down by as much, stopping on whatever it lands on, the edge of the step. If that went further, it is kept. The lift is never more than the spring's lag, so the capsule is never higher than it would be at rest: anything no taller than `StepHeight` passes beneath, as it always would at rest, and a taller step still blocks. Landing on the edge lifts the capsule only as far as the move needs, and the spring eases it up the rest of the way, so the character's height still climbs smoothly. A wall is unaffected: sliding from higher up gets no further, so the first slide stands.

**The skirt.** One ray is not always enough. With the character's centre just past the edge of a ledge, or balanced on a rail thinner than the capsule, the ray misses, though most of the capsule is over solid ground: the character drops until its rounded bottom catches the edge, then slides off. So when the central ray finds nothing walkable, eight more are cast from a ring at the capsule's radius around it, and of their walkable hits, the one needing the least spring movement is used. The ring faces the way the character is heading, so a tie goes to the ray in front. With no walkable hit, the central one is kept, and the character slides off the steep ground it found. Box3D's dynamic mover sample introduced it; both movers share it, in `Physics/CharacterGround.cpp`. It costs nothing when the central ray finds ground, which is nearly always. The price is visual: a character can stand with up to its radius hanging over an edge, and walking off one it hovers that much further before it falls.

**Slopes.** Ground steeper than `MaxSlopeAngle` is not walkable: the spring ignores it, so the character falls against it and slides down its plane. On walkable ground the move is tilted to follow the slope, by `-(n.x·x + n.z·z) / n.y` for a ground normal `n` and a move `(x, z)`. Without it the spring alone would carry the character up a slope, lagging behind and leaving the feet a few centimetres into the ground at a run.

**Why no gravity on the ground?** An early version applied gravity all the time, as Box3D's samples do. A spring holding up a constant force settles compressed, by `g·dt·(2ζ + ωdt)/ω`, which left characters standing 1.3 cm into the ground. With the ground holding the character, the spring rests at its rest length.

**The character's velocity.** The character has no velocity of its own apart from falling: its horizontal movement comes from its Transform each frame. That keeps root motion exact, and is why the mover runs once per frame with the frame's length rather than at the fixed step. Moving a character is a series of queries, not a simulation, so the length of the step does not change how it behaves.

**Pushing.** For each dynamic body it touches, the character applies an impulse along the contact normal `n`, as the solver's contact constraint would with the character treated as infinitely heavy. An impulse `j` changes the body's speed along `n` at the contact point by `j·k`, where `k = 1/m + (r × n) · I⁻¹ (r × n)` is how easily the body moves along `n` at that point, its mass and its resistance to turning together. With `v_b` and `v_c` the body's and the character's speeds along `n`, the body must end up moving away at no less than `v_c`. The character pushes at the speed it meant to go, not the speed it managed: pressed against a crate it has barely moved, and would push nothing.

The change of speed is made in two parts, because the character is limited in one and not the other:

- **Holding** brings `v_b` up to `min(v_c, 0)`: a body moving into the character is stopped, or slowed to the speed the character backs away at. This part has no limit. Nothing the simulation does moves a kinematic character, and the solver does not know it is there, so a body it held back from with less would simply pass into the capsule. Holding is what keeps up a crate dropped on the character's head (pushed up against its fall every frame, it rests there) and bounces off a ball thrown at it.
- **Shoving** brings `v_b` on from there to `v_c`, when the character moves towards the body: the effort of walking into something. The shoves of a frame together may use no more than `MaxPushForce × dt` of impulse, shared out in proportion when they ask for more. A body held back by more than `MaxPushForce` (by friction with the floor, a motor or its own weight up a slope) does not move, and the collision planes stop the character against it; one held back by less is shoved along, accelerating at what force is left over, up to the character's speed.

The default `MaxPushForce` of 1,500 N moves a crate of a hundred kilograms or two at walking pace (its friction with the floor, at the default 0.6, is 740 N for 125 kg), but not a tonne (5,900 N). Before the limit, a kinematic character shoved anything at the speed it walked, and a door held shut by a motor needed some 200,000 N·m to stop the player opening it by walking into it.

**Why a force, and why only for shoving.** The limit could have been a ratio of masses (shove only what is lighter than the character), but a kinematic character has no mass, and what resists it is usually not mass but friction or a motor; a force also matches how a dynamic character's strength is set (`MaxGroundForce`). Limiting holding too would make the character's capsule soft: a heavy enough ball would roll through it, since the character cannot be moved out of the way. So the character is unstoppable and immovable, as a kinematic body is, but only as strong as `MaxPushForce` when it does the pushing.

**Motors need a margin.** The shove reaches a body as one impulse at the start of a physics step, as if the force had acted over the whole step at once. Box3D limits a joint motor's impulse per sub-step (`maxMotorTorque × h`), so the motor cancels the shove over the first few sub-steps, and the body moves a little meanwhile, which a motor holding a speed of zero never takes back. A motor only just stronger than the push therefore yields, slowly: in `CharacterControllerTests.cpp`, a door the 1,500 N character pushes 0.9 m from its hinge (1,350 N·m) creeps open against 2,000 N·m, is held perfectly still by 3,000 N·m, and swings open against 1,000 N·m. A force spread over the sub-steps would avoid this, but the mover runs once a frame and the world may take any number of steps in it, so the force would act for the wrong time. About twice the push's torque is enough.

**How fast it really went.** After moving it, physics writes `GroundVelocity`: how far the character got this frame over the frame's length, less the velocity of the ground under it where the ray hit. Measured from where the character ended up rather than where it was asked to go, it is smaller against something in the way. Relative to the ground, it is what animation should show (see [Gameplay.md](Gameplay.md#player-character)): a kinematic character on a moving platform is not carried, and slides over it, which it reports as walking backwards over it.

**Jumping.** Gameplay sets `VerticalSpeed`, and gravity brings it back down. `PlayerCharacter` does this when the jump action is pressed and the controller says the character is on the ground, at `JumpSpeed` (rising `JumpSpeed² / 2g`, a little less with gravity applied once a frame).

**Limitations.** The character is not a body. Queries do not find it, moving platforms do not carry it, and it has no mass: its strength is a setting rather than the result of its weight and footing, and nothing can push it back. Dynamic movement is the answer to all three.

### Moving the capsule dynamically

The algorithm is in `Physics/DynamicCharacterMover.cpp`, after the dynamic mover in Box3D's samples, which follows Tom Waterson's GDC talk on physics-driven characters. The capsule is a dynamic body whose rotation is locked (`b3MotionLocks`), so whatever hits it, it stays upright; the entity faces whichever way gameplay turns its Transform, and only its position is simulated. Two joints steer it:

- **The mover joint** joins the body to an anchor and drives its horizontal velocity towards a target, with no more than a given force (`MaxGroundForce`, or `MaxAirForce` in the air). The force limit is what makes the character physical: a heavy ball rolling into it needs more force to stop than the joint has, and knocks it aside; a crate it can push, it pushes, and is slowed by. The anchor is a static body of the character's own, or, when the character stands on a kinematic body, that body, so the target velocity is relative to it and the character rides moving platforms with no code of its own.
- **The pogo joint** holds the capsule above the ground, between the ray's origin on the capsule and where it hit, as the kinematic mover's spring does. It is a velocity constraint whose target speed comes from a spring, rather than a spring force: the body is held up rigidly against gravity, so it does not sink into the ground as a spring holding up a weight would (the problem described under "Why no gravity on the ground?"), and eases towards its rest height. It is attached to the body under the ray, so a character on a seesaw pushes its end down with its weight. Its force is limited to many times the character's weight, pushing up and pulling down; while jumping it may cushion a landing but not pull the character down.

Each fixed step, before Box3D's:

1. **The pogo ray**, reaching `StepHeight` past the rest height while grounded, as before. If it finds no walkable ground, the skirt is cast, as for a kinematic character; here the ring faces the way the body is moving.
2. **Ground state:** on the ground if the ray hit something and the character is not jumping; walkable if that ground is not too steep. On steep ground the joint's force fades out over 0.2 s, so the character slides off rather than walking up it.
3. **The anchor**, recreating the mover joint if it changed.
4. **The target velocity**, by Quake's movement model (`PM_Friction` and `PM_Accelerate`): start from the body's velocity relative to the anchor; on the ground, take some away by `Friction`; then add speed towards the direction asked for, at `Acceleration` (scaled by `AirControl` in the air), until the speed that way is what was asked for. Speed the character was not asked for (from being knocked aside, or running off a ledge) is not cancelled outright: friction wears it away on the ground, and in the air it is kept. Quake scales acceleration by the speed asked for; here it is at least 3 m/s, so that, with `Acceleration` at least `Friction`, a slow walk reaches its speed rather than settling where friction and acceleration balance below it.
5. **Step up**, if the next riser is in the way (below).
6. **The pogo joint**, recreated when the ground body changes (carrying the old joint's spring state over, so stepping from one body onto another does not jolt it), otherwise moved to the new hit.

**Stepping up.** The pogo lags behind on stairs as the kinematic mover's spring does (see "Stepping up" there), and here the riser's contact stops the body dead, which costs more: Quake's acceleration then needs several frames to bring it back up to speed. So before each step the capsule is swept along the move the body is about to make (its target velocity over the step), ignoring the character's own body. If something is in the way, it is swept again from as far up as the capsule is below its rest height; if that gets further, it is lowered from the end of that move onto what it climbs, and the body is lifted to that height, plus a centimetre's clearance so the edge's contact takes none of its speed. The body is teleported (`b3Body_SetTransform`), which keeps its velocity. The end of the move is the height it needs most, since the closer the capsule's centre comes to a step's edge, the higher the curve of its lower hemisphere must be to clear it; and as with the kinematic mover, the lift is never more than the pogo's lag, so the pogo eases the character up the rest of the way, and a step taller than `StepHeight` still blocks.

**Fixed steps.** Unlike the kinematic mover, which moves once a frame, this runs at every fixed step, because it steers a body the simulation moves: the ground under it, and so the pogo and friction, changes between steps. The velocity asked for is worked out once a frame, from the frame's move, and used for each of that frame's steps. The character's position is written to its Transform interpolated between steps, like any dynamic body's, and the next frame's move is measured from there.

**How fast it really went** (`GroundVelocity`) is the body's velocity less that of the ground under it, where the pogo stands, written after each update with the other runtime fields. A character carried by a platform has none; one straining against something heavy has however little it manages.

**Jumping** works the same from gameplay's side: set `VerticalSpeed`. Physics writes the body's vertical speed to the controller after each update, and notices when gameplay has set something else; it then sets the body's vertical velocity to it, plus that of the ground under the character (jumping off a rising lift goes higher), and *launches* the character, stopping the pogo from pulling it back down. `PhysicsWorld::ApplyImpulse` and `SetLinearVelocity` launch a dynamic character too when they push it upwards, so an explosion can throw it into the air.

**What it is not good at.** The character goes only roughly where it is asked: it takes a moment to reach a speed (about `1 / Acceleration` seconds), and it is slowed by what it pushes. Root motion is therefore followed closely but not exactly, and a character's feet may slide a little against an animation that changes speed sharply. Every character is also a body the solver must handle, with two joints, recreated as the ground under it changes.

## Collision layers

Every `Collider` and `CharacterController` is on a collision layer, and the project says which pairs of layers collide (`Physics/CollisionLayers.h`). A new project has six: Default, Static, Player, Character, Trigger and Debris. Everything collides with everything, except that Debris does not block Player or Character (rubble should not trip a character up), and Trigger notices only Default, Player and Character, the things that move of their own accord. A project renames them, adds more (up to 32) and edits the matrix in the editor's **Collision Layers** panel.

**Layers are project settings.** They live in `Project.json` beside the input actions (`ProjectSettings::collisionLayers`), for the same reason: every scene of a game shares them, so a layer means the same thing in each. Components save a layer's index rather than its name, so renaming a layer keeps every collider on it, and only the last layer can be removed, since removing one in the middle would renumber those after it. A collider left on a layer the project no longer has acts as if on Default rather than colliding with nothing. In the file, each layer lists the layers it collides with by name, so it can be read and edited by hand; a pair listed by either layer collides.

**The matrix is symmetric.** Box3D lets two shapes collide only if each accepts the other, so "Player collides with Debris" without "Debris collides with Player" would do nothing. `CollisionLayers::SetCollides` sets both, and the panel shows the matrix as a triangle.

**How layers become Box3D's filter bits.** Box3D gives each shape a 64-bit `categoryBits` (what it is) and `maskBits` (what it accepts), and two shapes collide when `(a.mask & b.category) && (a.category & b.mask)`. Queries and sensors use the same test. The physics world lays the bits out as one per layer in bits 0 to 31, plus bit 63 for every sensor (`Physics/CollisionFilters.h`):

| | category | mask |
|---|---|---|
| Solid shape on layer L | bit L | layers L collides with, and the sensor bit |
| Sensor on layer S | the sensor bit | layers S collides with |
| Query with a layer mask | every bit but the sensor bit | the layer mask |
| A character's own queries, on layer C | bit C | layers C collides with |
| A character's sensor visitor, on layer C | bit C | the sensor bit |

Working through the test: solid shapes collide when their layers do; a sensor notices a solid shape when their layers do (the solid shape accepts every sensor, and the sensor checks the layer); a sensor never notices another sensor (neither accepts the sensor bit); and a query never hits a sensor, because a layer mask has no bit 63. That last one matters: Box3D's queries do not skip sensors of their own accord, so without it a ray would stop at a trigger volume, and a kinematic character, which is moved by queries, would walk into one as if it were a wall. One shared sensor bit, rather than a second bit per layer, is what leaves room for 32 layers in 64 bits. A query's category has every layer bit set, so it is accepted by every solid shape whatever that shape's layer collides with: a ray for Debris finds debris, though debris collides with nothing on the ray's side. A character's sensor visitor (see "Sensors at floor level") accepts only the sensor bit, so it collides with no solid shape, sensors notice it by its layer, and no query hits it, since no query's category has the sensor bit.

**Characters follow their layer too.** A kinematic character's collide, plane and cast queries, and both movers' ground rays, use a filter made as if the query were a solid shape on the character's layer, so a character on Player walks through Debris and finds no ground on it. A dynamic character's capsule is a solid shape on its layer like any other.

**Changing layers while the game runs.** The world compares each body's filter with the one it was built with, and rebuilds the bodies whose filters changed, the same way as for any other change of settings. So does a changed `Layer` field. (Box3D can change a shape's filter in place, but rebuilding handles every change one way.)

## Sensors and events

A `Collider` with `IsSensor` is a trigger volume: a Box3D sensor shape, which nothing collides with, queries pass through, and which reports what enters and leaves it instead. Gameplay reacts to that, and to bodies touching and hitting each other, through `PhysicsWorld::GetEvents` (`Physics/PhysicsEvents.h`):

- `SensorEvent`: the sensor and visitor entities, and whether it began or ended overlapping.
- `ContactEvent`: two entities that began or ended touching.
- `HitEvent`: two entities that hit faster than `PhysicsWorld::HitSpeedThreshold` (1 m/s), with the point, the normal and the approach speed, for impact sounds and damage.
- `JointBreakEvent`: a joint that broke, with its entity, the body it was tied to and its kind (see "Joints").

**A per-frame list, read when gameplay wants it.** Each `Update` clears the lists and fills them with what happened in it, in order. They are kept until the next `Update`, so a system reading them in `LateUpdate` sees this frame's events, right after the physics step that produced them, and one reading them in `Update` sees last frame's; either way each event is seen once. The alternative, callbacks into gameplay as Box3D reports each event, was not chosen: gameplay reacting to an event often destroys an entity (a collected pickup) or moves one (a respawn), and doing that while the physics world is in the middle of reporting is how use-after-free bugs are made. A list is also the easiest thing to hand to C# scripts later: the events are plain structs with entity handles and no physics types.

**Several steps in a frame.** Box3D buffers events in the world and keeps them only until its next step, so the world reads them after every fixed step and appends them to the frame's lists. A frame that takes three steps reports all three steps' events; a frame that takes none reports none from the simulation. Box3D gives begins and ends in separate arrays; ends are read first, because within one step an end can only have come before a begin (a body rebuilt before the step ends its old shape's contacts and begins its new one's).

**Destroyed entities.** Box3D reports an end when a shape is destroyed, but only after the next step, by which time the shape is gone and its user data, which is how a query's hit becomes an entity, can no longer be read. So the world keeps its own map from shape ids to entities. A Box3D shape id carries a generation, which goes up when a slot is reused, so an old id never finds a new shape. A destroyed body's shapes stay in the map until the step after their destruction has been read, and then go. An entity destroyed in gameplay therefore ends its contacts and overlaps in the next frame that steps, in events naming its old handle. Entity handles are versioned too, so that handle never comes to mean another entity, and gameplay checks `Scene::IsValid` before touching either entity of an event, which it must do anyway: one system may destroy an entity a later event in the same list names.

**Who visits sensors.** Box3D only checks a shape against sensors if the shape has sensor events enabled. The world enables them on sensors (a sensor with them off looks for nothing) and on every dynamic and kinematic shape, except a dynamic character's capsule, whose sensor visitor stands in for it (below), but not on static ones: static scenery does not move, so it cannot enter or leave a sensor, and a trigger resting on the floor would otherwise report the floor. Contact and hit events are enabled on every solid shape; Box3D only reports contacts involving a body that moves, so this costs nothing for scenery against scenery, and collecting the events is cheap next to solving the contacts.

**What is inside a sensor.** `GetSensorOverlaps(sensor, visitors)` lists the entities inside a sensor now, as of the last step: what it has reported entering and not yet leaving. It reads Box3D's own record of each sensor shape's visitors (`b3Shape_GetSensorData`), skipping shapes destroyed since, and adds the kinematic characters whose own list of sensors, kept by the world as it moves them, names this one. Gameplay that only needs to know at a moment, such as whether anyone is on a pressure plate when a button is pressed, asks this rather than keeping a list of its own from the events.

**Sensors at floor level.** A character's capsule does not reach its feet: its bottom is held its step height above the ground by the ground spring (see "Characters"). Were sensors to see that capsule, a pressure plate or a kill plane made as a thin sensor lying on the floor would never be entered by a character walking over it. So sensors see a character as a second capsule, of the same radius and top, whose bottom reaches its feet (`MakeCharacterSensorCapsule`):

- A dynamic character's body carries it as an extra shape, the *sensor visitor*, with no mass, contact or hit events, and a filter that accepts only sensors (see the table above). It collides with nothing, so the character moves and stands exactly as before, and queries pass through it. The capsule itself has sensor events turned off, so that each sensor sees one shape per character: with both, a character walking into a tall trigger would enter it twice.
- A kinematic character has no shape; the overlap query that finds the sensors it is in (see "Kinematic characters" below) uses the same capsule.

The other ways considered were a short shape covering only the gap under the capsule, which would make a character in a tall trigger two visitors again, and treating whatever the ground ray stands on specially, which would find a sensor only where the ray hits, and only once rays could hit sensors, which they deliberately cannot. The visitor's bottom is rounded like the capsule's, so a 2 cm plate notices a character once its centre is within about 11 cm of the plate (the width of the capsule's cap 2 cm above its bottom, `√(2 · 0.3 · 0.02)` for the default radius); a box would cover the feet more squarely, but a capsule matches what the character collides with everywhere else.

**Kinematic characters.** A kinematic character has no body, so Box3D knows nothing of what it touches or which sensors it is inside. The world works both out once a frame, after the character moves: what it touches are the shapes of the collision planes from its last collide, and the sensors it is inside come from an overlap query of the capsule sensors see it as (above), whose filter finds only sensors that accept the character's layer. It reports the difference from the last frame as begins and ends, and ends everything when the character is destroyed or stops being kinematic. Keyed by entity rather than shape, these events are not disturbed by a sensor being rebuilt. Dynamic characters are bodies, and Box3D reports their events like any other's.

**Known rough edges.** A body rebuilt because its settings changed ends and begins its contacts again in the same frame. A torus, being several capsules, could begin the same contact twice if two of its capsules touch the same thing at once. Neither matters to the triggers below, and both could be filtered if a game needs it.

**Teleporting.** Respawning a character by setting its Transform would sweep it there, colliding with everything in between, since a moved Transform is how characters are asked to walk. `PhysicsWorld::Teleport` puts an entity's body or character at a position at once, at rest, and sets its Transform to match. A dynamic body is woken as it is moved: Box3D moves a sleeping body without waking it, so a ball that had come to rest and was teleported into the air, to drop it on the player, would otherwise hang there until something touched it.

**The engine's triggers.** `Pickup` and `KillZone` (`Gameplay/Triggers.h`) are trigger volumes that need no code, and the worked example of reading events: a pickup is collected and destroyed when a player character enters it, and a kill zone respawns a character that enters it at another entity, or destroys anything else (see [Gameplay.md](Gameplay.md#trigger-volumes)).

## Joints

A joint ties two bodies together, taking away some of the ways one can move relative to the other. Each kind is its own component, on the entity whose body it moves, naming the entity it is tied to in `ConnectedBody` (none ties it to the world):

| Component | Box3D joint | Leaves free | Limits, springs and motors |
|---|---|---|---|
| `HingeJoint` | revolute | turning about one axis | angle limits; a spring towards a target angle; a motor |
| `SliderJoint` | prismatic | sliding along one axis | translation limits; a spring towards a target translation; a motor |
| `BallJoint` | spherical | turning about a point | a cone and a twist limit; a spring towards a target rotation; a motor |
| `FixedJoint` | weld | nothing | optional linear and angular springs, so that it can give |
| `DistanceJoint` | distance | everything but the distance between two points | a rigid rod, a spring, or a rope (min and max lengths); a motor (a winch) |
| `WheelJoint` | wheel | spinning about an axle, and travel along a suspension axis | a suspension spring and limits; a drive motor; steering |

Every joint also has `CollideConnected` (whether its two bodies still collide with each other, off by default, as a hinge's door and frame overlap at the pivot) and `BreakForce` and `BreakTorque`. Box3D's mover, pogo, filter and parallel joints are left out: the first two are the dynamic character's (see "Moving the capsule dynamically"), and the others are niche. Its motor joint, which drives one body's position and rotation relative to another's with limited force, is left for powered ragdolls (see "Not yet"), where it belongs.

### One component per kind, rather than one Joint component

A single `Joint` component with a kind and the union of every kind's settings was the alternative. It would let an entity's joint change kind without being removed and added, and would make "every joint on this entity" one lookup. But most of its fields would mean nothing for most kinds (a cone angle on a slider), the inspector would have to hide them, and its serialised form would carry them all. One component per kind gives each a struct whose every field means something, documented where it is declared, and reflected and saved like any other component, with no special cases in the editor or the scene format.

What it costs is that an entity has at most one joint of each kind, as it has at most one of any component. A body that needs two hinges, say, puts the second on a child entity with a `Collider` and `RigidBody` of its own, or on the other body (a joint can as well sit on either of the two it joins, as long as it is on one that moves). A chain is one joint per link, each connected to the link above. A ragdoll has the same shape, one joint per bone connected to its parent bone, but is not built from these components: its bones are not entities (see [Ragdolls](#ragdolls)).

### Frames

A joint is placed by its frame: a pivot (`Anchor`), and an `Axis` the joint turns about or slides along. Both are in the owning entity's local space, as a `Collider`'s centre is, so they move, turn and scale with it; a wheel has a second axis, its suspension's, and a distance joint a second point, `ConnectedAnchor`, on the other body. `GetJointFrame` turns them into a frame with Z along the axis and X across it (the axis's reference, where a hinge's angle is measured from), and the editor and the physics world both use it, so what is drawn is what is built. Box3D's slider slides along its frame's X rather than Z, so `Box3DJoints.cpp` turns a slider's frame a quarter turn on the way in, and back on the way out.

Only the owning entity's frame is authored. When the joint is built, the physics world works out the same place in the world on the connected body, from where the two bodies are:

```
world = poseB * frameB,   frameA = inverse(poseA) * world
```

So the angles, translations and limits are measured from the pose the bodies were in when the joint was built: the pose the scene was saved in. A door saved closed has an angle of zero closed, whichever way the level designer turned it. The alternative, a frame authored on each body, gives control that is rarely wanted, and means two frames to keep in agreement whenever either body is moved in the editor; Unity and Godot both work one frame out from the other in the same way. Local frames, rather than world ones, keep the joint with its body when the body is moved, duplicated, or saved in a prefab, and are the natural frame for a joint built from a skeleton's bone later.

The frames are kept once they have been worked out. Box3D destroys a body's joints with it, so a joint whose body is rebuilt (a collider edited while the game runs) is built again from its kept frames, holding the bodies as they were first tied rather than as they have drifted to: a door resting against its limit stays there, rather than the limit moving to where the door now is. A change to the frame itself (an anchor, an axis, the connected body, `CollideConnected`, or either entity's scale) builds the joint anew, with new frames from where the bodies are now.

### Keeping joints in step

Joints are kept in step with their components like bodies are, after them, so that each finds the bodies it joins (`PhysicsWorld::Impl::SyncJoints`):

- **Built when both bodies exist.** A joint waits until its entity and its connected entity have bodies, and is built in the first `Update` that they do. Waiting is not an error: entities are added, and given colliders, in any order. A joint between two static bodies (which Box3D does not allow, and which would hold nothing) or connecting an entity to itself is not built, and says why in the log, once.
- **Changed in place.** A joint's settings fall into its frame, above, and its drive: limits, springs, motors and break thresholds. Box3D changes each of the latter on a joint as it is, and gameplay changes some every frame (a motor's speed, a spring's target), so a change of drive is made to the joint in place and wakes its bodies, so that a sleeping door answers its motor being switched on. Rebuilding instead would throw away the impulses the solver remembers from step to step, and jolt. `Box3DJoints.h` keeps all of Box3D's per-kind joint functions in one place: creating, comparing and applying drives, and reading state.
- **Destroyed with its component or either body.** Removing the component, or destroying either entity (or removing its collider), destroys the joint. Entity handles are versioned, so a joint is never mistaken for one on a new entity in a reused slot.

Joints to the world are joined to a static body with no shapes at the origin, which the world makes for them: Box3D joints always join two bodies.

### Driving and reading joints

Gameplay drives a joint through its component, as it drives the rest of the scene: setting `MotorSpeed`, `TargetAngle` or `TargetRotation` takes effect in the next step. The physics world writes each joint's state back into runtime fields of its component after every `Update`: a hinge's `CurrentAngle`, a slider's `CurrentTranslation`, a ball joint's `CurrentConeAngle` and `CurrentTwistAngle`, a distance joint's `CurrentLength`, a wheel's `CurrentSteeringAngle` and `CurrentSpinSpeed`. This is how a `CharacterController`'s `IsGrounded` and `GroundVelocity` work too: gameplay reads the scene, not the physics world, and the inspector shows the readings while the scene plays. They are not saved.

Springs are given as a frequency (oscillations per second) and a damping ratio, as Box3D takes them, rather than a stiffness in newtons per metre: the same frequency behaves the same on a light body as a heavy one, which makes settings reusable. A motor with a speed of zero is friction: it resists turning up to its maximum torque, which is how Box3D's ragdoll sample stops limbs flopping.

### Breaking

Box3D compares each awake joint's constraint force and torque with its thresholds as it solves, and reports, after the step, the joints that reached them. A `BreakForce` or `BreakTorque` of zero, or infinity, means never: they are passed to Box3D as `FLT_MAX`, since Box3D's zero means "report every joint, every step". The world reads the reports after every fixed step, destroys each joint reported, sets its component's `IsBroken`, and adds a `JointBreakEvent` to the frame's events. Box3D keeps reporting a joint while its force stays over the threshold, but it is destroyed at the first, so a break is reported once.

A broken joint keeps its component, with `IsBroken` set, rather than losing it. The component is the designer's setup, and removing it in the middle of play would throw that away: the editor would show no trace of the joint that broke, and nothing could mend it. With the flag, the inspector shows what broke, the debug view draws it in red, gameplay can mend it by clearing `IsBroken` (the joint is rebuilt from its kept frames, pulling the bodies back together), and stopping play restores the scene as it was anyway. A game that wants broken joints gone removes the component in reaction to the event. `IsBroken` is runtime state, so it is not saved: a scene saved during play with a broken joint loads whole.

### Trying joints out

A scene that exercises each kind of joint: a door on a `HingeJoint` with limits and a spring that swings it shut, which the character pushes open; a chain of `BallJoint` links hanging from a beam, with a weight on the end, to walk into; and a shelf on a breakable `FixedJoint`, strong enough to hold itself up and too weak to take the character walking into it.

## Ragdolls

A ragdoll is a character's body as a chain of rigid bodies joined at its joints, so that physics can take the pose over from animation: a character knocked down falls, tumbles and comes to rest, keeping the momentum its limbs had, and animation can take it back. This section covers the physics side: what a ragdoll is made of, how the physics world builds and drives it, and what makes it move like a body rather than a puppet. The `RagdollSystem` that connects it to skeletons and animation, switching and blending, is in [Animation.md](Animation.md#ragdolls); the editor's ragdoll tools are in [Editor.md](Editor.md#assets); scripts' access is in [Scripting.md](Scripting.md#bodies-characters-and-joints).

### Bodies inside the physics world, not entities

A skeleton's joints are not entities (see [Animation.md](Animation.md#in-the-scene)): the pose is an array in `SkeletonPose`, read directly by the renderer. Ragdolls keep it that way. A `Ragdoll` component on the character names a ragdoll asset, and the physics world builds one Box3D body per ragdoll bone, and one joint per bone to its parent bone, as runtime state, as it builds bodies from `Collider`s. The results are written back into the pose.

The alternative, spawning an entity per bone with a `Collider`, `RigidBody` and `BallJoint`, would have reused the existing components and their editor UI. But it reverses the joints-not-entities decision for exactly the case it was made for: every bone would go through the transform hierarchy each frame, the pose would make a round trip through the ECS, and a character's bones would crowd the hierarchy panel. It would also put the ragdoll's setup in every scene that uses the character, rather than once per skeleton.

### The ragdoll asset

Which joints get bodies, their shapes and their limits belong to a skeleton, not to one character in one scene. So a ragdoll is a source file, `.pkragdoll`, compiled into a `RagdollAsset` (`Asset/RagdollFile.h`, following the bone mask's pattern): JSON, naming the skeleton it was made against and its joints by name. The data itself is `RagdollDefinition` (`Physics/RagdollDefinition.h`), plain data named by joint names, so physics needs no skeleton. `CheckRagdollDefinition` checks everything that needs no skeleton, and both the file reader and the compiled asset's reader run it.

```
{
   "format": "Pikzel Ragdoll",
   "version": 1,
   "skeleton": "4afe1bf5c2eb7197105fa9bc35a1294a",
   "jointFriction": 5.0, "relaxedHertz": 0.5, "relaxedDampingRatio": 1.0, "limitFriction": 20.0, "softLimitAngle": 0.25,
   "bones": [
      { "name": "pelvis", "shape": "capsule", "center": [...], "axis": [1, 0, 0], "radius": 0.126, "halfLength": 0.034, "density": 1000 },
      { "name": "thigh_l", "parent": "pelvis", "shape": "capsule", ...,
        "constraint": { "kind": "ball", "axis": [...], "coneAxis": [...], "coneAngle": 1.05, "lowerTwist": -0.17, "upperTwist": 0.17 } },
      { "name": "calf_l", "parent": "thigh_l", "shape": "capsule", ...,
        "constraint": { "kind": "hinge", "axis": [...], "lowerAngle": -0.07, "upperAngle": 2.37 },
        "relaxedRotation": [0.389, 0.0, 0.0, 0.921] }
   ]
}
```

- **A dozen bones.** Only some joints get bodies, around twelve for a humanoid (pelvis, two spine, neck, upper and lower arms and legs), as in Box3D's own ragdoll sample. Joints in between, such as a spine joint between two bones, ride with the bone below them, and fingers, toes and twist joints keep the local transform they had when the ragdoll took over. A bone's parent is the nearest ancestor joint with a body, not necessarily its skeleton parent.
- **Parents first, one root.** Bones are listed parents first, and the first is the single root, which has no constraint; every other bone has one. That makes "parent not declared" and "cyclic" one check, and lets the physics world build bodies in order.
- **Shapes** are capsules, spheres and boxes (a box has `halfExtents` and a `rotation`), each writing only its own fields. Shapes and joint frames are in the joint's own frame (its position and rotation, not its scale, so sizes stay in metres), so they move with the joint whatever the pose.
- **Joints** are ball joints (Box3D's spherical joint: a swing cone and a twist range) and hinges (its revolute joint). Swing and twist are also how IK limits joints, so IK takes its limits from this same data: an `Animator`'s Joint Limits names a ragdoll asset, and CCD and DLS nodes keep within its limits (see [IK.md](IK.md#joint-limits)). A cone is limited to [0, π/2], as Box3D's spherical joint asserts; twist and hinge angles are within ±0.99π. Limits are measured from the skeleton's bind pose: the joint frame is `axis` in the bone's frame, and the parent's side is that frame carried into the parent bone in the bind pose.
- **A cone can be aimed off the bone** (`coneAxis`, optional): the cone's centre, in the bone's frame at the bind pose, fixed to the parent. Box3D's cone stops at 90°, and a shoulder swings further than that from the arm hanging down, so its cone is aimed out, forwards and a little down, between the arm's extremes, and the 90° covers the range around it. The bind pose must lie inside the cone (checked).
- **Checking against the skeleton is left to the `RagdollSystem`.** The skeleton is another source's compiled asset, which may not exist yet when the ragdoll compiles (sources compile in parallel), and a changed model would not recompile the ragdoll, so a check at compile time could go stale. `BindRagdoll` checks the names when the ragdoll is used (see [Animation.md](Animation.md#ragdolls)).

The relaxed pose and soft limit fields came after the first files, still in version 1; their defaults turn both off, so a file without them means what it did.

### Fitted, then adjusted

Writing a ragdoll by hand is tedious, so `FitRagdoll` (`Asset/RagdollFitting.h`) makes one from a skeleton and its skinned meshes, and the designer adjusts it in the editor. It lives in Asset because it needs skeletons (Animation), meshes and `RagdollDefinition` (Physics), which Asset already depends on, while Physics must not know skeletons or meshes. It:

1. **Chooses the joints** by their normalised names (`NormalizeJointName` from retargeting, which already makes different rigs' names agree): the hips, a lower and upper spine, the neck (the head's body sits on the neck joint and carries the head, as in Box3D's sample, so the head turns about the base of the neck), and the upper and lower limbs. The character's up, left and forward are worked out from the skeleton (hips to neck, right limb to left), so it works whichever way the model faces, in a T or an A pose.
2. **Fits a capsule to each** from the skinned vertices its joint, and the joints riding with it, move most. Limbs and the neck run along their bones; torso capsules lie across the body, left to right, as in Box3D's sample, since a torso is wider than it is deep. The radius takes in 90% of the vertices, and the ends leave out the furthest 2% at each end. Vertices far from the bone (more than 0.25 m, or three quarters of its length) are left out, so a cloak or a slung weapon skinned to the chest does not make a capsule enormous; clothing close to the body still widens it, which is why the editor lets the designer choose which meshes to fit to.
3. **Gives each joint limits by its role**: hinges for knees and elbows, ball joints for the rest. Hinge limits are anatomical, from straight to 140° for a knee and 145° for an elbow, measured from however bent the limb is in the bind pose, with the axle signed so that a positive angle bends the limb the natural way. (Box3D's sample measures its hinge limits from an already bent reference, so they do not carry over.) Ball joint angles come from the sample: spine 35° cone and ±17.5° twist, neck 30° and ±17.5°, shoulder twist ±20°, hip twist ±10°. Shoulders get an 85° cone aimed out, forwards and down; hips a 60° cone aimed 45° down and forwards.
4. **Gives each joint a relaxed rotation**: knees bent about 50° and elbows about 30°, ball joints their bind pose until a designer sets better, and turns the relaxed spring and soft limits on (0.5 Hz, a damping ratio of 1, friction rising from 5 to 20 N·m over the last 0.25 rad before a limit).

### Weight and tension

A plain ragdoll, hard limits and nothing else, looks weightless: within its limits a joint swings at any speed, stops dead or bounces off the limit, and stays wherever it ends up, so it settles with its arms over its head, a pose no unconscious body holds. Three small additions make it read as a body, following Lincoln Margison's video "Improving ragdolls forever" (2026).

**A relaxed pose.** Each joint is pulled gently towards a relaxed rotation, standing in for muscles at rest. The reference is the neutral body posture NASA measured in microgravity, where nothing holds the body up: knees and hips bent, shoulders rolled forwards, arms forwards with elbows bent, feet relaxed. Box3D gives this for free: its spherical and revolute joints have a spring with a target (`b3SphericalJoint_SetTargetRotation`, and a revolute joint's target angle), so each bone gets its relaxed rotation as the target and the ragdoll a weak spring (`relaxedHertz`, well under 1 Hz, heavily damped). Under gravity it barely shows while falling, but changes how the body lands and the pose it comes to rest in. It is also the mechanism powered ragdolls use, with the animated pose as the target instead (see [Powered ragdolls](#powered-ragdolls)).

`relaxedRotation` is a change from the bind pose: a unit quaternion in the bone's frame, applied after the bind pose's rotation of the bone relative to its parent, so identity is the bind pose. Fitted relaxed rotations are rough, since rest poses and joint axes differ from rig to rig, so the editor sets them from a pose instead (**Set Relaxed Pose**: from a clip at a time, or the character as it stands).

**Soft limits.** A joint slows as it nears a limit, as ligaments and tendons stretch, rather than hitting it at full speed. Box3D's limits are hard, and its per-joint softness (`constraintHertz`) also softens the joint's hold on its anchor, letting limbs pull apart, so it is not the tool. Instead, before each frame's step, the `RagdollSystem` reads each joint's angles (`GetRagdollJointAngles`: cone and twist for a ball joint, the angle for a hinge) and raises its friction, the maximum torque of a motor held at zero speed, in a straight line from `jointFriction`, `softLimitAngle` from the nearest of its limits, to `limitFriction` at it. A few lines per joint per frame, done in plain sight, and it keeps Box3D's limits as they are for what gets past them. The angles are the last step's, a frame behind the steps they are used in, which is too little to see.

**Spin on impact.** When gameplay knocks a ragdoll over, a push to the body alone moves it as one piece. Adding a turn to the shoulders and hips (arms thrown back, legs swung forwards because the feet were planted), with a little variety so that the limbs do not move alike, makes the flight look natural. The physics API takes an angular impulse per bone; which bones and how much is gameplay's, with a helper for the common case of a blast from a point (below).

Two ragdolls standing side by side show the difference: one with hard limits only (`relaxedHertz`, `limitFriction` and `softLimitAngle` at 0, but the same `jointFriction`), and one with soft limits and the fitted relaxed pose.

### The physics API

`PhysicsWorld` has a small ragdoll API that knows only bodies, shapes and joints placed in the world. It needs no skeletons and no asset manager; the `RagdollSystem` does that part.

- **`CreateRagdoll(entity, definition, placements, settings)`** builds a body for each bone and a joint to its parent bone. Each `RagdollBonePlacement` gives the bone's world pose (its joint's position and rotation, without scale), its **bind rotation relative to its parent bone**, which the joint frames need and only the skeleton knows, and optional starting velocities. `RagdollSettings` gives the collision layer, a uniform `scale` for the shapes (a character scaled from its skeleton's units; densities are kept), and whether it starts kinematic. Physics resolves parent names itself, checks the definition again, and throws if the placements do not match the bones. The bodies are built in bone order at once (creating the Box3D world if no `Update` has yet), so queries see them immediately. `DestroyRagdoll` removes them; a ragdoll whose entity is destroyed goes at the next `Update`.
- **Joint frames.** On the bone, Z along `axis` at the joint (the bone's origin); on the parent, `bindRotation * coneTurn * axisRotation`, where `coneTurn` is the shortest rotation from `axis` to `coneAxis`. The anchor on the parent is where the bone's joint is as built, not in the bind pose, so a ragdoll built in a pose whose bone lengths differ from the bind pose's (a stretched or scaled joint) does not jump. In the bind pose a ball joint reads zero twist and a swing equal to the angle from `axis` to `coneAxis`; a hinge reads zero.
- **Kinematic or dynamic.** `SetRagdollKinematic` switches all of a ragdoll's bodies, and `SetRagdollBoneKinematic` one of them, for a powered ragdoll. Kinematic bodies follow targets given for all bones at once (`SetRagdollTargets`, which only the kinematic bones take), kept until changed, with `b3Body_SetTargetTransform` over the frame's steps, so they move at the limbs' speed and switching to dynamic carries that speed on; while paused they are teleported to their targets. Making a ragdoll, or a bone, kinematic sets its targets to where it is.
- **Reading back.** `GetRagdollBonePose` interpolates between the last two steps, kinematic bones as well as dynamic ones, as dynamic bodies are drawn; `GetRagdollLinearVelocity` and `GetRagdollAngularVelocity` read a bone's velocity, and `SetRagdollVelocity` sets a dynamic bone's.
- **Pushing.** `ApplyRagdollImpulse` (through the centre of mass or a point) and `ApplyRagdollAngularImpulse`, per bone.
- **Driving the joints.** `GetRagdollJointAngles` returns a `RagdollJointAngles`. `SetRagdollJointTarget(entity, bone, rotation)` takes a change from the bind pose in the bone's frame, exactly what `relaxedRotation` holds, and turns it into Box3D's target of frame B relative to frame A (`inverse(coneTurn * axisRotation) * rotation * axisRotation`); a hinge takes the twist of that about its axle. So the `RagdollSystem` passes `relaxedRotation` as it is, and a powered ragdoll passes the animated pose's change from bind. `SetRagdollJointSpring` and `SetRagdollJointFriction` set the spring and the friction. All three do nothing when the value is unchanged, so they can be called every frame without keeping a ragdoll awake; a changed target or spring wakes it, a changed friction does not.
- **Hits name the bone.** Ragdoll bones are `PhysicsBody` records with a bone index, owned by the ragdoll, so queries, contacts and sensor events name the character's entity with no new code, and `PhysicsHit::bone` comes from the same record. A query ignoring the character's entity passes through its ragdoll too.

**Collision within a ragdoll.** A ragdoll's bodies do not collide with each other: each ragdoll gets a negative Box3D group index of its own, which Box3D reads as "never collide within the group". Adjacent bones overlap at their joints anyway, and the limits keep limbs out of the body well enough. Box3D's sample enables some self-collision, filtering a few pairs; that is left until a ragdoll is seen passing through itself.

**The character's own capsule.** Group indices keep bones from each other, not from the character's `CharacterController`, which would otherwise push against its own kinematic limbs. That is solved with collision layers: `Ragdoll::Layer` defaults to Debris, which the default layers already keep from Player and Character, and the `RagdollSystem` warns, once, about a ragdoll whose layer collides with its own controller's. Sharing the group index with the character would cover a dynamic character's body, but not a kinematic one, whose mover is queries rather than a shape, and a custom pair filter would cost a callback for every pair Box3D considers. The price is that limp bodies pass through other characters' capsules too, which many games want anyway. A suspended controller (`SetCharacterSuspended`, used while a ragdoll simulates the character) is treated as having none: its capsule or body leaves the world and is rebuilt where its Transform is when put back.

### Blasts

A blast (`RagdollSystem::ApplyBlast`, with a `RagdollBlast` of centre, radius, speed, spin, lift, layers and whether it switches ragdolls on) throws everything around a point, the case "spin on impact" was written for. It belongs to the `RagdollSystem` rather than `PhysicsWorld`, as it needs each ragdoll's asset and pending impulses, but it is physics, so it is described here.

- **Its strength is a change of speed, not an impulse.** Each bone's impulse is its mass (from its shape's volume and density, as Box3D works it out) times the speed, falling linearly to nothing at the radius, so a hand and a torso fly alike, as they would in a shock wave. `lift` adds upwards to the outward direction, so a blast on the ground throws things up.
- **Spin.** Each bone is also turned about the horizontal axis that tips it away from the centre, by an angular impulse from a rough radius of gyration (Box3D does not expose a body's inertia, and the spin only needs to look right), varied from bone to bone by a hash of the character's id and the bone, not a random number generator, so the same blast gives the same result every run.
- **Other bodies.** Dynamic bodies within the radius (found by `OverlapSphere`) are thrown at once, the same way; a character's own body is left to its ragdoll. A ragdoll is reached if any of its bones (or, before it has bones, its origin) is within the radius, and is switched on unless the blast says not to.

Ragdoll impulses, the blast's and gameplay's, wait for the bodies: the `RagdollSystem` keeps them and applies them in its next step before physics, after the bodies are made dynamic (or first built). Gameplay's usual move, switching a character to its ragdoll and pushing the bone that was shot in the same frame, would otherwise push a kinematic body, which ignores impulses, or no body at all. An impulse to a ragdoll still not simulating by then is dropped, so a push given while animated does not land seconds later when the ragdoll is switched on. A powered ragdoll's simulated bones are dynamic, so impulses reach them, and start its hit reaction (below).

### Powered ragdolls

A limp ragdoll is all or nothing: the character is animated, or it falls. A powered ragdoll sits between the two. Some of its bones are simulated while the character keeps animating, each joint's spring driven towards the animated pose every frame, so the body follows the animation as long as nothing pushes it, gives under a hit and pulls back into the animation afterwards, and falls when a hit is too much. It is switched on with `Ragdoll::IsPowered`; how the `RagdollSystem` blends it with animation is in [Animation.md](Animation.md#powered).

**Springs, motors or torques of our own.** Box3D offers three ways to drive a joint towards a pose, and the joint spring was chosen:

- **The joint spring with a target rotation**, the relaxed pose's mechanism with the animated pose as the target (`SetRagdollJointTarget`, then `SetRagdollJointSpring`). It is a soft constraint inside the solver, so it is stable at any stiffness and step, and costs nothing new. Its weakness is that it has no maximum torque: a spring cannot be told "this strong and no stronger", only how fast it oscillates.
- **The motor joint**, which drives one body's position and rotation towards a target with a maximum force and torque. That limit is what a "muscle strength" wants, but a motor joint is a second joint per bone, beside the ball or hinge that holds the limits, and the two fight over the same bodies.
- **Torques computed each step** (a PD controller of our own). The most control, and the most to get wrong: explicit torques are only stable well below the step's frequency, which is exactly the stiffness a powered arm needs, and they would have to be applied once per sub-step, which the frame cannot do.

**Stiffness for the load a joint carries.** Box3D scales a spring's stiffness by the effective mass of the bodies it joins, which is what lets a frequency mean the same thing on a finger and a thigh. But the mass is the bone's own, not what hangs from it. The lower spine's spring knows nothing of the chest, arms and head it holds up, so the upper body, an inverted pendulum on the kinematic pelvis, is far softer than its frequency says. In testing, a character that merely started walking or turned left its upper body 20 to 40 cm behind the animation, and fell; and once a hit had lowered its strength, the upper body toppled under its own weight. So the `RagdollSystem` raises each joint's frequency by `sqrt(I_load / I_own)` (`FindPoweredLoadFactors`): `I_load` is the moment of inertia of the bone and every bone below it about the joint, each bone a point mass at its centre of mass plus its own rough inertia (the parallel axis theorem), and `I_own` the bone's own about its centre, roughly what Box3D scales by. Stiffness goes with the square of frequency, so the joint's stiffness becomes `I_load × ω²`, and `poweredHertz` is the frequency of everything hanging from the joint swinging about it, whatever the bone. Box3D works out the damping the same way, `2ζ × I_own × ω`, so the damping ratio is scaled by the same factor, giving `2ζ × I_load × ω₀`: without that, the load is damped by only `1 / factor` of the ratio asked for (a fifth or less for a spine or shoulder), and the head and arms bobbed back and forth each time the character stopped walking. The factors are worked out each frame from the animated pose, a dozen bones, as what hangs from a shoulder depends on whether the elbow is bent. Box3D's soft constraints stay stable at the high frequencies that result: they are solved implicitly, so a very stiff spring acts as a rigid joint rather than blowing up. At the default 30 Hz the body keeps up with walking and turning (in testing, no bone strayed more than about 0.2 m while walking and turning, against a `FallDeviation` of 0.35 m); a damping ratio of 1 (`poweredDampingRatio`) stops it oscillating about the target.

**Carried by the animation.** The springs act on each joint's rotation, and the pelvis carries the rest along by the joints, so a character that starts, stops or turns jerks its upper body along behind its pelvis, and the springs then pull it back. A walk that stops in a frame threw a test character's hands 17 cm past the animation. So the animation's own motion is fed forward (`RagdollSystem::CarryWithAnimation`): before each frame's steps, each simulated body's velocity is changed by as much as its bone's animated velocity changed since the last frame (worked out from the last two animated poses, at the body's centre of mass, as for switching on), through `PhysicsWorld::SetRagdollVelocity`. With nothing else acting, the bodies then move exactly as the animation does, and the springs only take out what hits, gravity and the solver add. A hit's velocity is untouched by it, since it is a change the animation did not make. This is the feed-forward half of a classic controller (the springs are the feedback half): it is cheap, needs no inverse dynamics, and cannot destabilise anything, as it only adds the animation's own accelerations.

**No friction.** A limp ragdoll's joints have friction, raised near their limits for soft limits (see [Weight and tension](#weight-and-tension)). A powered joint has none. Friction resists all motion, the animation's as much as a hit's, and a ragdoll may keep a shoulder's twist range narrower than its `softLimitAngle`: in testing, a walk's arm swing ran into up to a hundred newton metres of friction and the arm stuck. The springs' damping does friction's work, and Box3D's hard limits still stop a bone thrown too far.

**Strength.** Each bone has a `poweredStrength`, a share of the ragdoll's `poweredHertz` (a neck that gives more than a spine, say), and the component an overall `Strength` from 0 to 1 that gameplay blends, to tire a character or let it go limp slowly. A bone's spring runs at `poweredHertz × poweredStrength × Strength` (`GetPoweredHertz`). The mapping is linear in frequency, so stiffness goes with its square: half the strength is a quarter as stiff. An earlier mapping kept stiffness linear, which left about 9 Hz at a tenth of the strength, still stiff enough that a hit barely showed; a scale linear in frequency spends most of its range where the body visibly gives.

**Kinematic bone by bone.** Only some bones are simulated, so a ragdoll's bodies are no longer all kinematic or all dynamic: `SetRagdollBoneKinematic(entity, bone, isKinematic)` switches one body, and `SetRagdollKinematic` still switches them all. Kinematic targets (`SetRagdollTargets`) and reading back act on whichever bones are kinematic, so a powered character's legs can follow the animation while its arms are simulated. Its root bone, the pelvis, always follows the animation: there is nothing to balance the body on its feet, so a simulated pelvis would simply fall.

**Which bones: a bone mask.** `Ragdoll::PoweredMask` names a bone mask (`.pkmask`, the same asset animation layers use, see [Animation.md](Animation.md#layers-and-additive-poses)). A bone is simulated if its joint has a weight above 0, or if its parent bone is simulated (`FindPoweredBones`): a bone following the animation under a simulated one would drag it about. With no mask every bone but the root is simulated. Powering the legs is possible, but they then fight the floor, which the animation has not been placed against: the feet press into it or hang above it, and the legs never settle on the pose. An upper-body mask, a spine joint and everything below it, is the common case: a character reels under fire while its legs keep walking.

**Hit reactions.** An impulse to a powered ragdoll, gameplay's or a blast's, drops its strength to `HitStrength` (a share of `Strength`) at once, and it comes back to full over `RecoveryTime`, the share kept as `Ragdoll::Recovery`. So the character gives under the hit, its springs too weak for a moment to hold the pose, then pulls back into the animation. Impulses wait for the bodies as they do for a limp ragdoll (see [Blasts](#blasts)), and a powered ragdoll's simulated bones are dynamic, so they land in the next step before physics.

**Falling.** After each step the system measures how far each simulated body's centre of mass is from where the animation has it, and keeps the largest as `Ragdoll::Deviation`. The centre rather than the joint, because a joint anchored to the kinematic pelvis never moves however far its bone swings. When the deviation passes `FallDeviation` the character loses its balance: `IsSimulated` is switched on and the ragdoll goes limp with the velocities its bones have, which is the limp path, getting up and all. A `FallDeviation` of 0 never falls. The deviation saturates where the joints' limits stop the bones, around 0.35 m for a humanoid's upper body, so a threshold above that never trips.

**Getting up.** A powered ragdoll is powered again only once the limp ragdoll has blended fully out (see [Animation.md](Animation.md#powered)), but a get-up clip moves the pelvis fast and far, and powered bones dragged along behind it can pass `FallDeviation` and fall again, over and over. Gameplay should keep `IsPowered` off until the get-up is over.

### Threading and determinism

A ragdoll is ordinary Box3D bodies and joints, stepped across the job pool with everything else (see [Threading](#threading)), so it is as deterministic as the rest: Box3D orders its work by when things were created, and a ragdoll's bodies and joints are created in bone order, its ragdolls in the order the `RagdollSystem` meets characters, which is the scene's. Nothing in the ragdoll path draws on randomness or thread order: the blast's variety is a hash, soft limits read the angles of the last step, and the system runs on the main thread around the physics step. Tests drop a ragdoll on the ground and compare every bone's placement on pools of 0, 1, 3 and 8 workers (`tests/Physics/RagdollPhysicsTests.cpp`), and run whole characters through `World` the same way (`tests/Scene/RagdollSystemTests.cpp`), limp and powered.

### Trying ragdolls out

Ragdolls are judged by eye, in scenes that put them through what a game would:

- **Limp.** A player character that goes limp on a key, when something heavy hits it hard enough (`OnContactHit`), or when a blast reaches it, and gets up a few seconds later, playing a get-up clip chosen by whether it lies face up or face down (see [Animation.md](Animation.md#ragdolls)); a flight of stairs to fall down; the two ragdolls above, side by side on a ledge, pushed off together; and a blast that throws them, with their limbs spinning.
- **Foot placement.** A character walking with a `FootPlacement` component, which casts rays through the physics world to plant its feet: up stairs, up a 15° ramp, along a 12° cross slope that leaves one foot higher than the other, and over stepping stones of different heights, with the placement eased out while the character is in the air (see [IK.md](IK.md#foot-placement)).
- **Powered.** Characters powered with upper-body masks: shot, with the bone hit pushed at the point it is hit, so it flinches and recovers; shoved from the side while walking, so the upper body reels while the legs keep walking; and caught by a blast that pushes without switching ragdolls on (`isSwitchingOn` false), knocking the nearer characters past their `FallDeviation`, so they fall, get up and are powered again. Logging a character's `Deviation`, `Recovery` and weight after each hit shows how it responds.

## Queries

`PhysicsWorld` answers questions about the world, for gameplay (through `GameplayContext::physics`) and anything else that holds the world:

- `CastRay(origin, direction, maxDistance, ignored, layerMask)`: the first collider a ray hits.
- `CastSphere(origin, radius, direction, maxDistance, ignored, layerMask)`: the first collider a moving sphere touches, a ray with thickness.
- `OverlapSphere(center, radius, layerMask)`: every entity with a collider touching a sphere. An overload fills a vector the caller keeps, clearing it first, so a query made every frame need not allocate.

A hit is a `PhysicsHit`: the entity, the point, the surface normal and the distance. Each Box3D shape's user data points at the record of the body it belongs to, which holds the entity, so turning a hit back into an entity costs nothing. The layer mask (all layers by default; `LayerMask(layer)` makes one for one layer) is Box3D's query filter (see "Collision layers"). Sensors are never hit. The entity to ignore, usually the one asking, is skipped in Box3D's callback rather than by a filter, since filters are about kinds of thing, not one entity.

Queries see the simulation as of its last step, which is where bodies really are, not the interpolated poses they are drawn at.

## The editor

The viewport's **Physics** toggle draws every collider: static grey, kinematic blue, dynamic orange, sensors magenta whatever body they are on, and characters' capsules green (`PikzelEd/PhysicsDebugLines.cpp`). The wireframes are built from the components, sized as the physics world sizes its shapes, rather than taken from the physics world, so they show while the scene is edited, with no physics world, and follow a collider's fields as they are dragged.

While the scene plays, the view also draws each character's ground spring, from `PhysicsWorld::InspectGroundProbe`: the ray down from the capsule's lower hemisphere to where it hit (green if that grounded the character, red if the ground was too steep, grey if it did not ground it, as while jumping), the rest of its reach in grey, and a yellow cross where the ground would be with the spring at its rest length. The gap between the yellow cross and the hit is how far the spring is squashed or stretched: on flat ground at rest they meet, and stepping up onto a ledge shows the hit jump above the cross for a few frames as the spring lifts the capsule. The ray is drawn where it was cast, at the start of the character's last move (for a dynamic character, its last fixed step), so at a run it trails the capsule by a few centimetres. A character standing on its skirt shows the skirt ray that held it up, off to the side of the capsule's centre.

With **Physics** on, each joint is drawn too: a yellow cross at its pivot and a line along its axis, its limits in cyan (a hinge's arc of angles, a slider's range of travel, a ball joint's cone and twist, a distance joint's lengths, a wheel's suspension travel), and a dim line from the pivot to the body it connects to. While the scene plays, the joint is drawn as the simulation has it (`PhysicsWorld::InspectJoint`): the limits stay with the connected body, and the entity's frame turns within them. Otherwise it is drawn from the components, as it would be built. A broken joint is drawn red. The connected body is chosen with the same entity picker as any entity reference, angles are shown in degrees (stored in radians, like every angle in the engine), the readings are shown read only, and clearing `Broken` while the scene plays mends a broken joint.

Ragdolls are drawn with **Physics** on too (`AddRagdollLines`), as compiled; the ragdoll editor draws the one it is editing in its own preview (see [Editor.md](Editor.md)): each bone's shape in its joint's frame, from the skeleton's pose, and each joint's cone, twist or hinge range on the parent's frame, framed exactly as `PhysicsWorld` frames the joint. Drawing from the pose rather than the bodies shows the ragdoll while the scene is edited; while it simulates, the pose follows the bodies, so the drawing does too.

The properties panel shows a `Layer` field as a dropdown of the project's layer names (the field has `FieldHint::CollisionLayer`, so any component's layer field gets the same), and a collider's **Sensor** checkbox. The **Collision Layers** panel (View menu) edits the layer names and the matrix, saving `Project.json` on each change; a scene being played picks the change up at once, as the bodies concerned are rebuilt.

## Threading

`PhysicsWorld`'s functions are called from one thread at a time, but within `Update` Box3D spreads each step across the frame's job pool (see [JobSystem.md](JobSystem.md)), which the world is given when it is made. Box3D does not make threads of its own when it is given a task system: its world definition takes two callbacks, `enqueueTask`, which asks for a function to be run on some thread and returns a handle to it, and `finishTask`, which must not return until the task behind a handle has run. In each step Box3D forks work through the first and joins it through the second, stage by stage: finding contacts, solving constraints, finishing bodies, updating sensors.

The engine's callbacks are short. `enqueueTask` runs Box3D's task as a job in a `JobGroup` of its own, and returns the group; `finishTask` is the group's `Wait`. Groups are made as they are first needed, and used again in every step, as Box3D finishes every task it starts before `b3World_Step` returns, and starts at most 256 in a step.

Box3D is told it has as many workers as the pool can run at once (its workers plus the thread that waits), but at most 8. A step is a sequence of stages, and each waits for its slowest thread before the next starts, so beyond a point more threads add more waiting than work. Measured with the hidden test `"Physics stepping speed with and without workers"` (4,000 toppling boxes, in a release build), a step took 4.5 ms on one thread, 2.4 to 2.5 ms on four and 1.9 to 2.2 ms on eight, and longer again on sixteen or thirty-two, as it did with Box3D's own scheduler, on a CPU with 8 performance cores and 16 efficiency cores. The pool's other workers are left for other work, though not entirely harmlessly: with the editor's pool of 31 workers a step took 2.2 to 3.0 ms, varying from run to run, as whichever workers are free pick up Box3D's tasks, some of them on the slower cores. A frame pool sized to the performance cores alone would avoid that, but needs platform code to tell the cores apart, and would leave animation, which spreads well across every core, with fewer threads. It is left at one worker per hardware thread but one until animation's numbers are in.

Three things make this safe, and are worth knowing before changing it:

- **The wait helps.** `finishTask` blocks, and Box3D waits on its own tasks from inside other tasks. A wait that only slept could leave every thread asleep waiting for tasks still in the queue. `JobGroup::Wait` runs queued jobs while it waits, as Box3D's own scheduler does, so the queue always empties.
- **The step is not run from inside a job.** Box3D's solver tasks spin, waiting for the thread that called `b3World_Step` to move the solver on to its next stage. That is safe only if that thread never picks one of them up while waiting, which a thread waiting inside a job might do. `World::Update` runs on the main thread, outside any job.
- **Task names are copied.** The name Box3D gives a task, which the profiler shows as zone text on its `Physics task` zone, is sometimes a buffer on Box3D's stack, gone before the job runs.

With a pool of no workers, the callbacks are not set and Box3D steps on the calling thread, as it did before the job system.

Box3D is deterministic whatever the number of threads: it orders its work by when bodies, shapes and joints were created, never by which thread did it, so its documentation promises the same simulation on two threads as on eight. `PhysicsWorld` creates them in the scene's order, and a test steps toppling stacks of boxes on pools of 0, 1, 3 and 8 workers and compares every box's placement bit for bit. 
The character movers still run on the calling thread, one after another, before each step: they query the world, which Box3D does not allow during a step. Box3D's queries are not safe during a step in general, which suits the frame: queries happen in gameplay, before the physics step, or after it.

## Not yet

- **Collider cooking:** convex hulls and triangle meshes built from models by the asset pipeline, with no GPU needed.
- **More from powered ragdolls.** Balance: a simulated pelvis kept over the feet, by a motor joint or a controller of our own, so a character can stagger a step rather than only reel above the hips or fall; a maximum torque per joint, which the joint spring lacks, so that a strong push overpowers a weak muscle (Box3D's motor joint has one); handing body parts to physics one at a time as a character falls (upper body first, legs last) by blending mask weights over time; and powered legs that stand on the floor, whose animated feet foot placement can now put on it (see [IK.md](IK.md#foot-placement)).
- **More from ragdolls.** Self-collision between a ragdoll's own limbs, for a few filtered pairs, once one is seen passing through itself; elliptical swing limits, for a shoulder that moves further forwards than back (Box3D's cone is circular); ragdolls for non-humanoid skeletons, which fitting does not know and must be made by hand bone by bone; and a total mass on the asset, spread over the bones by volume, which may be easier to tune than densities. Fitted capsules hold most of the body's vertices, so they are a little larger than the body, and a fitted ragdoll is somewhat heavier than the character would be.
- **Viewport handles for joints:** dragging a joint's pivot and axis in the viewport. They are set in the properties panel for now.
- **Moving platforms for kinematic characters** (dynamic characters ride them already), and a spring arm for the third person camera using `CastSphere`.
- **Editing collider sizes in the viewport**, with handles on the wireframes.
- **Moving characters in parallel.** The movers query the world one at a time before each step; they are independent of each other, so could run as a parallel-for.
