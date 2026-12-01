using System.Numerics;

using Pikzel.Interop;

namespace Pikzel {

// A walking character: an entity with a CharacterController component (see "Characters" in
// docs/Physics.md). Get one from Entity.CharacterController.
//
// A character is moved the way the engine's own PlayerCharacter moves one: by moving its
// Transform. Physics takes how far the Transform moved this frame as where the character wants to
// go, and works out where it can: a kinematic character slides along walls and climbs steps, a
// dynamic one takes the move's speed as the velocity to aim for. Move does that. Jumping is
// setting VerticalSpeed while on the ground, which Jump does.
//
//    Vector2 input = Input.GetAxis2D("Move");
//    _character.Move(new Vector3(input.X, 0.0f, -input.Y) * Speed * deltaTime);
//    if (Input.IsPressed("Jump")) {
//       _character.Jump(4.5f);
//    }
//
// The rest are readings physics writes after each frame's step, so OnUpdate sees them as of the
// last frame. Every property asks the engine when read; read State once for several.
//
// This is the hand-written half of the CharacterController component: moving, jumping and what
// physics found. Its settings (Movement, Radius, Height, StepHeight and the rest) are in the
// generated half (Generated/Components.g.cs).
public readonly partial struct CharacterController {
   // Whether the entity has a CharacterController component, as Entity.Has<CharacterController>()
   // says. Unlike using a missing one, asking does not log.
   public bool Exists => Entity.Has<CharacterController>();

   // The readings, in one call.
   public unsafe CharacterState State {
      get {
         CharacterStateData data = default;
         data.GroundNormal = Vector3.UnitY;
         Bootstrap.Native.GetCharacterState(ScriptRuntime.RequireContext(), Entity.Handle, &data);
         return new CharacterState(data);
      }
   }

   // Whether it stood on walkable ground after the last physics step, and is not rising.
   public bool IsGrounded => State.IsGrounded;

   // How fast it is moving up (positive) or down, in metres per second. Setting it upwards
   // launches the character, even in the air; Jump only does so from the ground.
   public unsafe float VerticalSpeed {
      get => State.VerticalSpeed;
      set => Bootstrap.Native.SetCharacterVerticalSpeed(ScriptRuntime.RequireContext(), Entity.Handle, value);
   }

   // Asks the character to move by displacement this frame, in world space. Only the horizontal
   // part is a request: the ground spring and gravity own the character's height. Moving twice in
   // a frame adds up.
   public void Move(Vector3 displacement) {
      Entity entity = Entity;
      entity.WorldTranslation += displacement;
   }

   // Launches the character upwards at speed, in metres per second, if it is on the ground, as
   // PlayerCharacter does for its jump action (rising speed^2 / 2g: 4.5 m/s clears about a metre).
   // Returns whether it jumped. A second jump in the same frame does nothing.
   public unsafe bool Jump(float speed) => Bootstrap.Native.JumpCharacter(ScriptRuntime.RequireContext(), Entity.Handle, speed) != 0;

   // Whether the character is out of the physics world: its capsule gone, so it neither collides
   // nor falls, and its Transform left to whatever moves it. For moves that root motion carries
   // where a capsule cannot follow, such as a climb up a wall or a vault over a rail: suspend the
   // character, turn on the Animator's root motion, and put the character back when the move
   // ends. Put back, it starts again where its Transform is, as if placed there new (a dynamic
   // character at rest). Ragdolls suspend their character the same way (see Ragdoll).
   public unsafe bool IsSuspended {
      get => Bootstrap.Native.IsCharacterSuspended(ScriptRuntime.RequireContext(), Entity.Handle) != 0;
      set => Bootstrap.Native.SetCharacterSuspended(ScriptRuntime.RequireContext(), Entity.Handle, value ? 1 : 0);
   }
}

// What physics says about a character, as of the last physics step.
public readonly struct CharacterState {
   internal CharacterState(in CharacterStateData data) {
      IsGrounded = data.IsGrounded != 0;
      VerticalSpeed = data.VerticalSpeed;
      GroundVelocity = data.GroundVelocity;
      HasGround = data.HasGround != 0;
      GroundNormal = data.GroundNormal;
      IsDynamic = data.Movement != 0;
   }

   // On walkable ground, and not rising.
   public bool IsGrounded { get; }
   public float VerticalSpeed { get; }
   // How fast it really moved, over the ground under it, in metres per second, in world space:
   // less than asked for against a wall, and nothing while carried by a platform.
   public Vector3 GroundVelocity { get; }
   // Whether the ray its ground spring casts found anything, walkable or not, and the surface's
   // normal where it did (straight up if it did not).
   public bool HasGround { get; }
   public Vector3 GroundNormal { get; }
   // Whether it moves dynamically (a body in the simulation) rather than kinematically.
   public bool IsDynamic { get; }
}

}
