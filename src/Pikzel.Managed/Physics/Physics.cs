using System;
using System.Numerics;

using Pikzel.Interop;

namespace Pikzel {

// Questions about the physics world: what a ray hits, what a moving sphere touches, what is near
// a point (see "Queries" in docs/Physics.md).
//
// Queries see the simulation as it was left by the last physics step. Scripts' OnUpdate runs
// before the frame's step, so it sees where bodies were at the end of the last frame; physics
// event handlers run after it, and see this frame's.
//
// Layers
// ------
// Every query takes a mask of the collision layers it may hit, one bit per layer, and AllLayers
// by default. Layers are the project's, by name; GetLayerMask turns names into a mask:
//
//    private uint _solid;
//
//    protected override void OnCreate() {
//       _solid = Physics.GetLayerMask("Default", "Static");
//    }
//
// Looking the names up is a call to the engine for each, so do it once, in OnCreate, and keep
// the mask. Sensors (trigger volumes) are never hit: what is inside one is told by its events.
public static class Physics {
   // Every layer.
   public const uint AllLayers = 0xFFFFFFFF;

   // The first collider a ray hits, from origin along direction (made unit length) for up to
   // maxDistance metres. A ray starting inside a collider does not hit it. ignored, usually the
   // entity asking, is passed through.
   public static unsafe bool CastRay(Vector3 origin, Vector3 direction, float maxDistance, out PhysicsHit hit, uint layerMask = AllLayers, Entity ignored = default) {
      HitData data = default;
      int isHit = Bootstrap.Native.CastRay(ScriptRuntime.RequireContext(), &origin, &direction, maxDistance, ignored.Handle, layerMask, &data);
      hit = isHit != 0 ? ToHit(data) : default;
      return isHit != 0;
   }

   // The first collider a sphere of the given radius touches, swept from origin along direction
   // for up to maxDistance metres: a ray with thickness, for a projectile with size, or checking
   // that something fits through a gap.
   public static unsafe bool CastSphere(Vector3 origin, float radius, Vector3 direction, float maxDistance, out PhysicsHit hit, uint layerMask = AllLayers, Entity ignored = default) {
      HitData data = default;
      int isHit = Bootstrap.Native.CastSphere(ScriptRuntime.RequireContext(), &origin, radius, &direction, maxDistance, ignored.Handle, layerMask, &data);
      hit = isHit != 0 ? ToHit(data) : default;
      return isHit != 0;
   }

   // The first collider a capsule touches, swept along direction for up to maxDistance metres:
   // whether a body has room to move somewhere, before moving it there. start and end are the
   // centres of the spheres at the capsule's two ends, where the sweep begins, and radius is
   // theirs, so an upright capsule standing on a point has them radius above it and radius below
   // its top. The hit's Distance is how far the capsule can move before touching.
   //
   // A capsule already overlapping a collider where it starts hits it at a distance of 0. To
   // sweep a character along the ground, start the capsule clear of the floor.
   public static unsafe bool CastCapsule(Vector3 start, Vector3 end, float radius, Vector3 direction, float maxDistance, out PhysicsHit hit, uint layerMask = AllLayers, Entity ignored = default) {
      HitData data = default;
      int isHit = Bootstrap.Native.CastCapsule(ScriptRuntime.RequireContext(), &start, &end, radius, &direction, maxDistance, ignored.Handle, layerMask, &data);
      hit = isHit != 0 ? ToHit(data) : default;
      return isHit != 0;
   }

   // The entities with colliders overlapping a sphere, each once, in no particular order, written
   // into results. Returns how many there are, which may be more than results holds: only the
   // first results.Length are written.
   //
   // The caller provides the space, so a query allocates nothing: a Span over stackalloc for a
   // few, or an array the script keeps and reuses for many.
   //
   //    Span<Entity> nearby = stackalloc Entity[16];
   //    int count = Physics.OverlapSphere(Entity.WorldTranslation, 5.0f, nearby);
   //    foreach (Entity entity in nearby[..Math.Min(count, nearby.Length)]) { ... }
   public static unsafe int OverlapSphere(Vector3 center, float radius, Span<Entity> results, uint layerMask = AllLayers) {
      // An Entity is exactly its 64-bit handle, so the engine writes handles straight into the
      // caller's span, with no copy.
      fixed (Entity* entities = results) {
         return Bootstrap.Native.OverlapSphere(ScriptRuntime.RequireContext(), &center, radius, layerMask, (ulong*)entities, results.Length);
      }
   }

   // The entities inside sensor (an entity whose Collider is a sensor) as of the last physics step:
   // those it has had OnSensorEnter for and not yet OnSensorExit. Written into results as
   // OverlapSphere writes, returning how many there are. Nothing for an entity that is not a
   // sensor. Polling this in OnUpdate is how a script asks "who is standing on the plate?", rather
   // than an event every frame for everything inside every sensor (see "Physics events" in
   // docs/Scripting.md).
   public static unsafe int GetSensorOverlaps(Entity sensor, Span<Entity> results) {
      if (sensor.IsNull) {
         return 0;
      }
      fixed (Entity* entities = results) {
         return Bootstrap.Native.GetSensorOverlaps(ScriptRuntime.RequireContext(), sensor.Handle, (ulong*)entities, results.Length);
      }
   }

   // The index of the project's collision layer with this name, or -1 if there is none.
   public static unsafe int GetLayer(string name) {
      Span<byte> buffer = stackalloc byte[NativeText.StackBufferSize];
      ReadOnlySpan<byte> utf8 = NativeText.Encode(name, buffer);
      fixed (byte* text = utf8) {
         return Bootstrap.Native.FindCollisionLayer(ScriptRuntime.RequireContext(), text, utf8.Length);
      }
   }

   // A mask of the named layers, for a query. A name the project does not have is logged, and
   // adds nothing.
   public static uint GetLayerMask(params ReadOnlySpan<string> names) {
      uint mask = 0;
      foreach (string name in names) {
         int layer = GetLayer(name);
         if (layer < 0) {
            Log.Warn($"Physics.GetLayerMask: the project has no collision layer named '{name}'");
            continue;
         }
         mask |= 1u << layer;
      }
      return mask;
   }


   // A blast from center: throws every dynamic body within radius outwards, and knocks down and
   // throws every character whose ragdoll has a bone within it, with its limbs tumbling (see
   // RagdollSystem::ApplyBlast). They fall with their Ragdoll's KnockdownStrength. speed is the speed given at the centre, in metres per second,
   // falling to nothing at radius, the same for light bodies and heavy ones; spin, in radians per
   // second, tips ragdoll bones away from the centre; lift adds upwards to the outward direction,
   // so that a blast on the ground throws things up. Bodies are pushed at once; ragdolls at the
   // frame's physics step, once their bodies are dynamic. With isSwitchingOn false, it knocks
   // nobody down, and pushes only characters that are already Falling, or Powered.
   public static unsafe void Blast(Vector3 center, float radius, float speed, float spin = 4.0f, float lift = 0.5f, uint layerMask = AllLayers, bool isSwitchingOn = true) {
      BlastData data = new() {
         Center = center,
         Radius = radius,
         Speed = speed,
         Spin = spin,
         Lift = lift,
         LayerMask = layerMask,
         IsSwitchingOn = isSwitchingOn ? 1 : 0,
      };
      Bootstrap.Native.ApplyBlast(ScriptRuntime.RequireContext(), &data);
   }


   private static PhysicsHit ToHit(in HitData data) => new(new Entity(data.Entity), data.Point, data.Normal, data.Distance, data.Bone);
}

}
