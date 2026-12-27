#include "PikzelAssetPipeline/ModelSplitter.h"
#include "Pikzel/Animation/ClipContacts.h"
#include "Pikzel/Animation/MotionWarping.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/Core/Log.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <limits>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace Pikzel {

namespace {

// Hands out the keys sub-assets' ids are derived from, making each one unique (see
// SplitModel).
class KeyMaker {
public:
   std::string MakeKey(const std::string_view kind, const std::string& name, const std::size_t index) {
      if (name.empty()) {
         return std::format("{}/#{}", kind, index);
      }
      std::string key = std::format("{}/{}", kind, name);
      const uint32_t earlierUses = m_UseCounts[key]++;
      if (earlierUses > 0) {
         key += std::format("#{}", earlierUses);
      }
      return key;
   }

private:
   std::map<std::string, uint32_t, std::less<>> m_UseCounts;
};


template<typename T>
ImportedAsset<T>
MakeSubAsset(const AssetId sourceId, std::string key, T asset) {
   const AssetId id = DeriveGuid(sourceId, key);
   return {.id = id, .key = std::move(key), .asset = std::move(asset)};
}


std::optional<AssetId>
MapIndex(const std::optional<uint32_t> index, const std::vector<AssetId>& ids) {
   if (!index) {
      return std::nullopt;
   }
   return ids[*index];
}


// Copies a mesh's submeshes out of the model's shared vertex and index arrays into arrays
// of its own. Indices count from their submesh's first vertex, so they are copied as they
// are; only each submesh's offsets change.
MeshAsset
ExtractMesh(const ModelData& model, const MeshData& mesh, const std::vector<AssetId>& materialIds) {
   MeshAsset result{.name = mesh.name, .bounds = mesh.bounds};
   for (const SubmeshData& submesh : mesh.submeshes) {
      MeshSubmesh& extracted = result.submeshes.emplace_back(MeshSubmesh{
         .firstIndex = static_cast<uint32_t>(result.indices.size()),
         .indexCount = submesh.indexCount,
         .baseVertex = static_cast<uint32_t>(result.vertices.size()),
         .vertexCount = submesh.vertexCount,
         .material = MapIndex(submesh.material, materialIds),
         .bounds = submesh.bounds,
      });
      const auto firstVertex = model.vertices.begin() + submesh.baseVertex;
      result.vertices.insert(result.vertices.end(), firstVertex, firstVertex + extracted.vertexCount);
      const auto firstIndex = model.indices.begin() + submesh.firstIndex;
      result.indices.insert(result.indices.end(), firstIndex, firstIndex + extracted.indexCount);
   }
   return result;
}


// The skinning data of a mesh's vertices, in the same order ExtractMesh puts the vertices.
std::vector<SkinVertex>
ExtractSkinVertices(const ModelData& model, const MeshData& mesh) {
   std::vector<SkinVertex> result;
   for (const SubmeshData& submesh : mesh.submeshes) {
      const auto first = model.skinVertices.begin() + submesh.baseVertex;
      result.insert(result.end(), first, first + submesh.vertexCount);
   }
   return result;
}


// The skeletons a model's skins need, as the nodes each is made from, in joint order.
struct SkeletonPlan {
   std::vector<std::vector<uint32_t>> jointNodes;
   // For each node that is a joint: which skeleton, and which joint of it.
   std::vector<std::optional<std::pair<uint32_t, uint16_t>>> joints;
};


// The nodes from node up to the root, starting with node itself. glTF forbids cycles; the
// length limit stops a malformed file from looping forever.
std::vector<uint32_t>
GetAncestry(const ModelData& model, uint32_t node) {
   std::vector<uint32_t> path = {node};
   while (model.nodes[node].parent && path.size() <= model.nodes.size()) {
      node = *model.nodes[node].parent;
      path.push_back(node);
   }
   return path;
}


// Works out which nodes become skeletons (see SplitModel).
//
// A skin needs its joints and the nodes connecting them, up to their lowest common ancestor:
// the skeleton's root. Any node on the path from a joint up to that root is a joint too,
// even if no vertex is bound to it, since the joints below it move with it. Marking those
// nodes for every skin, and then joining marked nodes that are separated only by unmarked
// ones (a head's skin rooted at the neck, under a body's skin that stops at the chest), gives
// a set of nodes whose connected pieces are the skeletons.
SkeletonPlan
PlanSkeletons(const ModelData& model) {
   std::vector<bool> isJoint(model.nodes.size(), false);
   for (const SkinData& skin : model.skins) {
      if (skin.joints.empty()) {
         continue;
      }
      // The lowest common ancestor is the deepest node of the first joint's ancestry (read
      // from the root down) that is in every other joint's ancestry too.
      std::vector<uint32_t> common = GetAncestry(model, skin.joints.front());
      std::ranges::reverse(common);
      for (const uint32_t joint : skin.joints) {
         std::vector<uint32_t> ancestry = GetAncestry(model, joint);
         std::ranges::reverse(ancestry);
         std::size_t shared = 0;
         while (shared < common.size() && shared < ancestry.size() && common[shared] == ancestry[shared]) {
            ++shared;
         }
         common.resize(shared);
      }
      if (common.empty()) {
         throw std::runtime_error(std::format("Skin '{}' has joints with no common ancestor", skin.name));
      }
      const uint32_t root = common.back();
      for (const uint32_t joint : skin.joints) {
         for (const uint32_t node : GetAncestry(model, joint)) {
            isJoint[node] = true;
            if (node == root) {
               break;
            }
         }
      }
   }

   // Joins joints separated only by nodes that are not joints, by making those joints too.
   for (uint32_t node = 0; node < model.nodes.size(); ++node) {
      if (!isJoint[node]) {
         continue;
      }
      const std::vector<uint32_t> ancestry = GetAncestry(model, node);
      const auto jointAbove = std::find_if(ancestry.begin() + 1, ancestry.end(), [&](const uint32_t ancestor) {
         return isJoint[ancestor];
      });
      if (jointAbove != ancestry.end()) {
         for (auto it = ancestry.begin() + 1; it != jointAbove; ++it) {
            isJoint[*it] = true;
         }
      }
   }

   // Each joint whose parent is not a joint roots a skeleton. Its joints are listed depth
   // first, so that every parent comes before its children.
   SkeletonPlan plan;
   plan.joints.resize(model.nodes.size());
   for (uint32_t root = 0; root < model.nodes.size(); ++root) {
      if (!isJoint[root] || (model.nodes[root].parent && isJoint[*model.nodes[root].parent])) {
         continue;
      }
      const auto skeleton = static_cast<uint32_t>(plan.jointNodes.size());
      std::vector<uint32_t>& jointNodes = plan.jointNodes.emplace_back();
      std::vector<uint32_t> stack = {root};
      while (!stack.empty()) {
         const uint32_t node = stack.back();
         stack.pop_back();
         if (plan.joints[node]) {
            continue;
         }
         if (jointNodes.size() >= MaxJointCount) {
            throw std::runtime_error(std::format("A skeleton has more than {} joints", MaxJointCount));
         }
         plan.joints[node] = std::pair(skeleton, static_cast<uint16_t>(jointNodes.size()));
         jointNodes.push_back(node);
         for (const uint32_t child : model.nodes[node].children | std::views::reverse) {
            if (isJoint[child]) {
               stack.push_back(child);
            }
         }
      }
   }
   return plan;
}


// Binds each skinned mesh to its skeleton, with the skin of the first node that places it.
// Meshes that no node places with a skin are left unbound, and drawn as they are.
std::vector<std::optional<MeshSkin>>
BindSkins(const ModelData& model, const SkeletonPlan& plan, const std::vector<AssetId>& skeletonIds) {
   std::vector<std::optional<MeshSkin>> skins(model.meshes.size());
   std::vector<std::optional<uint32_t>> boundWith(model.meshes.size());
   for (const NodeData& node : model.nodes) {
      if (!node.mesh || !node.skin || !model.meshes[*node.mesh].isSkinned) {
         continue;
      }
      const uint32_t mesh = *node.mesh;
      if (boundWith[mesh]) {
         if (*boundWith[mesh] != *node.skin) {
            PKZL_CORE_LOG_WARN("Mesh '{}' is placed with two different skins. It is bound with the first.", model.meshes[mesh].name);
         }
         continue;
      }
      const SkinData& skin = model.skins[*node.skin];
      if (skin.joints.empty()) {
         continue;
      }
      boundWith[mesh] = *node.skin;

      // Every joint of a skin is in the same skeleton: PlanSkeletons made it to contain them
      // all.
      MeshSkin meshSkin;
      meshSkin.skeleton = skeletonIds[plan.joints[skin.joints.front()]->first];
      for (const uint32_t joint : skin.joints) {
         meshSkin.joints.push_back(plan.joints[joint]->second);
      }
      meshSkin.inverseBindMatrices = skin.inverseBindMatrices;
      meshSkin.vertices = ExtractSkinVertices(model, model.meshes[mesh]);
      skins[mesh] = std::move(meshSkin);
   }
   return skins;
}

// The channels driving one joint, indexed by AnimationPath; null where nothing drives that
// part of the joint.
using JointChannels = std::array<const AnimationChannelData*, 3>;


// A joint's frames, resampled from the channels driving it: for each AnimationPath, a value
// per frame, or none where no channel drives that part of the joint. Rotations are kept as
// vectors (x, y, z, w) like the rest, until they are packed into a clip.
using JointFrames = std::array<std::vector<rtm::vector4f>, 3>;


// Resamples the channels driving a skeleton's joints at frameCount frames over duration
// seconds from start. A skeleton whose root is a root node of the model is scaled with the
// model (see SplitModel), so its root joint's translation and scale are scaled by rootScale
// to match.
std::vector<JointFrames>
ResampleJoints(const std::span<const JointChannels> joints, const float start, const float duration, const uint32_t frameCount, const float rootScale) {
   std::vector<JointFrames> result(joints.size());
   for (std::size_t joint = 0; joint < joints.size(); ++joint) {
      for (const AnimationPath path : {AnimationPath::Translation, AnimationPath::Rotation, AnimationPath::Scale}) {
         const AnimationChannelData* channel = joints[joint][static_cast<std::size_t>(path)];
         if (channel == nullptr) {
            continue;
         }
         std::vector<rtm::vector4f>& frames = result[joint][static_cast<std::size_t>(path)];
         frames.resize(frameCount);
         for (uint32_t frame = 0; frame < frameCount; ++frame) {
            const float time = frameCount == 1 ? start : start + duration * static_cast<float>(frame) / static_cast<float>(frameCount - 1);
            frames[frame] = SampleAnimationChannel(*channel, time);
         }
         if (path != AnimationPath::Rotation && joint == 0 && rootScale != 1.0f) {
            for (rtm::vector4f& frame : frames) {
               frame = rtm::vector_mul(frame, rootScale);
            }
         }
      }
   }
   return result;
}


// The rotation from a skeleton's model space, the space of the node its root joint hangs from,
// to the model's: the rotations of that node and each of its ancestors, combined. Importers
// often put an axis change there, on an "Armature" node (ufbx's conversion from an FBX file's
// z-up to y-up goes on the scene's root nodes, and some glTF exporters leave a skeleton lying
// on its back), so the skeleton's own axes need not be the model's.
rtm::quatf
GetSkeletonOrientation(const ModelData& model, const uint32_t rootJointNode) {
   const std::vector<uint32_t> ancestry = GetAncestry(model, rootJointNode);
   rtm::quatf orientation = rtm::quat_identity();
   // Up the hierarchy from the root joint's parent, each ancestor applied after the ones below it.
   for (const uint32_t node : ancestry | std::views::drop(1)) {
      orientation = rtm::quat_mul(orientation, model.nodes[node].localTransform.rotation);
   }
   return rtm::quat_normalize(orientation);
}


// The rotation and scale from a skeleton's model space to the world's, for a model placed as it is:
// its orientation, and the scales of the same nodes, where importers put a change of units. A root
// joint that is one of the model's root nodes has the import scale in its own frames already (see
// ResampleJoints); otherwise the scale is on a node above it.
rtm::vqvf
GetSkeletonPlacement(const ModelData& model, const uint32_t rootJointNode, const float importScale) {
   const std::vector<uint32_t> ancestry = GetAncestry(model, rootJointNode);
   rtm::vector4f scale = rtm::vector_set(ancestry.size() > 1 ? importScale : 1.0f);
   for (const uint32_t node : ancestry | std::views::drop(1)) {
      scale = rtm::vector_mul(scale, model.nodes[node].localTransform.scale);
   }
   return rtm::vqv_set(GetSkeletonOrientation(model, rootJointNode), rtm::vector_zero(), scale);
}


// Takes root motion out of one joint of a skeleton's frames (see ExtractRootMotion), and
// returns the root track. The joint's movement is measured in model space, so its ancestors'
// frames are needed too; parts of a joint no channel drives are at rest. The joint's rotation
// and translation are rewritten for every frame, and its scale left alone.
//
// The mask's axes and yaw are the model's (y up), but the track is in the skeleton's model
// space, where the runtime plays it, and the two can be turned from one another (see
// GetSkeletonOrientation). So the movement is measured turned by orientation, the rotation
// from the skeleton's space to the model's, and the track turned back. With U that rotation, a
// motion R measured in the model's orientation moves a point p of the skeleton to
// p U R inverse(U), so the skeleton's track is U then R then inverse(U).
std::vector<rtm::vqvf>
ExtractClipRootMotion(std::vector<JointFrames>& frames, const Skeleton& skeleton, const uint16_t joint, const RootMotionMask& mask, const uint32_t frameCount, const rtm::quatf orientation) {
   const auto getLocal = [&](const uint16_t index, const uint32_t frame) {
      const rtm::vqvf& rest = skeleton.GetRestPose()[index];
      const auto& rotations = frames[index][static_cast<std::size_t>(AnimationPath::Rotation)];
      const auto& translations = frames[index][static_cast<std::size_t>(AnimationPath::Translation)];
      const auto& scales = frames[index][static_cast<std::size_t>(AnimationPath::Scale)];
      return rtm::vqv_set(
         rotations.empty() ? rest.rotation : rtm::quat_normalize(rtm::vector_to_quat(rotations[frame])),
         translations.empty() ? rest.translation : translations[frame],
         scales.empty() ? rest.scale : scales[frame]
      );
   };

   const rtm::vqvf toModel = rtm::vqv_set(orientation, rtm::vector_zero(), rtm::vector_set(1.0f));
   std::vector<rtm::vqvf> jointFrames(frameCount);
   std::vector<rtm::vqvf> parentFrames(frameCount, rtm::vqv_identity());
   const std::span<const uint16_t> parents = skeleton.GetParents();
   for (uint32_t frame = 0; frame < frameCount; ++frame) {
      jointFrames[frame] = getLocal(joint, frame);
      // Up the hierarchy, each ancestor applied after the ones below it, and then the turn to
      // the model's axes.
      for (uint16_t ancestor = parents[joint]; ancestor != NoParent; ancestor = parents[ancestor]) {
         parentFrames[frame] = rtm::vqv_mul(parentFrames[frame], getLocal(ancestor, frame));
      }
      parentFrames[frame] = rtm::vqv_mul(parentFrames[frame], toModel);
   }

   // ExtractRootMotion writes each joint frame back relative to its parent frame, which
   // includes the turn, so the joint frames come back in the skeleton's own space.
   std::vector<rtm::vqvf> track = ExtractRootMotion(jointFrames, parentFrames, mask);
   const rtm::vqvf fromModel = rtm::vqv_inverse(toModel);
   for (rtm::vqvf& root : track) {
      root = rtm::vqv_normalize(rtm::vqv_mul(rtm::vqv_mul(toModel, root), fromModel));
   }

   std::vector<rtm::vector4f>& rotations = frames[joint][static_cast<std::size_t>(AnimationPath::Rotation)];
   std::vector<rtm::vector4f>& translations = frames[joint][static_cast<std::size_t>(AnimationPath::Translation)];
   rotations.resize(frameCount);
   translations.resize(frameCount);
   for (uint32_t frame = 0; frame < frameCount; ++frame) {
      rotations[frame] = rtm::quat_to_vector(jointFrames[frame].rotation);
      translations[frame] = jointFrames[frame].translation;
   }
   return track;
}


// Packs resampled frames into a clip: a track that never changes is kept as a single value,
// and one no channel drives as none.
Clip
PackClip(std::vector<JointFrames> joints, const float duration, const uint32_t frameCount, std::vector<rtm::vqvf> rootMotion, std::vector<ClipEvent> events, std::vector<ClipWarpWindow> warpWindows) {
   std::vector<ClipJoint> clipJoints(joints.size());
   std::vector<rtm::quatf> rotations;
   std::vector<rtm::vector4f> translations;
   std::vector<rtm::vector4f> scales;

   for (std::size_t joint = 0; joint < joints.size(); ++joint) {
      for (const AnimationPath path : {AnimationPath::Translation, AnimationPath::Rotation, AnimationPath::Scale}) {
         std::vector<rtm::vector4f>& frames = joints[joint][static_cast<std::size_t>(path)];
         if (frames.empty()) {
            continue;
         }
         if (path == AnimationPath::Rotation) {
            // q and -q are the same rotation. Keeping each frame on the same side as the one
            // before means that interpolating between frames, and checking whether they are
            // all the same, both see the rotation rather than its sign.
            for (std::size_t frame = 1; frame < frames.size(); ++frame) {
               if (rtm::vector_dot(frames[frame], frames[frame - 1]) < 0.0f) {
                  frames[frame] = rtm::vector_neg(frames[frame]);
               }
            }
         }

         // A track that never changes is kept as a single value.
         const bool isConstant = std::ranges::all_of(frames, [&](const rtm::vector4f frame) {
            return rtm::vector_all_near_equal(frame, frames.front(), 1e-6f);
         });
         const uint32_t count = isConstant ? 1 : frameCount;
         switch (path) {
            case AnimationPath::Translation:
               clipJoints[joint].translation = {.first = static_cast<uint32_t>(translations.size()), .count = count};
               translations.insert(translations.end(), frames.begin(), frames.begin() + count);
               break;
            case AnimationPath::Rotation:
               clipJoints[joint].rotation = {.first = static_cast<uint32_t>(rotations.size()), .count = count};
               for (uint32_t frame = 0; frame < count; ++frame) {
                  rotations.push_back(rtm::vector_to_quat(frames[frame]));
               }
               break;
            case AnimationPath::Scale:
               clipJoints[joint].scale = {.first = static_cast<uint32_t>(scales.size()), .count = count};
               scales.insert(scales.end(), frames.begin(), frames.begin() + count);
               break;
         }
      }
   }
   return Clip(duration, frameCount, std::move(clipJoints), std::move(rotations), std::move(translations), std::move(scales), std::move(rootMotion), std::move(events), false, std::move(warpWindows));
}


// The clip's events from its settings, with any outside the clip moved to its nearest end.
std::vector<ClipEvent>
MakeClipEvents(const ClipImportSettings* settings, const std::string& clipName, const float duration) {
   std::vector<ClipEvent> events;
   if (settings == nullptr) {
      return events;
   }
   for (ClipEvent event : settings->events) {
      if (!(event.time >= 0.0f && event.time <= duration)) {
         const float time = event.time > duration ? duration : 0.0f;
         PKZL_CORE_LOG_WARN("Event '{}' of clip '{}' is at {} seconds, outside the clip's {}. It is moved to {}.", event.name, clipName, event.time, duration, time);
         event.time = time;
      }
      events.push_back(std::move(event));
   }
   return events;
}


// The clip's warp windows from its settings, cut to the clip where they reach outside it. A
// window that ends before it starts is left out, as there is no telling which end was meant.
std::vector<ClipWarpWindow>
MakeClipWarpWindows(const ClipImportSettings* settings, const std::string& clipName, const float duration) {
   std::vector<ClipWarpWindow> windows;
   if (settings == nullptr) {
      return windows;
   }
   for (ClipWarpWindow window : settings->warpWindows) {
      if (!(window.startTime <= window.endTime)) {
         PKZL_CORE_LOG_WARN("Warp window '{}' of clip '{}' runs from {} to {} seconds, ending before it starts. It is left out.", window.name, clipName, window.startTime, window.endTime);
         continue;
      }
      const float startTime = std::clamp(window.startTime, 0.0f, duration);
      const float endTime = std::clamp(window.endTime, 0.0f, duration);
      if (startTime != window.startTime || endTime != window.endTime) {
         PKZL_CORE_LOG_WARN("Warp window '{}' of clip '{}' runs from {} to {} seconds, outside the clip's {}. It is cut to {} to {}.", window.name, clipName, window.startTime, window.endTime, duration, startTime, endTime);
      }
      window.startTime = startTime;
      window.endTime = endTime;
      windows.push_back(std::move(window));
   }
   return windows;
}


// The clip with its warp windows' contacts measured (see "Contacts" in MotionWarping.h). A window
// whose contact joint the skeleton does not have is warned of, and aims the root instead.
Clip
MeasureClipContacts(const Clip& clip, const Skeleton& skeleton, const std::string& clipName) {
   if (std::ranges::all_of(clip.GetWarpWindows(), [](const ClipWarpWindow& window) {
          return window.contactJoint.empty();
       })) {
      return clip;
   }
   std::vector<ClipWarpWindow> windows(clip.GetWarpWindows().begin(), clip.GetWarpWindows().end());
   for (ClipWarpWindow& window : windows) {
      if (!window.contactJoint.empty() && !skeleton.FindJoint(window.contactJoint)) {
         PKZL_CORE_LOG_WARN("Warp window '{}' of clip '{}' reaches for the contact of joint '{}', which its skeleton does not have. Its target is for the root instead.", window.name, clipName, window.contactJoint);
         window.contactJoint.clear();
      }
   }
   return MeasureWarpContacts(ReplaceWarpWindows(clip, std::move(windows)), skeleton);
}


// The clip's curves: those its settings give, and its feet's, unless it is to be additive, when a
// foot's place is only a difference from another. clip still has its root motion. placement is from
// GetSkeletonPlacement.
std::vector<ClipCurve>
MakeClipCurves(const Clip& clip, const Skeleton& skeleton, const rtm::vqvf& placement, const ClipImportSettings* settings, const std::string& clipName, const bool areFootPlantCurvesMade) {
   std::vector<ClipCurve> curves;
   const auto hasCurve = [&](const std::string& name) {
      return std::ranges::contains(curves, name, &ClipCurve::name);
   };
   if (settings != nullptr) {
      for (const KeyedCurve& curve : settings->curves) {
         if (hasCurve(curve.name)) {
            PKZL_CORE_LOG_WARN("Clip '{}' has more than one curve named '{}'. Only the first is kept.", clipName, curve.name);
            continue;
         }
         curves.push_back(MakeClipCurve(curve, clip.GetDuration(), clip.GetFrameCount()));
      }
   }
   if (areFootPlantCurvesMade && (settings == nullptr || !settings->additive)) {
      for (ClipCurve& curve : MakeFootPlantCurves(clip, skeleton, {}, placement)) {
         if (!hasCurve(curve.name)) {
            curves.push_back(std::move(curve));
         }
      }
   }
   return curves;
}


// The reference pose an additive clip's differences are taken from (see AdditiveSettings), one
// joint-local transform per joint of its skeleton.
std::vector<rtm::vqvf>
FindAdditiveReference(const ImportedAsset<ClipAsset>& clip, const AdditiveSettings& settings, const ImportedModel& model) {
   const auto skeleton = std::ranges::find(model.skeletons, clip.asset.skeleton, &ImportedAsset<SkeletonAsset>::id);
   PKZL_CORE_ASSERT(skeleton != model.skeletons.end());
   const Skeleton& joints = skeleton->asset.skeleton;
   std::vector<rtm::vqvf> pose(joints.GetRestPose().begin(), joints.GetRestPose().end());
   if (settings.reference == AdditiveReference::RestPose) {
      return pose;
   }

   const std::string& name = settings.clip.empty() ? clip.asset.name : settings.clip;
   const auto reference = std::ranges::find_if(model.clips, [&](const ImportedAsset<ClipAsset>& other) {
      return other.asset.name == name && other.asset.skeleton == clip.asset.skeleton;
   });
   if (reference == model.clips.end()) {
      PKZL_CORE_LOG_WARN("Clip '{}' is made additive against a frame of clip '{}', but there is no clip of that name for its skeleton. The rest pose is used instead.", clip.asset.name, name);
      return pose;
   }
   const Clip& source = reference->asset.clip;
   SampleClip(source, joints, std::clamp(settings.time, 0.0f, source.GetDuration()), pose);
   return pose;
}


// Makes the clips whose settings say so additive. Every reference pose is found before any clip
// is changed, so that a clip used as another's reference is sampled as it was imported, even if
// it is made additive itself.
void
MakeAdditiveClips(const ModelImportSettings& settings, ImportedModel& result) {
   std::vector<std::pair<std::size_t, std::vector<rtm::vqvf>>> references;
   for (std::size_t i = 0; i < result.clips.size(); ++i) {
      const auto clipSettings = settings.clips.find(result.clips[i].asset.name);
      if (clipSettings != settings.clips.end() && clipSettings->second.additive) {
         references.emplace_back(i, FindAdditiveReference(result.clips[i], *clipSettings->second.additive, result));
      }
   }
   for (const auto& [index, reference] : references) {
      Clip& clip = result.clips[index].asset.clip;
      clip = MakeAdditiveClip(clip, reference);
   }
}


// Turns the model's animations into clips (see SplitModel), adding each to its skeleton's
// list in the model asset.
void
MakeClips(const ModelData& model, const SkeletonPlan& plan, const AssetId sourceId, const ModelImportSettings& settings, KeyMaker& keys, ImportedModel& result) {
   ModelAsset& modelAsset = result.model.asset;
   const float sampleRate = std::clamp(settings.clipSampleRate, 1.0f, 1000.0f);
   std::set<std::string, std::less<>> clipNames;
   for (std::size_t i = 0; i < model.animations.size(); ++i) {
      const AnimationData& animation = model.animations[i];
      const std::string name = animation.name.empty() ? std::format("Animation {}", i) : animation.name;

      // Sort the channels by the skeleton and joint they drive. The time span is the whole
      // animation's, including channels that are skipped.
      std::map<uint32_t, std::vector<JointChannels>> skeletonChannels;
      std::set<uint32_t> otherNodes;
      float start = std::numeric_limits<float>::max();
      float end = std::numeric_limits<float>::lowest();
      for (const AnimationChannelData& channel : animation.channels) {
         if (channel.node >= model.nodes.size() || channel.times.empty()) {
            throw std::runtime_error(std::format("Animation '{}' has a channel for node {} with {} keys", name, channel.node, channel.times.size()));
         }
         start = std::min(start, channel.times.front());
         end = std::max(end, channel.times.back());
         const std::optional<std::pair<uint32_t, uint16_t>>& joint = plan.joints[channel.node];
         if (!joint) {
            otherNodes.insert(channel.node);
            continue;
         }
         std::vector<JointChannels>& channels = skeletonChannels[joint->first];
         channels.resize(plan.jointNodes[joint->first].size());
         channels[joint->second][static_cast<std::size_t>(channel.path)] = &channel;
      }
      if (!otherNodes.empty()) {
         PKZL_CORE_LOG_WARN("Animation '{}' moves {} node(s) that are not joints of a skeleton, which were skipped: only skeletons are animated for now", name, otherNodes.size());
      }
      if (skeletonChannels.empty()) {
         continue;
      }

      // Frames spread evenly from the first key to the last, as close to the sample rate as
      // a whole number of frames allows.
      const float duration = end - start;
      const double intervals = std::round(static_cast<double>(duration) * sampleRate);
      if (intervals > 1e6) {
         throw std::runtime_error(std::format("Animation '{}' lasts {} seconds, too long to sample at {} frames a second", name, duration, sampleRate));
      }
      const uint32_t frameCount = duration > 0.0f ? static_cast<uint32_t>(std::max(intervals, 1.0)) + 1 : 1;

      for (const auto& [skeleton, channels] : skeletonChannels) {
         const uint32_t rootNode = plan.jointNodes[skeleton].front();
         const float rootScale = std::ranges::contains(modelAsset.rootNodes, rootNode) ? settings.scale : 1.0f;
         const SkeletonAsset& skeletonAsset = result.skeletons[skeleton].asset;
         const std::string clipName = skeletonChannels.size() > 1 ? std::format("{} ({})", name, skeletonAsset.skeleton.GetJointNames().front()) : name;
         clipNames.insert(clipName);

         // The clip's own settings, if it has any, and the root motion settings that apply to it.
         const auto clipSettingsEntry = settings.clips.find(clipName);
         const ClipImportSettings* clipSettings = clipSettingsEntry != settings.clips.end() ? &clipSettingsEntry->second : nullptr;
         const RootMotionSettings& rootMotion = clipSettings != nullptr && clipSettings->rootMotion ? *clipSettings->rootMotion : settings.rootMotion;

         std::vector<JointFrames> frames = ResampleJoints(channels, start, duration, frameCount, rootScale);

         std::vector<rtm::vqvf> rootTrack;
         if (!rootMotion.joint.empty()) {
            if (const std::optional<uint16_t> joint = skeletonAsset.skeleton.FindJoint(rootMotion.joint)) {
               rootTrack = ExtractClipRootMotion(frames, skeletonAsset.skeleton, *joint, rootMotion.mask, frameCount, GetSkeletonOrientation(model, rootNode));
            } else {
               PKZL_CORE_LOG_WARN("Clip '{}' has no joint named '{}' to take root motion from. It plays as authored.", clipName, rootMotion.joint);
            }
         }

         // Curves are found while the clip has its root motion, as feet are planted in the world it
         // moves through, and it is thrown away after that if it is not wanted.
         Clip packed = PackClip(std::move(frames), duration, frameCount, std::move(rootTrack), MakeClipEvents(clipSettings, clipName, duration), MakeClipWarpWindows(clipSettings, clipName, duration));
         packed = ReplaceCurves(packed, MakeClipCurves(packed, skeletonAsset.skeleton, GetSkeletonPlacement(model, rootNode, settings.scale), clipSettings, clipName, settings.areFootPlantCurvesMade));
         if (rootMotion.isDiscarded) {
            packed = RemoveRootMotion(packed);
         }

         ClipAsset clip{
            .name = clipName,
            .skeleton = result.skeletons[skeleton].id,
            .clip = MeasureClipContacts(packed, skeletonAsset.skeleton, clipName),
         };
         const ImportedAsset<ClipAsset>& imported = result.clips.emplace_back(MakeSubAsset(sourceId, keys.MakeKey("Clip", animation.name, i), std::move(clip)));
         modelAsset.skeletons[skeleton].clips.push_back(imported.id);
      }
   }

   MakeAdditiveClips(settings, result);

   // Settings for a clip the model does not have are probably for one that was renamed.
   for (const auto& [name, clipSettings] : settings.clips) {
      if (!clipNames.contains(name)) {
         PKZL_CORE_LOG_WARN("There are import settings for clip '{}', but the model has no clip of that name", name);
      }
   }
}

}


