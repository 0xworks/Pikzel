# AI

The AI subsystem works out what a game's characters need to know to decide what to do. So far it has two parts: [sight](#sight), whether an entity can see a target, and [steering](#steering), flying to a goal without hitting anything.

The code is in `src/Pikzel/AI/`. It depends on `Scene` and `Physics`, and nothing in the engine depends on it but the programs that run scenes.

## The engine reports facts, and the game decides

Whether a wall stands between a guard and the player is the same question in every game, and so is how to fly past the wall. What the guard does about it is not: how long it takes to be sure, whether it shouts, how soon it gives up. Those are what a game's designer tunes, and what makes one game's guards unlike another's.

So the engine's components answer the first kind of question, and stop there. A script reads the answers and decides, with whatever suits it: often a few states in an `enum` and a `switch`.

```csharp
protected override void OnUpdate(float deltaTime) {
   Sight sight = Entity.Get<Sight>();
   m_Awareness = Math.Clamp(m_Awareness + (sight.IsTargetVisible ? deltaTime / NoticeTime : -deltaTime / ForgetTime), 0.0f, 1.0f);
}
```

The meter here is the game's. An engine that had an `Awareness` field would need settings for how fast it rises, whether distance or crouching slows it, and what drains it, and a game wanting something else would have to work around them.

## Where it runs

`RegisterAiComponents` registers the components, and `AddAiSystems` adds the systems to a world (`AI/AiSystems.h`). Every program that runs scenes calls both, as it does for the engine's [gameplay](Gameplay.md#the-engines-gameplay).

