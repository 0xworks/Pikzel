#pragma once

#include "PikzelEd/Panels/Panel.h"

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
// Scrubbing sets the time directly. Once clips have root motion and events, setting the time
// will produce neither, so that dragging through a clip does not move the character or play
// its footsteps (see docs/AnimationBrief.md).
class TimelinePanel final : public Panel {
public:
   // Clips are found through animation, which must outlive the panel.
   explicit TimelinePanel(AnimationSystem& animation);

protected:
   void OnImGui(EditorContext& context) override;

private:
   AnimationSystem& m_Animation;
};

}
