# Gameplay

Gameplay is the code that makes a scene a game: it reads the player's input, decides what happens, and changes the scene to match. This document covers where that code runs in a frame, the `GameplaySystem` interface it is written against, and the engine's own gameplay: a character the player steers and a camera that follows it.

The code is in `Scene/GameplaySystem.h` (the interface, which `World` runs) and `Gameplay/` (the engine's own systems and components).

## Where gameplay runs

A `World` runs one frame of a scene in a fixed order (see [Scene.md](Scene.md#the-world-running-a-scene)). Gameplay runs at two points in it:

1. Clock
2. Input
3. **Gameplay** (`GameplaySystem::Update`)
4. Animation
5. Root motion
6. Physics (with ragdolls just before and after it)
7. **Late gameplay** (`GameplaySystem::LateUpdate`)
8. Transforms

**Update** runs before animation, so that what gameplay sets this frame shows this frame: a speed given to an animation graph poses the character with it, and a trigger fired now is seen by the graph now. Most gameplay belongs here.

**LateUpdate** runs after root motion and physics have moved the characters, and before world transforms are worked out. It exists for code that follows where things ended up. A camera that follows a character is the usual case. If it ran in Update, it would place itself relative to where the character was before its animation moved it, and trail one frame behind; at a run that is a few centimetres every frame, which shows as jitter. Unity's `LateUpdate` exists for the same reason. World transforms are not yet up to date during LateUpdate, so code there that needs an entity's world transform computes it (`Scene::ComputeWorldTransform`).

Gameplay runs only while the world simulates and its clock advances. An editor previewing a scene runs none, so nothing changes the scene being edited, and a paused world runs none, except for the one frame a `Step` advances.

## Gameplay systems

```cpp
class GameplaySystem {
public:
   virtual void Update(GameplayContext& context) {}
   virtual void LateUpdate(GameplayContext& context) {}
   virtual void Reset() {}
};
```

`World::AddGameplaySystem` hands the world a system to own, and the world calls each system's Update, in the order they were added, then each one's LateUpdate. A system overrides only the calls it needs.

**The context** is what a system is given each frame: the scene, the input actions (`actions`, the `InputMap` of [Input.md](Input.md)), the raw input state for the odd thing that is not an action, the camera stack, the physics world for queries and pushing bodies (see [Physics.md](Physics.md#queries)), the ragdolls, the animation system (for skeletons' joints by name), and the clock: how far it advanced, scaled and unscaled, the fixed steps due, and the time scale, which gameplay may set for the next frame (see [Scene.md](Scene.md#the-world-running-a-scene)). That is what gameplay is allowed to touch. A system that wants a fixed rate takes the frame's fixed steps itself, at the start of its `Update`, rather than the world calling it once per step, so that every system is still called once a frame: the script system hands every step of every script to managed code in one call (see [Scripting.md](Scripting.md#fixed-steps)). A system cannot replace the scene, pause the world or reload assets through it, which keeps those decisions with whoever owns the world, the editor or the game.

**Systems work on components.** A system is not attached to an entity: it looks for every entity with its component and works on each one. Its settings are the component's fields, so they are saved with the scene and edited in the properties panel like any other component, and registering the component (see [ComponentReflection.md](ComponentReflection.md)) is all it takes. This is the ECS way of organising behaviour: data in components, behaviour in systems that run over them. The per-entity C# scripts sit on top of it (see [C# scripts](#c-scripts)).

**State.** A system should keep its state in components where it can. The scene can then be captured and restored whole: the editor's play mode puts every entity back as it was when Play was pressed, and state in components comes back with them. Runtime state that is not to be saved, such as a camera's current orbit, is left out of the component's registration, so it is not saved or shown. State a system must keep outside the scene is runtime state of the world, and `Reset` forgets it, as when play stops or the scene is replaced.

**Why an interface?** The engine's guidelines warn against interfaces made for imagined alternatives. This one has real implementations from the start: the engine's two systems, any a game adds, and the system that runs C# scripts. The world calls them all the same way and knows none of them. A list of `std::function`s would do for Update alone, but a system with an Update, a LateUpdate and a Reset that share state is an object.

## The engine's gameplay

The engine supplies gameplay that makes a scene playable without writing code. `RegisterGameplayComponents` registers its components, and `AddGameplaySystems` adds its systems to a world (`Gameplay/GameplaySystems.h`). Every program that runs scenes calls both, the editor and a game alike, so that a scene saved with these components plays the same in each. This is the same reason the frame order lives in `World`: what a scene does must not depend on which program runs it.

The world could add the systems itself. It does not, because the world lives in `Scene`, and the engine's systems in `Gameplay`, which depends on `Scene`: the world adding them would make each depend on the other. It also keeps the world's contents explicit. A test, or a tool, can run a world with no gameplay at all.

### Player character

`PlayerCharacter` goes on a character's root, the entity with the Animator. Each frame, in Update, `PlayerCharacterSystem`:

1. reads the move action, an Axis2D (forward is +Y, right is +X);
2. turns the character towards the direction it points, as seen from the camera;
3. works out the speed it should go at, a walk, or a run while the sprint action is held, scaled by how far the stick is pushed, and moves its speed towards it;
4. gives the character's animation graph that speed (`SpeedInput`, a Float input), and fires the graph's jump trigger (`JumpTrigger`) when the jump action is pressed.

**The animation does the moving.** The graph plays a locomotion blend space whose samples are placed at the speeds of their clips: an idle at 0, a walk at 1.5 m/s, a run at 4.5 m/s, say, which the graph editor's **Place Samples at Clip Speeds** button works out from the clips (see [Animation.md](Animation.md#blend-spaces)). Placed anywhere else, the speed asked for plays the wrong mix: a walk placed above its real speed has some of the run blended into it, bobbing too much and going too fast. The speed picks the blend, and the blended clips' root motion moves the character forward, the way it faces (see [Animation.md](Animation.md#root-motion)). The feet then match the ground at every speed, which is hard to get any other way.

**Or the system does the moving.** When the entity has no Animator, or its Animator's `IsRootMotionApplied` is off, the system moves the character at its speed itself, and the animation only shows it: for clips made to play in place, or for a character physics should have the last word on. It moves the way the character faces either way, so that the character curves round as it turns, rather than sliding sideways while it turns to face the way it is going.

**Animating the speed the character really goes.** With root motion, animation leads: the clip says how far the character moves, and physics only stops it where the world is in the way. A character walking into a wall keeps walking on the spot, and one on a moving platform walks wherever the platform takes it. The other way round, physics leads: gameplay asks for a speed, physics moves the character as far as the world lets it, and the graph is given the speed it actually went. `SpeedInputSource = Measured` does this, reading `CharacterController::GroundVelocity` (see [Physics.md](Physics.md#characters)), the part of it along the way the character faces. A character pushing a heavy crate then plays a slow walk, one against a wall stands, and one carried by a platform plays its idle. Physics runs after gameplay, so the speed is last frame's, one frame behind, which does not show. The cost is the feet: the measured speed picks the blend, but nothing makes the character cover exactly the ground its clips do, so the feet can slide a little, most when the speed changes quickly. It only makes sense with the system moving the character. With root motion moving it, a character standing still would measure no speed, play its idle, and never set off.

| | Root motion moves the character | The system moves it, graph given the measured speed |
|---|---|---|
| Feet | Match the ground exactly | Can slide a little when the speed changes |
| Against a wall | Walks on the spot | Stands |
| Pushing something heavy | Walks at full pace, sliding (dynamic) or shoving it at full pace (kinematic) | Walks as slowly as it really goes |
| On a moving platform | Walks wherever it is carried | Stands still (dynamic movement carries it) |
| Clips needed | Clips with root motion | Clips in place, or root motion not applied |

**Directions are relative to the camera.** Pushing forward walks away from the camera, whichever way it looks. The system takes the active camera's view (see [SceneRenderer.md](SceneRenderer.md#choosing-the-camera)), removes its height to get a forward direction along the ground, and turns that a quarter turn clockwise for right: from above, `(x, z)` becomes `(-z, x)`. A camera looking straight down has no forward along the ground, so its up axis, the top of the screen, is used instead. With no camera, forward is the world's -Z, the way an unturned camera looks.

**Facing is a yaw**, an angle about the world's +Y. The character faces along its local +Z, glTF's convention for the front of a model, and turning +Z by a yaw `a` gives `(sin a, 0, cos a)`, so the yaw of a direction `d` is `atan2(d.x, d.z)`. Each frame the character turns by the difference between the yaw it wants and the yaw it has, taken between -π and π so it turns the shorter way round, and limited to `TurnRate` times the frame's length. The turn is applied after the character's own rotation, about the upright axis, so a rotation the model was placed with (an importer's axis correction, say) is kept. Directions are worked out in the space the character's Transform is relative to, so a character with a parent turned about +Y still steers by the camera.

**Speed changes gradually**, by at most `Acceleration` per second, rather than jumping between standing and walking as a key goes down. That also keeps the blend space from popping. A critically damped spring would ease in and out more pleasantly than a constant rate, and can replace it when there is a reason to.

On its own there is no gravity or collision: the character moves over the world at the height it starts at, wherever root motion takes it. Give it a `CharacterController` as well and physics resolves each frame's move against the world, so the character is stopped by walls, climbs steps and falls off ledges (see [Physics.md](Physics.md#characters)). Neither the system nor the animation needs to know: they move the Transform as before, and physics moves it back to where the character can actually be. With a controller, the jump action also launches the character upwards at `JumpSpeed`, from the ground only, and gravity brings it back down.

### Third person camera

`ThirdPersonCamera` goes on an entity with a Camera. It names a `Target`, usually the player's character, and `ThirdPersonCameraSystem` keeps the camera `Distance` from a pivot `Height` above the target's origin, looking at the pivot. The look action, a Delta2D, turns it around the pivot: across to orbit, and up and down to move it below or above the pivot, between `MinPitch` and `MaxPitch`.

**The orbit is two angles.** The camera's offset from the pivot, as a direction, is

```
offset = (cos pitch * sin yaw, sin pitch, cos pitch * cos yaw)
```

so a yaw of 0 puts the camera on the pivot's +Z side, looking towards -Z, and a positive pitch puts it above the pivot, looking down. The camera's rotation is a tilt down by the pitch, about its own X, then a turn by the yaw, about +Y: since a camera looks down its -Z, that rotation points it from the offset at the pivot, and the offset itself is where the rotation takes +Z. Keeping the yaw and pitch, rather than the camera's rotation, is what makes limiting the pitch simple, and stops the camera rolling.

**Looking right turns the view right.** From above, that is a clockwise turn, which is a negative turn about +Y, so the yaw goes down as the look action's X goes up. Looking up should lower the camera so that it looks up at the pivot, so the pitch goes down as the look action's Y goes up (`IsPitchInverted` reverses that). The look action's mouse bindings are a sensitivity in radians per unit and its stick bindings a speed in radians per second, so mouse and stick both turn the camera properly whatever the frame rate (see [Input.md](Input.md#delta-actions-mouse-look)).

**The camera starts where it was placed.** On its first frame it takes its yaw and pitch from the direction it sits in from the pivot, `yaw = atan2(x, z)` and `pitch = asin(y / length)` of its offset, so a camera placed behind and above the character in the editor starts behind and above it. Only the direction is taken: the distance is always `Distance`. Whether the orbit has started is runtime state in the component, so stopping play, which restores the component as it was, starts it again from the placement next time.

The camera is placed in LateUpdate, after root motion has moved the target this frame. It may be a child of anything, the character included: it is placed in world space, and its local Transform is worked out from its parent's (`RelativeTransform`), so its parent turning does not swing it round.

**A spring arm keeps walls out of the view.** Each frame a sphere of `ProbeRadius` is cast from the pivot out towards where the camera would be (`PhysicsWorld::CastSphere`), and the camera is placed where the sphere's centre was when it first touched something, rather than at `Distance`. A sphere rather than a ray because the camera is not a point: its near plane spreads a few centimetres either side of it, and a ray that just misses a corner would leave the near plane inside it. The radius should be a little more than the distance to the near plane's corners. The target is passed through, as the cast starts inside it. A `ProbeRadius` of 0 turns the arm off.

The arm pulls in at once and lets out slowly. Pulling in has to be immediate: a single frame with the camera inside a wall shows the inside of the level. Letting out at once would make every pillar that passes between camera and character snap the view in and straight back out, so the arm eases back to `Distance` over `ArmReturnTime`. Unreal's spring arm, which gives this its name, does the same; its probe channel, a collision channel only the camera's probe tests, has no equivalent yet, so the arm is pulled in by anything with a collider, crates and other characters included (see [Not yet](#not-yet)).

**The pivot may trail the target**, to take the jolt out of a character's bob, a landing or the hop of a vault: by `FollowTime` across and `VerticalFollowTime` up and down, separately, since a camera that lags vertically but not across keeps a running character steady on screen and still softens its jumps. Both are 0 by default, following exactly.

Both the arm's return and the pivot's trail are **exponential approaches**: each frame closes the share `1 - e^(-dt / T)` of the gap to the goal, for a time constant `T`. After `T` seconds about two thirds of a gap is closed, after `3T` about 95%. Working the share out from the frame's length, rather than closing a fixed fraction per frame, is what makes the camera behave the same at 30 and 144 frames a second: two frames of half the length close exactly as much as one whole one. A critically damped spring would also ease the start of the motion rather than only its end, at the cost of keeping a velocity per axis; the plain approach has been enough so far.

The trailing pivot and the arm's length are runtime state in the component, started on the camera's first frame with the orbit: the pivot on the target, the arm at its full length.

### Trigger volumes

`Pickup` and `KillZone` (`Gameplay/Triggers.h`) each go on an entity with a `Collider` that is a sensor, usually on the Trigger layer. `TriggerSystem` runs them in LateUpdate, from the physics world's sensor events for the frame (see [Physics.md](Physics.md#sensors-and-events)):

- A **pickup** is collected when an entity with a `PlayerCharacter` enters it: the entity is destroyed, its `Value` added to the total collected since play started, and the total logged.
- A **kill zone** removes what falls into it. A character that enters is teleported to the position of the zone's `Respawn` entity, at rest (`PhysicsWorld::Teleport`); with no respawn entity, or for anything that is not a character, such as a crate knocked off the edge, the entity is destroyed.

They are also the pattern for a game's own triggers: in LateUpdate, go through `context.physics.GetEvents().sensors`, check that both entities are still valid (a pickup two characters reached in the same step is destroyed by the first event), look at their components, and act.

### Setting up a playable character

In the editor:

1. Make an animation graph for the character with a Float input named `Speed`, driving a 1D blend space whose samples are the idle, walk and run clips placed at their speeds in metres per second (select the blend space and press **Place Samples at Clip Speeds**, and make the input's range reach the fastest), and, if there is a jump, a trigger input named `Jump` that a state machine moves on.
2. Give the character's Animator that graph, and add a **Player Character** component to the same entity. Set its walk and run speeds to the speeds of the clips.
3. Add a camera (or use the scene's), make it the primary camera, add a **Third Person Camera** component, and choose the character as its target. Place the camera behind the character.
4. The project's input settings need the actions the components name: `Move` (Axis2D), `Look` (Delta2D), `Sprint` and `Jump` (Buttons). The names are fields of the components, so a project that calls them something else can say so.
5. Press Play, click in the viewport to give the game the input, and steer with the keyboard and mouse or a gamepad.
6. For something to do: add a few small boxes, tick **Sensor** on their colliders, set their layer to Trigger and give them a **Pickup**; and a wide sensor box below the level with a **Kill Zone** whose respawn is an empty entity where the character starts. Put the character's controller on the Player layer.

## A game's own gameplay in C++

A game built on the engine adds its own components and systems the same way as the engine's, after them:

```cpp
ComponentRegistry components;
RegisterSceneComponents(components);
RegisterGameplayComponents(components);
RegisterAiComponents(components);
components.Register<Health>("Health").Field<&Health::Value>("value");

World world(assets, settings.inputActions);
AddAiSystems(world);
AddGameplaySystems(world);
world.AddGameplaySystem(std::make_unique<CombatSystem>());
```

Nothing here needs C#: a game can be written entirely in C++. What it cannot do yet is show its own components in the editor, or run its systems in play mode, because a project carries no native code and the editor registers only the engine's. The planned answer is a custom editor build: the editor split into a library and a small `main`, and a game building its own editor that registers its components and systems before the editor starts. Unreal works the same way, compiling the editor with the game. It needs no stable ABI and no reloading, at the cost of rebuilding the editor after a C++ change. Loading game code from a DLL with hot reload is the alternative, and much more machinery; for quick iteration, C# scripts give most of what it would.

## C# scripts

C# scripts run as one more gameplay system, `ScriptSystem` (see [Scripting.md](Scripting.md#scripts-on-entities)), added after the engine's own. It does not own the .NET runtime: the program does (`ScriptHost`), and hands it to the system. Its Update works out which entities' scripts to destroy, create and update, and makes one call into managed code for all of them, rather than one per script, which keeps the cost of crossing between native and managed code down. A script instance is created the first time its entity's `Script` component is seen, which covers play starting and entities given a script during play alike, and `Reset` destroys the instances when play stops. Scripts have `OnUpdate`, `OnFixedUpdate` (see [Scripting.md](Scripting.md#fixed-steps)), physics and animation event handlers, and `OnLateUpdate`, which the system's LateUpdate runs after physics, with the events, for a script that follows where things ended up, such as a camera.

So the frame did not change when C# arrived, and nothing in this design is specific to C++. Scripts see what gameplay sees, through a C# API: the scene's entities and their transforms, the input actions, the clock and physics queries. The engine's systems stay native, as engines' general-purpose movement and camera code usually is, and scripts drive them, through their components, or replace them.

## Not yet

- **Which layers pull the camera in.** The spring arm is stopped by any collider but the target's. A layer mask on the camera, with an editor for masks (there is a field hint for one layer, but not for a mask yet), would let crates, debris and other characters pass through it.
- **Camera effects for moves**, such as tilting away from a wall during a wall run. They belong to the game until a second game wants them.
- **Structural changes during a system's loop.** A system must not create or destroy entities, or add or remove the components it iterates over, while iterating (see [Scene.md](Scene.md)). Command buffers, which record such changes and apply them after the loop, come with the first gameplay that needs them, and C# scripts will.
- **A custom editor build** for games with their own C++ components (see above).
