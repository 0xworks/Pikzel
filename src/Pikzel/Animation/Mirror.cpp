#include "Pikzel/Animation/Mirror.h"

#include "Pikzel/Animation/Blend.h"
#include "Pikzel/Core/Assert.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>


namespace Pikzel {

namespace {

// The reflection across x = 0 of a point or direction: (-x, y, z).
rtm::vector4f
MirrorVector(const rtm::vector4f vector) {
   return rtm::vector_mul(vector, rtm::vector_set(-1.0f, 1.0f, 1.0f, 1.0f));
}


// The reflection of a rotation: its axis, a pseudovector, becomes (x, -y, -z), and its angle is
// kept.
rtm::quatf
MirrorRotation(const rtm::quatf rotation) {
   return rtm::quat_set(rtm::quat_get_x(rotation), -rtm::quat_get_y(rotation), -rtm::quat_get_z(rotation), rtm::quat_get_w(rotation));
}

}


rtm::vqvf
MirrorTransform(const rtm::vqvf& transform) {
   return rtm::vqv_set(MirrorRotation(transform.rotation), MirrorVector(transform.translation), transform.scale);
}


void
MirrorModelPose(const Skeleton& skeleton, const std::span<const rtm::vqvf> model, const std::span<rtm::vqvf> mirrored) {
   const uint32_t jointCount = skeleton.GetJointCount();
   PKZL_CORE_ASSERT(model.size() == jointCount && mirrored.size() == jointCount, "MirrorModelPose needs model-space poses of the skeleton");
   const std::span<const uint16_t> partners = skeleton.GetMirrorJoints();
   const std::span<const rtm::vqvf> rest = skeleton.GetModelRestPose();
   for (uint32_t i = 0; i < jointCount; ++i) {
      // Joint i takes the movement its partner made from the rest pose, reflected.
      const uint16_t partner = partners[i];
      const rtm::quatf change = rtm::quat_mul(rtm::quat_conjugate(rest[partner].rotation), model[partner].rotation);
      const rtm::quatf rotation = rtm::quat_normalize(rtm::quat_mul(rest[i].rotation, MirrorRotation(change)));
      const rtm::vector4f translation = rtm::vector_add(rest[i].translation, MirrorVector(rtm::vector_sub(model[partner].translation, rest[partner].translation)));
      mirrored[i] = rtm::vqv_set(rotation, translation, model[partner].scale);
   }
}


void
MirrorPose(const Skeleton& skeleton, const std::span<rtm::vqvf> pose, const std::span<rtm::vqvf> scratch) {
   const uint32_t jointCount = skeleton.GetJointCount();
   PKZL_CORE_ASSERT(pose.size() == jointCount && scratch.size() >= 2 * jointCount, "MirrorPose needs a pose of the skeleton and two transforms of scratch per joint");
   const std::span<rtm::vqvf> model = scratch.first(jointCount);
   const std::span<rtm::vqvf> mirrored = scratch.subspan(jointCount, jointCount);
   LocalToModel(skeleton, pose, model);
   MirrorModelPose(skeleton, model, mirrored);

   // Back to joint-local space, each joint relative to its mirrored parent, keeping its own
   // scale (see Mirror.h). Read from the partners' local scales before pose is overwritten.
   const std::span<const uint16_t> parents = skeleton.GetParents();
   const std::span<const uint16_t> partners = skeleton.GetMirrorJoints();
   for (uint32_t i = 0; i < jointCount; ++i) {
      model[i] = rtm::vqv_set(rtm::quat_identity(), rtm::vector_zero(), pose[partners[i]].scale);
   }
   for (uint32_t i = 0; i < jointCount; ++i) {
      const rtm::vqvf local = parents[i] == NoParent ? mirrored[i] : rtm::vqv_mul(mirrored[i], rtm::vqv_inverse(mirrored[parents[i]]));
      pose[i] = rtm::vqv_set(rtm::quat_normalize(local.rotation), local.translation, model[i].scale);
   }
}


void
MirrorAdditivePose(const Skeleton& skeleton, const std::span<rtm::vqvf> pose, const std::span<rtm::vqvf> scratch) {
   const std::span<const rtm::vqvf> rest = skeleton.GetRestPose();
   ApplyAdditive(rest, pose, 1.0f, {}, pose);
   MirrorPose(skeleton, pose, scratch);
   // The rest pose taken out again, as MakeAdditiveClip takes out its reference: d = a * inverse(r)
   // in the usual order, which rtm::quat_mul writes the other way round.
   for (std::size_t i = 0; i < pose.size(); ++i) {
      const rtm::quatf rotation = rtm::quat_normalize(rtm::quat_mul(rtm::quat_conjugate(rest[i].rotation), pose[i].rotation));
      pose[i] = rtm::vqv_set(rotation, rtm::vector_sub(pose[i].translation, rest[i].translation), rtm::vector_div(pose[i].scale, rest[i].scale));
   }
}

}
