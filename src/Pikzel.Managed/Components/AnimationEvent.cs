namespace Pikzel {

// What an Animator's animation did. Matches Pikzel::AnimationEventKind.
public enum AnimationEventKind : int {
   // A clip passed one of its events: a footstep, a weapon released.
   Clip = 0,
   // A state machine began a transition into a state.
   StateEntered = 1,
   // A state machine finished a transition out of a state.
   StateExited = 2,
}

// Something the Animator on a script's entity did in this frame's animation update, given to
// Script.OnAnimationEvent (see "Animation events" in docs/Scripting.md).
//
// An event says only what happened, by name: what it means is the game's to decide. A footstep
// may play a sound chosen by the ground under the foot, kick up dust and be heard by enemies,
// which is why it reaches a script rather than any one of those systems directly.
//
//    protected override void OnAnimationEvent(AnimationEvent animationEvent) {
//       if (animationEvent.Kind == AnimationEventKind.Clip && animationEvent.Name == "Footstep") {
//          ...
//       }
//    }
public readonly struct AnimationEvent {
   internal AnimationEvent(AnimationEventKind kind, string name, AssetId clip) {
      Kind = kind;
      Name = name;
      Clip = clip;
   }

   public AnimationEventKind Kind { get; }
   // The clip event's name, as authored in the clip viewer, or the state's, as named in the graph.
   public string Name { get; }
   // The clip a clip event came from, which tells apart the same event in two clips a graph
   // blends. Null for a state's events.
   public AssetId Clip { get; }

   public override string ToString() => $"{Kind} {Name}";
}

}
