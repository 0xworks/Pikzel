#pragma once

#include "Pikzel/Animation/Clip.h"
#include "Pikzel/Animation/Skeleton.h"

#include <rtm/types.h>

#include <cstdint>
#include <span>
#include <vector>

// Measuring where a clip's hands and feet touch the world: when each one is planted, for how
// long, and where it is then, relative to the character's root.
//
// Gameplay that fits a move to the world needs these numbers. To warp a climb so that its hand
// lands on a ledge (see MotionWarping.h), it must know when in the clip the hand lands and where
// the hand is then, relative to the root, so that it can put the root where the hand will end up
// on the edge. Reading them by eye, frame by frame, is slow and easy to get wrong: a foot
// swinging through looks much like one landing in a still frame.
//
// A contact is found by speed. A joint is planted while it barely moves in the clip's own world,
// the space its root motion moves the character through (the root's place at the clip's first
// frame): a foot on the ground, or a hand on a ledge, stays put there while the body moves over
// it. So each frame, every watched joint is taken to that space, and its speed measured over the
// step to the next frame. The frames either end of a slow step are both planted, so a contact
// runs from the frame the joint arrives at to the last it is still at before it leaves, and
// counts if it lasts at least minDuration. The minimum duration keeps out the moment a swinging
// limb turns round, which is slow for a frame or two.
//
// Speed across the ground and speed up and down are limited separately. Hands on a ledge are
// often authored creeping up it as the body pulls up over them (UAL's 1 m climb raises its
// planted hand 2.5 cm a frame, 0.75 m/s, without moving it across at all), and a limit on the
// whole speed loose enough to allow that lets in hands swinging through slowly as well. A planted
// joint holds its place across the ground far more strictly than its height.
//
// Still is not the same as touching: a hand held out to aim, or swinging back as fast as the
// body walks on, is still too. These are candidates, for a person to read: the clip viewer and
// the asset compiler show them, and gameplay uses the numbers a person has checked.
//
// This is the usual way to find contacts in motion capture, and it needs root motion: a clip
// authored in place (a walk on a treadmill) has its planted feet sliding back under the body at
// the walking speed, so none of them is found. Height is deliberately not part of the test,
// since hands plant on ledges well above the ground.
namespace Pikzel {

struct ContactSettings {
   // Metres a second: a planted joint moves across the ground (in x and z) slower than this, and
   // up or down slower than maxVerticalSpeed.
   float maxSpeed = 0.3f;
   float maxVerticalSpeed = 1.0f;
   // Seconds a joint must stay planted for it to count as a contact.
   float minDuration = 0.1f;

   bool operator==(const ContactSettings&) const = default;
};

// One joint planted for a stretch of a clip.
struct ClipContact {
   uint16_t joint = 0;
   // The first and last frames it is planted at, inclusive, and their times in seconds.
   uint32_t startFrame = 0;
   uint32_t endFrame = 0;
   float startTime = 0.0f;
   float endTime = 0.0f;
   // Where the joint is at the start of the contact, relative to the root then: in the skeleton's
   // model space, which is the root's space. This is what a warp target is worked out from (the
   // point gameplay measured in the world, less this offset turned to the character's facing).
   // Positions are float3f rather than vector4f, which would pad the struct to 16-byte alignment.
   rtm::float3f rootOffset = {};
   // Where the joint is at the start of the contact in the clip's world: relative to where the
   // root was at the clip's first frame.
   rtm::float3f position = {};
   // The furthest the joint gets from position during the contact, in metres: how still it holds.
   float slide = 0.0f;
};

// One frame of a joint's path through a clip (see MeasureJointPath).
struct JointPathFrame {
   // Relative to the root at the frame (in model space), and in the clip's world.
   rtm::float3f rootOffset = {};
   rtm::float3f position = {};
   // How fast it moves through the clip's world from this frame to the next, in metres a second
   // (the last frame has the step before it): across the ground (in x and z), and up or down (in
   // y, negative going down).
   float speed = 0.0f;
   float verticalSpeed = 0.0f;
};

// Where the joint is at each of the clip's frames, and how fast it is going: what contacts are
// found from, for tools to show when a contact is not found where one is expected.
//
// Throws std::invalid_argument if the clip and skeleton do not have the same number of joints, or
// the joint is not one of the skeleton's.
std::vector<JointPathFrame> MeasureJointPath(const Clip& clip, const Skeleton& skeleton, uint16_t joint);

// The contacts of the joints in the clip, sorted by start frame and then by the joints' order in
// the span. Sampled at the clip's own frames.
//
// Throws std::invalid_argument if the clip and skeleton do not have the same number of joints, or
// a joint index is not one of the skeleton's.
std::vector<ClipContact> FindClipContacts(const Clip& clip, const Skeleton& skeleton, std::span<const uint16_t> joints, const ContactSettings& settings = {});

// The joints a skeleton is likely to touch the world with: those named as hands, feet or toes
// ("hand", "foot", "ball" or "toe", in any case), less their own children of the same kind, so
// that a hand is watched but not its fingers (Mixamo's "LeftHandIndex1" under "LeftHand"). A
// starting point for tools, which should let the joints be chosen.
std::vector<uint16_t> FindLikelyContactJoints(const Skeleton& skeleton);

}
