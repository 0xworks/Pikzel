using System;
using System.Numerics;

using Pikzel.Interop;

namespace Pikzel {

// Lines drawn over the scene, to see what a script is thinking: where a ray was cast, what a
// character is aiming at, the radius it searches (see "Debug drawing" in docs/Scripting.md).
//
// A line lasts one frame. The engine clears every script's lines before scripts run, so a script
// draws what it wants seen each frame, in OnUpdate or a physics event handler:
//
//    protected override void OnUpdate(float deltaTime) {
//       Vector3 eye = Entity.WorldTranslation;
//       Vector3 forward = Vector3.Transform(-Vector3.UnitZ, Entity.WorldRotation);
//       if (Physics.CastRay(eye, forward, 10.0f, out PhysicsHit hit, ignored: Entity)) {
//          DebugDraw.Line(eye, hit.Point, Color.Green);
//          DebugDraw.Cross(hit.Point, 0.1f, Color.Green);
//       } else {
//          DebugDraw.Ray(eye, forward * 10.0f, Color.Red);
//       }
//    }
//
// While the game is paused scripts do not run, so the lines of the last frame stay on screen.
// Lines are drawn on top of everything, ignoring depth, in world space; the editor shows them
// with its viewport's Scripts view. Each line is one call into the engine, and the shapes are
// made of lines, so a sphere is a few dozen calls: cheap for debugging, not for drawing a game.
//
// It is DebugDraw rather than Debug so that it does not clash with System.Diagnostics.Debug in a
// script that uses both.
public static class DebugDraw {
   // A line from one point to another.
   public static unsafe void Line(Vector3 from, Vector3 to, Color color) {
      Bootstrap.Native.DrawLine(ScriptRuntime.RequireContext(), &from, &to, &color);
   }

   // A line from origin along direction, as long as direction is: a ray, a velocity, a normal.
   public static void Ray(Vector3 origin, Vector3 direction, Color color) {
      Line(origin, origin + direction, color);
   }

   // A cross of three lines along the world axes, each size long, centred on point: a point that
   // reads from any angle.
   public static void Cross(Vector3 point, float size, Color color) {
      float half = 0.5f * size;
      Line(point - new Vector3(half, 0.0f, 0.0f), point + new Vector3(half, 0.0f, 0.0f), color);
      Line(point - new Vector3(0.0f, half, 0.0f), point + new Vector3(0.0f, half, 0.0f), color);
      Line(point - new Vector3(0.0f, 0.0f, half), point + new Vector3(0.0f, 0.0f, half), color);
   }

   // A circle around center, in the plane whose normal is given, of segments straight lines.
   public static void Circle(Vector3 center, Vector3 normal, float radius, Color color, int segments = 32) {
      // Two unit vectors at right angles to the normal, and each other, span the circle's plane.
      // Crossing with whichever world axis is furthest from the normal keeps them well defined.
      Vector3 n = Vector3.Normalize(normal);
      Vector3 helper = MathF.Abs(n.Y) < 0.9f ? Vector3.UnitY : Vector3.UnitX;
      Vector3 u = Vector3.Normalize(Vector3.Cross(n, helper));
      Vector3 v = Vector3.Cross(n, u);
      DrawRing(center, u * radius, v * radius, color, segments);
   }

   // A sphere, as three circles around center, one in each plane of the world axes.
   public static void Sphere(Vector3 center, float radius, Color color, int segments = 32) {
      DrawRing(center, Vector3.UnitX * radius, Vector3.UnitY * radius, color, segments);
      DrawRing(center, Vector3.UnitY * radius, Vector3.UnitZ * radius, color, segments);
      DrawRing(center, Vector3.UnitZ * radius, Vector3.UnitX * radius, color, segments);
   }

   // The twelve edges of a box around center, halfExtents from it along each of its axes, turned
   // by rotation: a box collider is drawn with its entity's world rotation and its own half extents.
   public static void Box(Vector3 center, Vector3 halfExtents, Quaternion rotation, Color color) {
      Span<Vector3> corners = stackalloc Vector3[8];
      for (int i = 0; i < 8; ++i) {
         // Bit 0 of i picks the side along X, bit 1 along Y, bit 2 along Z.
         Vector3 sign = new((i & 1) != 0 ? 1.0f : -1.0f, (i & 2) != 0 ? 1.0f : -1.0f, (i & 4) != 0 ? 1.0f : -1.0f);
         corners[i] = center + Vector3.Transform(sign * halfExtents, rotation);
      }
      // Each edge joins two corners that differ in one bit: one of the four along each axis.
      for (int i = 0; i < 8; ++i) {
         for (int bit = 1; bit < 8; bit <<= 1) {
            if ((i & bit) == 0) {
               Line(corners[i], corners[i | bit], color);
            }
         }
      }
   }

   // An axis-aligned box.
   public static void Box(Vector3 center, Vector3 halfExtents, Color color) {
      Box(center, halfExtents, Quaternion.Identity, color);
   }

   // A loop of segments lines through center + cos(t) * u + sin(t) * v.
   private static void DrawRing(Vector3 center, Vector3 u, Vector3 v, Color color, int segments) {
      segments = Math.Max(segments, 3);
      Vector3 previous = center + u;
      for (int i = 1; i <= segments; ++i) {
         float angle = 2.0f * MathF.PI * i / segments;
         Vector3 next = center + MathF.Cos(angle) * u + MathF.Sin(angle) * v;
         Line(previous, next, color);
         previous = next;
      }
   }
}

}
