#pragma once

#include "Pikzel/Animation/Clip.h"
#include "Pikzel/Animation/Playback.h"
#include "Pikzel/Animation/Skeleton.h"

#include <rtm/types.h>

#include <cstdint>
#include <optional>

// Motion warping: bending a clip's root motion so that it ends where the world needs it to.
//
// A climb authored onto a 1 m wall puts the character's hands on the edge of a 1 m wall, and
// root motion moves the character exactly as far as the clip did. Walls in a game are not all
// 1 m, and the character does not start every climb exactly where the animator stood. Motion
// warping keeps the clip's pose and changes only where its root motion takes the character:
// over a stretch of the clip, a warp window (ClipWarpWindow), the motion is adjusted so that
// when the window ends the character is at a target that gameplay measured in the world, such
// as the top of the wall it is climbing. The hands then arrive on the real edge, and IK only
// has the last few centimetres to make up, rather than the clip being wrong by a metre.
//
// The adjustment is worked out afresh every update, from where the character is now, rather
// than planned once when the window starts. Each update compares where the rest of the window
// would take the character, played as authored, with where the target is. The difference is
// the error still to be made up, and this update makes up a share of it. Doing it this way
// costs little (the window is a few dozen frames), and copes with anything that disturbs the
// plan: a target that moves (a ledge on a moving platform), a character controller that stops
// the character short of where root motion wanted it, or a frame rate that changes.
//
// How the error is shared out decides how the warp looks. Sharing it evenly over time slides
// the character while its feet are planted. Instead, along each axis, the share follows the
// clip's own movement along that axis: an update in which the clip moves 10% of the distance
// it has left to go along an axis makes up 10% of the error along that axis. A climb that
// pauses with its hands on the edge then also pauses its warp, and one authored 1 m high and
// played on a 1.3 m wall rises 30% faster wherever it rises, which is what an animator scaling
// the curve by hand would do. Where the clip barely moves along an axis but the error is large
// (a vault authored straight ahead, aimed a little to the side), following the clip would make
// up the error in the few frames where noise in the clip moves it, so time is mixed in, in
// proportion to the error: the measure along each axis is the clip's movement plus the error
// spread evenly over the time left. Movement that is large next to the error dominates, and
// an axis the clip does not move along is made up evenly over time. Rotation is shared the
// same way, by the angle the clip turns through. Every share reaches 1 on the update that
// reaches the window's end, so the character arrives on the target exactly, whatever happened
// before.
//
// Translation is made up along the axes of the character's own space at the start of each
// update, so "up" is the character's up and a warp's sideways part is its own sideways.
//
// The alternative most often described is to scale the window's motion once, when it starts,
// by how far the target is compared with the authored motion (Unreal's "Scale" warp). It is
// simpler, but cannot recover from anything that disturbs the plan, and divides by zero on an
// axis the clip does not move along. Skewing the whole path towards the target (Unreal's "Skew
// Warp") is smoother for long windows that turn, at the cost of a good deal more mathematics.
// The per-axis share here was preferred as the simplest scheme that is exact at the end,
// follows the clip's own timing, and needs no special cases.
//
// Root motion is in the skeleton's model space (see RootMotion.h), and so are targets given
// here: relative to where the character is at the start of the update.
//
// Contacts
// --------
// Gameplay rarely knows where the character should stand when a move lands. It knows where the
// world is: the edge of the step, the top of the wall. What it wants is for the foot, or the
// hand, to land there, and where the root must be for that depends on the clip: how far ahead
// of the root the foot is on the frame it lands (see ClipContacts.h). A window may name that
// joint (ClipWarpWindow::contactJoint), and the import measures its offset from the root at the
// window's end (MeasureWarpContacts). The target is then where the joint should land, and the
// root's target is worked out from it each update: the joint's offset, turned to the way the
// character will face when the window ends, taken off the joint's target. Facing is the target's
// if the window turns the character, and otherwise the clip's own, from now to the window's end.
//
// Keeping the offset with the clip, rather than in gameplay code, means a clip can be retimed or
// reimported, or retargeted onto a character of other proportions, and the move still lands its
// foot on the step: the offset is measured again from the clip that plays.
namespace Pikzel {

// The first of the clip's warp windows that the span of playback is in, as an index into
// clip.GetWarpWindows(). A window is in the span if the span starts before the window ends
// and ends at or after the window starts. Only forwards playback without wrapping is warped:
// a warp window marks a one-off move (a vault, a climb), not something in a loop, and a span
// that wraps or goes backwards gives nothing.
std::optional<uint32_t> FindWarpWindow(const Clip& clip, const PlaybackSpan& span);

// The root motion of one update with the clip's warp window applied (see above).
//
// motion is the update's root motion as played: usually the clip's own over span, but it may
// be blended with other clips, as when an animation graph cross-fades into the warped clip.
// The error to make up is measured with the window's clip alone, so the character reaches the
// target exactly only if the clip plays at full weight on the update that ends the window.
//
// target is where the character should be when the window ends, and which way it should face,
// in the skeleton's model space as the character stands at the start of the span. Its scale
// is ignored. For a window with a contact joint, its translation is where that joint should be
// instead (see "Contacts" above). A window that does not warp translation, or rotation, leaves that part of motion
// as it is.
//
// For a clip played mirrored (see Mirror.h), isMirrored says so: motion is then the mirrored
// clip's, and the window's own movement and its contact's offset are mirrored to match, so that
// the contact is the other side's joint (the left foot for a window authored on the right).
//
// Returns motion unchanged if the clip has no root motion, or the span is not in the window
// (see FindWarpWindow).
rtm::vqvf WarpRootMotion(const Clip& clip, const ClipWarpWindow& window, const PlaybackSpan& span, const rtm::vqvf& motion, const rtm::vqvf& target, bool isMirrored = false);

// The clip with the contactOffset of each of its warp windows that names a contact joint
// measured: where the joint is at the window's end, relative to the root, as skeleton (the
// clip's) poses it. Windows with no contact joint get a zero offset.
//
// Throws std::invalid_argument if the clip and skeleton do not have the same number of joints,
// or a window names a joint the skeleton does not have.
Clip MeasureWarpContacts(const Clip& clip, const Skeleton& skeleton);

}