The systems are gameplay systems (see [Gameplay.md](Gameplay.md#gameplay-systems)), added before all others. That order matters twice:

- Scripts run later in the same frame, so they read this frame's results, not the last one's.
- No gameplay has moved anything yet but the agents. A character that gameplay moves is only asking to go somewhere, until physics has stopped it at any walls (see [Physics.md](Physics.md#moving-the-capsule-kinematically)). Running first, the AI sees where everything really ended up.

Agents move before sight is worked out, so a drone sees from where it now is.

**Results are fields of the component,** beside its settings, registered as not saved, and not editable unless gameplay has a reason to set them. The properties panel then shows them, and the C# wrappers are generated with a property for each (see [Scripting.md](Scripting.md)), read-only where the field is, without a function in the native script API.

## Sight

`Sight` goes on the entity that looks (`AI/Sight.h`).

| Field | | |
|---|---|---|
| `Target` | setting | The entity to look for |
| `Range` | setting | How far it sees, in metres |
| `ConeAngle` | setting | How wide it sees, from one side to the other. A full turn sees all round |
| `IsTargetVisible` | reading | Whether it sees any of the target now |
| `VisibleShare` | reading | The share of the target's test points it sees, from 0 to 1 |
| `LastSeenPosition`, `LastSeenVelocity` | reading | Where the target was, and how it was moving in the world, when last seen |
| `TimeSinceSeen` | reading | Seconds since then: zero while it is seen, negative if it never has been |

It looks along the entity's −Z, from its origin. A character's origin is at its feet, so give it eyes: a child entity at head height, with the `Sight` on that. To have it look where the animation does, make it the child of a `Socket` on the head's joint, turned so that its −Z points out of the face, as a joint's own axes seldom do.

### What is tested

For each test point on the target, cheapest first:

1. **Range.** Is the point near enough?
2. **Cone.** Is it within half of `ConeAngle` of straight ahead? For unit vectors, the dot product of the direction to the point and the direction faced is the cosine of the angle between them. Cosine falls as the angle grows, so the point is in the cone if that is at least the cosine of the half angle. No inverse cosine is needed.
3. **Line of sight.** Does a ray from the eye reach it?

Most of the time a target is out of range or behind, so most looks cost no ray at all.

### Test points

One ray to a character's middle would lose it behind any railing at that height, and see all of one whose middle showed. So a target with a `CharacterController` is tested at three points up its capsule: the centres of its two hemispheres, and halfway between them. `VisibleShare` says how many can be seen, which a game can use to notice a half-hidden character more slowly.

The points come from the capsule as it is now. A character that crouches or slides has a shorter one, so ducking behind a low wall hides it, with nothing in `Sight` to say so.

The capsule floats `StepHeight` above the ground, so the lowest point is `StepHeight` + `Radius` up, about knee height. Feet showing under a door are not seen.

Any other target is tested at its origin alone.

### What blocks the view

Only colliders on the scenery layers, **Default** and **Static** (`SceneryLayers`; see [Physics.md](Physics.md#collision-layers)). Characters, ragdolls and debris hide nothing: a crowd or a scatter of rubble flickering in front of the target would be hard to play against. Sensors never block, as for every query.

The target's own collider does not hide it, nor does the looking entity's.

### The first frame

Physics builds its bodies in its first update, which comes after gameplay in the frame. On the first frame of play there are no walls yet, and a ray would reach anything. One frame of being seen through a wall is enough to raise an alarm, so sight waits until physics is running (`PhysicsWorld::IsRunning`), and the readings start on the second frame. Agents wait too, or they would start by flying into a wall.

### How the target was moving

`LastSeenVelocity` is for guessing where the target will be, so it is the target's velocity in the world, from `PhysicsWorld::GetLinearVelocity`. For a character, that is not `CharacterController::GroundVelocity`, which leaves out the movement of the ground so that animation can match the feet to it: someone standing still on a moving train has none, but is not going to stay where they are.

### One target, named

`Sight` looks for one entity, chosen for it, rather than listing everything it can see. Enemies looking for the player need no more. Choosing among many (a dog picking a sheep) starts with finding what is near, so that a hundred watchers need not each test a hundred targets. That should be designed when a game needs it.

A script can change `Target` while playing. The last seen readings are kept until the new target is seen, so they are about whichever target was seen last.

### Cost

At most three rays for each `Sight` each frame, and none for a target that is out of range or outside the cone. That is nothing for a few dozen. A game with hundreds would look less often, a share of them each frame; nothing here does so yet.

## Steering

`SteeringAgent` flies an entity to a goal without going through walls (`AI/SteeringAgent.h`): a drone, a bird, a camera. The goal may move.

| Field | | |
|---|---|---|
| `MaxSpeed`, `MaxAcceleration` | setting | The fastest it flies, and the most its velocity changes |
| `ArriveDistance` | setting | How far from the goal it starts to ease off |
| `Radius` | setting | The size of the sphere it flies as |
| `AvoidTime` | setting | How many seconds ahead it looks for something in its way |
| `IsAvoiding` | setting | Whether it looks for a way round. Off, it goes straight, and is stopped |
| `HasGoal`, `Goal`, `GoalVelocity` | order | Whether it has somewhere to be, where, and how that place is moving |
| `Velocity` | reading | How it is moving. Gameplay may set it, as to zero after putting the entity somewhere else |
| `IsBlocked` | reading | Whether it ran into something this frame |

A script gives it orders:

```csharp
SteeringAgent agent = Entity.Get<SteeringAgent>();
agent.SteerTo(goal, goalVelocity);
agent.Stop();
```

Orders are not saved, and an agent starts with none. It then brakes, and hovers where it stops. Without `HasGoal`, an agent nobody had given a goal would set off for the origin.

It moves the entity and never turns it. A drone that tilts as it accelerates and a camera that watches its subject both fly by this, and face different ways.

### Four steps

Each frame, for each agent:

1. **Arrive.** Work out the velocity to want (`ComputeArrivalVelocity`): the goal's own, plus the way to it at some closing speed. Without `GoalVelocity` the agent would only ever chase where the goal was, and settle at a distance behind it.
2. **Avoid.** Look along that velocity, and if something is in the way, find the smallest turn that is clear (`PlanSteering`).
3. **Accelerate.** Change the velocity towards the one wanted, by at most `MaxAcceleration` (`Accelerate`). This is what makes the movement smooth, however suddenly the first two change their minds.
4. **Move.** Sweep the sphere along the way moved this frame. If it meets something it stops there, loses the part of its velocity into the surface (`SlideAlong`), and slides on with what is left of the move.

The sweep keeps a gap of about a centimetre from every surface. Sliding at a shallow angle, the gap can shrink a little each frame, so whenever it is found too narrow, a millimetre is put back.

The last step does not trust the others. They may choose badly, but the agent still never goes through a wall.

The arithmetic is in free functions on plain values (`AI/Steering.h`), apart from the component, so each can be tested on its own, and used by something that is not an agent.

### Slowing down in time

The closing speed is the lowest of three limits:

- **Braking.** Slowing steadily by *a*, something that stops within a distance *d* was going at √(2*ad*). The agent plans on half the acceleration it has, √(*ad*), and keeps the rest for a goal that turns.
- **Arrival.** Within `ArriveDistance`, the speed is in proportion to the distance left. A square root is infinitely steep where it reaches zero, so following the first limit to the end would stop with a jerk.
- **The frame.** No faster than gets there in this one.

The textbook "arrive" behaviour has only the second (Craig Reynolds, *Steering Behaviors For Autonomous Characters*, 1999). It overshoots whenever `ArriveDistance` is too short for the speed and the acceleration: at 11 m/s and 20 m/s², anything under about 6 m. With the braking limit, no setting overshoots, and `ArriveDistance` is only a matter of style.

### Finding a way round

The agent casts its sphere along the velocity it wants, as far as it would go in `AvoidTime`, though no further than the goal: a wall behind the goal is not in the way. When that is clear, as it mostly is, that is the only cast.

When it is not, it tries 24 other directions: eight each at 30°, 60° and 90° from the first, and takes the first that is clear. So it turns no more than it has to. Each eight starts with the most upwards and works down both sides, as there is more often a way over a rooftop's walls than under them. If none is clear, it takes the one that is clear for furthest.

**A goal it cannot fit into.** A goal on the floor, or in a wall, is nearer to it than the agent's radius, so the straight way there is never clear. Looking for a way round, the agent would turn away as it got close, come back, and circle for ever. So it first asks whether what is in its way is also what the goal is in or against (`OverlapSphere` at the goal). If it is, there is no way round: the agent goes straight on and comes to rest against it, with `IsBlocked` set. The test is by entity, so give a goal room if it is by a building whose walls and floor are one collision mesh: the agent would be stopped by a wall of it on the way.

**This is not path finding.** An agent that sees 0.6 s ahead can fly into a dead end and hover there. Out of doors there is nearly always a way up. Indoors, or on foot, it would need a navigation mesh. A game can tell that an agent is stuck by `IsBlocked`, or by its not getting closer, and give it another goal.

### What it flies round

Colliders on the scenery layers, **Default** and **Static** (`SceneryLayers`), as for sight. It goes through characters: a script finds its own contact, and decides what it means. The agent needs no `Collider`. If it has one, it ignores it.

An agent put inside something solid can fly out. Box3D reports whatever a sphere already touches as hit at no distance, with no normal. If the agent's centre is outside it, the normal is the way to the centre from where they touch, and the agent is pushed clear. If the centre is inside, there is no telling which way is out, so it is not counted as hit at all.

### Frame rate

The distance moved is by the average of the velocities before and after the frame, which is exact while the acceleration is steady. The last velocity alone would go further on a long frame than on two short ones. A test flies over a wall at 30 and at 120 frames a second and compares the paths.

## Seeing what it thinks

The **AI** view, in the viewport's toolbar, draws every `Sight`:

- its cone, in amber, out to its range;
- while playing, a line to each test point in range and in the cone: green if seen, red as far as whatever is in the way;
- a cyan cross where the target was last seen.

And every `SteeringAgent`:

- the sphere it flies as, in blue;
- while playing, its velocity in blue, as far as it goes in a second, and its goal in magenta;
- when something is in its way, each way it tried: green for the clear one, red as far as each of the others got.

The lines of sight and the ways round are worked out again when they are drawn, by the functions the systems use (`LookForTarget`, `PlanSteering`), rather than recorded by them. That keeps the systems free of anything only tools need. It means they show the scene as the frame ended, while the systems saw it as it began, a difference of one frame's movement.

To try it, give an entity a `Sight`, choose a character as its target, turn on the AI view and play. Selecting the entity shows its readings in the properties panel. An agent can be tried without a script: while playing, tick **Has Goal** and drag its **Goal**.

## Tests

`tests/AI/SightTests.cpp` runs whole worlds, with physics: a target in and out of range and cone, behind a wall (from the first frame), partly hidden, crouched behind a low wall, behind other characters and debris, on a moving platform, lost, and destroyed.

`tests/AI/SteeringTests.cpp` checks that an agent arrives without overshooting at several settings, keeps up with a moving goal, stays within its limits, goes over a wall, settles at a goal near or inside a floor, is stopped by a wall when it is not avoiding, never leaves a closed box, does not sink into a floor it is pressed along, and flies nearly the same way at any frame rate.

## Not yet

- **Hearing.**
- **Navigation meshes, behaviour trees and utility AI,** which come with characters that have more to decide.
- **Agents keeping apart from each other.** They do not see one another, so two with the same goal end up in the same place.