ImportedModel
SplitModel(ModelData model, const AssetId sourceId, std::string name, const ModelImportSettings& settings) {
   ImportedModel result;
   KeyMaker keys;

   // Textures first, then materials, then meshes: each refers to the ones before. A shared
   // texture is another source's asset, so it is referred to, not made; its key is still taken,
   // so that the ids of the model's other textures do not change when it starts or stops
   // sharing one.
   std::vector<AssetId> textureIds;
   for (std::size_t i = 0; i < model.images.size(); ++i) {
      ModelImage& image = model.images[i];
      std::string key = keys.MakeKey("Texture", image.image.name, i);
      if (image.sharedTexture) {
         textureIds.push_back(*image.sharedTexture);
         continue;
      }
      ImportedAsset<TextureAsset>& texture = result.textures.emplace_back(MakeSubAsset(sourceId, std::move(key), std::move(image.image)));
      textureIds.push_back(texture.id);
   }

   std::vector<AssetId> materialIds;
   for (std::size_t i = 0; i < model.materials.size(); ++i) {
      const MaterialData& source = model.materials[i];
      MaterialAsset material{
         .name = source.name,
         .baseWeight = source.baseWeight,
         .baseColor = source.baseColor,
         .baseMetalness = source.baseMetalness,
         .baseDiffuseRoughness = source.baseDiffuseRoughness,
         .baseColorTexture = MapIndex(source.baseColorImage, textureIds),
         .metalnessRoughnessTexture = MapIndex(source.metalnessRoughnessImage, textureIds),
         .specularWeight = source.specularWeight,
         .specularColor = source.specularColor,
         .specularRoughness = source.specularRoughness,
         .specularIor = source.specularIor,
         .specularWeightTexture = MapIndex(source.specularWeightImage, textureIds),
         .specularColorTexture = MapIndex(source.specularColorImage, textureIds),
         .specularRoughnessAnisotropy = source.specularRoughnessAnisotropy,
         .specularAnisotropyTexture = MapIndex(source.specularAnisotropyImage, textureIds),
         .transmissionWeight = source.transmissionWeight,
         .transmissionColor = source.transmissionColor,
         .transmissionDepth = source.transmissionDepth,
         .transmissionWeightTexture = MapIndex(source.transmissionWeightImage, textureIds),
         .thinFilmWeight = source.thinFilmWeight,
         .thinFilmThickness = source.thinFilmThickness,
         .thinFilmIor = source.thinFilmIor,
         .thinFilmWeightTexture = MapIndex(source.thinFilmWeightImage, textureIds),
         .thinFilmThicknessTexture = MapIndex(source.thinFilmThicknessImage, textureIds),
         .thinFilmThicknessMin = source.thinFilmThicknessMin,
         .coatWeight = source.coatWeight,
         .coatColor = source.coatColor,
         .coatRoughness = source.coatRoughness,
         .coatIor = source.coatIor,
         .coatDarkening = source.coatDarkening,
         .coatWeightTexture = MapIndex(source.coatWeightImage, textureIds),
         .coatRoughnessTexture = MapIndex(source.coatRoughnessImage, textureIds),
         .coatNormalTexture = MapIndex(source.coatNormalImage, textureIds),
         .coatNormalScale = source.coatNormalScale,
         .fuzzWeight = source.fuzzWeight,
         .fuzzColor = source.fuzzColor,
         .fuzzRoughness = source.fuzzRoughness,
         .fuzzColorTexture = MapIndex(source.fuzzColorImage, textureIds),
         .fuzzRoughnessTexture = MapIndex(source.fuzzRoughnessImage, textureIds),
         .emissionLuminance = source.emissionLuminance,
         .emissionColor = source.emissionColor,
         .emissionColorTexture = MapIndex(source.emissionColorImage, textureIds),
         .geometryOpacity = source.geometryOpacity,
         .isThinWalled = source.isThinWalled,
         .normalTexture = MapIndex(source.normalImage, textureIds),
         .normalScale = source.normalScale,
         .tangentRotation = source.tangentRotation,
         .occlusionTexture = MapIndex(source.occlusionImage, textureIds),
         .occlusionStrength = source.occlusionStrength,
         .transmissionThickness = source.transmissionThickness,
         .transmissionThicknessTexture = MapIndex(source.transmissionThicknessImage, textureIds),
         .alphaMode = source.alphaMode,
         .alphaCutoff = source.alphaCutoff,
         .isDoubleSided = source.isDoubleSided,
      };
      ImportedAsset<MaterialAsset>& imported = result.materials.emplace_back(MakeSubAsset(sourceId, keys.MakeKey("Material", source.name, i), std::move(material)));
      materialIds.push_back(imported.id);
   }

   // Skeletons' ids are needed by the meshes bound to them; the skeletons themselves are made
   // once the hierarchy has been scaled, below.
   const SkeletonPlan skeletonPlan = PlanSkeletons(model);
   std::vector<AssetId> skeletonIds;
   std::vector<std::string> skeletonKeys;
   for (std::size_t i = 0; i < skeletonPlan.jointNodes.size(); ++i) {
      std::string key = keys.MakeKey("Skeleton", model.nodes[skeletonPlan.jointNodes[i].front()].name, i);
      skeletonIds.push_back(DeriveGuid(sourceId, key));
      skeletonKeys.push_back(std::move(key));
   }
   std::vector<std::optional<MeshSkin>> meshSkins = BindSkins(model, skeletonPlan, skeletonIds);

   std::vector<AssetId> meshIds;
   for (std::size_t i = 0; i < model.meshes.size(); ++i) {
      const MeshData& mesh = model.meshes[i];
      MeshAsset meshAsset = ExtractMesh(model, mesh, materialIds);
      meshAsset.skin = std::move(meshSkins[i]);
      ImportedAsset<MeshAsset>& imported = result.meshes.emplace_back(MakeSubAsset(sourceId, keys.MakeKey("Mesh", mesh.name, i), std::move(meshAsset)));
      meshIds.push_back(imported.id);
   }

   ModelAsset& modelAsset = result.model.asset;
   result.model.id = sourceId;
   modelAsset.name = std::move(name);
   modelAsset.rootNodes = model.rootNodes;
   modelAsset.nodes.reserve(model.nodes.size());
   for (NodeData& node : model.nodes) {
      ModelNode& modelNode = modelAsset.nodes.emplace_back(ModelNode{
         .name = std::move(node.name),
         .localTransform = node.localTransform,
         .mesh = MapIndex(node.mesh, meshIds),
         .parent = node.parent,
         .children = std::move(node.children),
      });
      if (node.light && settings.isLightImportEnabled) {
         modelNode.light = model.lights[*node.light];
      }
      // A node placing a skinned mesh draws it posed by the skeleton the mesh is bound to.
      if (node.mesh) {
         if (const std::optional<MeshSkin>& skin = result.meshes[*node.mesh].asset.skin) {
            modelNode.skeleton = static_cast<uint32_t>(std::ranges::find(skeletonIds, skin->skeleton) - skeletonIds.begin());
         }
      }
   }

   // Scaling the whole model is scaling its root nodes: everything else is relative to
   // them. With a uniform scale s above a node, the node's translation is scaled by s and
   // its scale multiplied by s, and its rotation is unchanged.
   if (settings.scale != 1.0f) {
      const rtm::vector4f scale = rtm::vector_set(settings.scale);
      for (const uint32_t root : modelAsset.rootNodes) {
         rtm::vqvf& transform = modelAsset.nodes[root].localTransform;
         transform.translation = rtm::vector_mul(transform.translation, scale);
         transform.scale = rtm::vector_mul(transform.scale, scale);
      }
   }

   // Each skeleton's rest pose is its nodes' transforms, as scaled. A skeleton whose root is
   // a root node is scaled with it. Inverse bind matrices are left as they are: scaling the
   // joints scales everything bound to them.
   for (std::size_t i = 0; i < skeletonPlan.jointNodes.size(); ++i) {
      const std::vector<uint32_t>& jointNodes = skeletonPlan.jointNodes[i];
      std::vector<std::string> names;
      std::vector<uint16_t> parents;
      std::vector<rtm::vqvf> restPose;
      for (const uint32_t node : jointNodes) {
         const ModelNode& modelNode = modelAsset.nodes[node];
         names.push_back(modelNode.name.empty() ? std::format("Joint {}", node) : modelNode.name);
         parents.push_back(node == jointNodes.front() ? NoParent : skeletonPlan.joints[*modelNode.parent]->second);
         restPose.push_back(modelNode.localTransform);
      }
      // Named after the model, as that is how it is looked for among the assets of several
      // characters, whose root joints are all called "root" or "Hips". A model with more than
      // one skeleton tells them apart by their root joints. The name is only for showing: the
      // id comes from the key, so renaming the model changes no references.
      std::string skeletonName = skeletonPlan.jointNodes.size() == 1 ? modelAsset.name : std::format("{} ({})", modelAsset.name, names.front());
      SkeletonAsset skeleton{.name = std::move(skeletonName), .skeleton = Skeleton(std::move(names), std::move(parents), std::move(restPose))};
      result.skeletons.push_back({.id = skeletonIds[i], .key = std::move(skeletonKeys[i]), .asset = std::move(skeleton)});
      modelAsset.skeletons.push_back({.skeleton = skeletonIds[i], .jointNodes = jointNodes});
   }

   MakeClips(model, skeletonPlan, sourceId, settings, keys, result);

   return result;
}

}
