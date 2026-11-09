#pragma once

#include "Pikzel/Scene/Entity.h"
#include "PikzelEd/Panels/Panel.h"

#include <string>

namespace Pikzel {

class AnimationSystem;

// Controls the clip playing on the selected character: play forwards or backwards, pause,
// step a frame at a time, and scrub through it.
//
// The character is the Animator on the selected entity, or on the nearest entity above it,
// so that selecting a character's mesh shows its clip. The panel changes only the Animator's
// runtime state (Animator::Time and PlaybackRate), not its saved fields: pausing to look at
// a pose is not an edit of the scene, and is not undone. The speed and looping that the scene
// saves are edited in the properties panel.
//
// Scrubbing sets the time directly, which produces no root motion and fires no events, so that
// dragging through a clip does not move the character or play its footsteps. The clip's events
// are marked on the timeline, and the panel shows the last one played past.
//
// The editor does not apply root motion while a scene is being edited, since moving
// characters would change the scene being saved (see AnimationSystem::ApplyRootMotion). A
// clip with root motion plays in place, and the panel says how far it would move.
class TimelinePanel final : public Panel {
public:
   // Clips are found through animation, which must outlive the panel.
   explicit TimelinePanel(AnimationSystem& animation);

protected:
   void OnImGui(EditorContext& context) override;

private:
   AnimationSystem& m_Animation;
   // The last event the character's clip passed, for showing, and which character that was.
   std::string m_LastEvent;
   Entity m_LastEventEntity;
};

}
