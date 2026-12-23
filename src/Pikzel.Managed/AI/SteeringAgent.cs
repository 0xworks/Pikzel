using System.Numerics;

namespace Pikzel {

// Flies its entity to a goal without going through walls (see "Steering" in docs/AI.md). Its
// settings and readings are in the generated half (Generated/Components.g.cs); this is the
// hand-written half, for giving it orders.
//
//    SteeringAgent agent = Entity.Get<SteeringAgent>();
//    agent.SteerTo(player.WorldTranslation + new Vector3(0.0f, 3.0f, 0.0f), playerVelocity);
//
// The agent moves before scripts run, so an order given in OnUpdate is acted on from the next frame.
public readonly partial struct SteeringAgent {
   // Sends it to goal, in world space. A goal that moves should come with its velocity, in metres
   // per second, and be given again every frame; without the velocity, the agent trails behind.
   public void SteerTo(Vector3 goal, Vector3 goalVelocity = default) {
      SteeringAgent agent = this;
      agent.Goal = goal;
      agent.GoalVelocity = goalVelocity;
      agent.HasGoal = true;
   }

   // Takes its goal away: it brakes, and hovers where it stops.
   public void Stop() {
      SteeringAgent agent = this;
      agent.HasGoal = false;
   }
}

}
