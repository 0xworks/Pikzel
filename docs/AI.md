# AI

The AI subsystem works out what a game's characters need to know to decide what to do. So far it has one part, [sight](#sight): whether an entity can see a target.

The code is in `src/Pikzel/AI/`. It depends on `Scene` and `Physics`, and nothing in the engine depends on it but the programs that run scenes.

## The engine reports facts, and the game decides

Whether a wall stands between a guard and the player is the same question in every game. What the guard does about it is not: how long it takes to be sure, whether it shouts, how soon it gives up. Those are what a game's designer tunes, and what makes one game's guards unlike another's.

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
- No gameplay has moved anything yet. A character that gameplay moves is only asking to go somewhere, until physics has stopped it at any walls (see [Physics.md](Physics.md#moving-the-capsule-kinematically)). Running first, the AI sees where everything really ended up.

**Results are fields of the component,** beside its settings, registered as neither saved nor editable. The properties panel then shows them, and the C# wrappers are generated with them as read-only properties (see [Scripting.md](Scripting.md)), without a function in the native script API for each.

## Sight

`Sight` goes on the entity that looks (`AI/Sight.h`).

| Field | | |
|---|---|---|
| `Target` | setting | The entity to look for |
| `Range` | setting | How far it sees, in metres |
| `ConeAngle` | setting | How wide it sees, from one side to the other. A full turn sees all round |
| `IsTargetVisible` | reading | Whether it sees any of the target now |
| `VisibleShare` | reading | The share of the target's test points it sees, from 0 to 1 |
| `LastSeenPosition`, `LastSeenVelocity` | reading | Where the target was, and how it was moving, when last seen |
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

Only colliders on the **Default** and **Static** layers (see [Physics.md](Physics.md#collision-layers)). Characters, ragdolls and debris hide nothing: a crowd or a scatter of rubble flickering in front of the target would be hard to play against. Sensors never block, as for every query.

The target's own collider does not hide it, nor does the looking entity's.

### The first frame

Physics builds its bodies in its first update, which comes after gameplay in the frame. On the first frame of play there are no walls yet, and a ray would reach anything. One frame of being seen through a wall is enough to raise an alarm, so the system waits until physics has run once, and the readings start on the second frame.

### One target, named

`Sight` looks for one entity, chosen for it, rather than listing everything it can see. Enemies looking for the player need no more. Choosing among many (a dog picking a sheep) starts with finding what is near, so that a hundred watchers need not each test a hundred targets. That should be designed when a game needs it.

A script can change `Target` while playing. The last seen readings are kept until the new target is seen, so they are about whichever target was seen last.

### Cost

At most three rays for each `Sight` each frame, and none for a target that is out of range or outside the cone. That is nothing for a few dozen. A game with hundreds would look less often, a share of them each frame; nothing here does so yet.

## Seeing what it sees

The **AI** view, in the viewport's toolbar, draws every `Sight`:

- its cone, in amber, out to its range;
- while playing, a line to each test point in range and in the cone: green if seen, red as far as whatever is in the way;
- a cyan cross where the target was last seen.

The lines are looked along again when they are drawn, by the function the system uses (`LookForTarget`), rather than recorded by the system. That keeps the system free of anything only tools need. It means they show the scene as the frame ended, while the readings were taken as it began, a difference of one frame's movement.

To try it, give an entity a `Sight`, choose a character as its target, turn on the AI view and play. Selecting the entity shows its readings in the properties panel.

## Tests

`tests/AI/SightTests.cpp` runs whole worlds, with physics: a target in and out of range and cone, behind a wall (from the first frame), partly hidden, crouched behind a low wall, behind other characters and debris, lost, and destroyed.

## Not yet

- **Steering,** to fly or walk towards a moving goal without running into things.
- **Hearing.**
- **Navigation meshes, behaviour trees and utility AI,** which come with characters that have more to decide.
- **The ground's own movement.** `LastSeenVelocity` for a character is over the ground, so on a moving platform it leaves out the platform's.
