#pragma once

#include "Pikzel/Scene/Entity.h"

#include <vector>

namespace Pikzel {

class Scene;

// Decides which camera a scene is seen from while the game runs.
//
// A scene starts out seen through its primary camera (see FindPrimaryCamera). Anything that
// wants the view for a while, such as a cutscene, a vehicle or a death camera, pushes its own
// camera, and removes it when it is done. The active camera is the one pushed most recently
// that is still pushed, or the primary camera when none is.
//
// Why a stack, rather than priorities or one "active" flag? A system that switches cameras
// knows only about its own camera. With priorities it would have to know what numbers the other
// systems use, to pick one above or below them; with a single flag it would have to remember
// which camera was active before, to switch back, and two overlapping switches would undo each
// other. A stack needs neither: each system pushes and removes its own camera, and the most
// recent request wins.
//
// Cameras are removed by entity rather than popped off the top, because requests do not always
// end in the order they began. A player who enters a vehicle (push the vehicle's camera), sees a
// cutscene start (push its camera), and leaves the vehicle during it, removes the vehicle's
// camera from under the cutscene's, and the cutscene keeps the view. Popping would have removed
// the cutscene's camera instead.
//
// The stack is runtime state, not part of the scene: it is not saved, so a scene never loads
// part way through a cutscene, and an editor clears it when play stops, since stopping restores
// the scene's entities but not anything kept outside them. The scene's data (the cameras
// themselves, and which is primary) stays in Camera components.
class CameraSystem {
public:
   // Makes camera the active camera until it is removed or another is pushed. A camera already
   // pushed moves to the top. camera should have a Camera component; one that does not (or
   // loses it, or is destroyed) is passed over until it is removed.
   void Push(Entity camera);

   // Withdraws camera's request for the view, wherever it is in the stack. Does nothing if it is
   // not pushed.
   void Remove(Entity camera);

   // Forgets every pushed camera, returning the view to the primary camera: for when play stops
   // or the scene is replaced.
   void Clear();

   // The camera the scene is seen from: the most recently pushed camera still valid in scene
   // with a Camera component, or else the scene's primary camera. Null if the scene has no
   // camera.
   Entity GetActiveCamera(const Scene& scene) const;

   // The pushed cameras, oldest first, for tools to show.
   const std::vector<Entity>& GetStack() const;

private:
   // Oldest first, so the active camera is found from the back. The stack is a handful of
   // entries at most, so a vector searched from end to end is all it needs.
   std::vector<Entity> m_Stack;
};

}
