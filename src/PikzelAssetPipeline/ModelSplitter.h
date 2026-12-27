#pragma once

#include "Pikzel/Animation/Clip.h"
#include "Pikzel/Animation/Curves.h"
#include "Pikzel/Animation/RootMotion.h"
#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Asset/ModelData.h"

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace Pikzel {

// How root motion is taken out of a model's clips (see Animation/RootMotion.h).
struct RootMotionSettings {
   // The joint whose movement is the character's: usually a root joint below the hips, or
   // the hips themselves. Empty for no root motion: the clip plays as authored, moving away
   // from its entity and back.
   std::string joint;
   // Which parts of the joint's movement are extracted.
   RootMotionMask mask;
   // Takes the root motion out and throws it away, making the clip play in place, for clips
   // whose movement the game decides itself.
   bool isDiscarded = false;

   bool operator==(const RootMotionSettings&) const = default;
};

// What an additive clip's differences are taken from (see MakeAdditiveClip).
enum class AdditiveReference : uint8_t {
   // The skeleton's rest pose. Simple, and what a clip authored as a difference from the bind
   // pose wants.
   RestPose,
   // A frame of a clip of the same skeleton: the clip itself (often its first frame), or
   // another, such as the idle a lean was authored on top of.
   ClipFrame,
};

// Makes a clip additive (see "Additive poses" in Animation/Blend.h).
struct AdditiveSettings {
   AdditiveReference reference = AdditiveReference::RestPose;
   // For ClipFrame: the reference clip's name, as in ModelImportSettings::clips. Empty for the
   // clip itself.
   std::string clip;
   // For ClipFrame: seconds from the reference clip's start. Clamped to the clip.
   float time = 0.0f;

   bool operator==(const AdditiveSettings&) const = default;
};

// Settings for one clip, which add to or override the model's.
struct ClipImportSettings {
   // Replaces the model's root motion settings for this clip, if set.
   std::optional<RootMotionSettings> rootMotion;
   // Makes the clip additive, if set: a difference from a reference pose, to be added to other
   // poses by an animation graph's Additive node.
   std::optional<AdditiveSettings> additive;
   // Times in seconds from the clip's start. Events outside the clip are moved to its nearest
   // end, and reported.
   std::vector<ClipEvent> events;
   // Stretches of the clip whose root motion gameplay may warp (see Animation/MotionWarping.h).
   // Times in seconds; a window reaching outside the clip is cut to it, and reported.
   std::vector<ClipWarpWindow> warpWindows;
   // Curves (see Animation/Curves.h) written by hand, with times in seconds. One takes the place of
   // a foot plant curve of the same name (see ModelImportSettings::areFootPlantCurvesMade).
   std::vector<KeyedCurve> curves;

   bool operator==(const ClipImportSettings&) const = default;
};

// Settings that change how a model is imported, kept in its source's .meta file (see
// AssetDatabase.h) and editable in the editor.
struct ModelImportSettings {
   // Uniform scale applied to the whole model, for files authored in other units (0.01
   // for a model made in centimetres).
   float scale = 1.0f;
   // Whether the model's lights become part of it. Lights placed in a modelling tool are
   // often only for previewing the model there.
   bool isLightImportEnabled = true;
   // Whether collision meshes are cooked for the model (see CollisionCooking.h), for ConvexHull and
   // Mesh colliders to use. They can take as much room as the meshes themselves, and packages hold
   // them whether or not a scene uses them, so turn this off for a detailed model that collides as
   // boxes, or not at all.
   bool isCollisionCookingEnabled = true;
   // How many frames a second animations are resampled at to make clips (see SplitModel).
   // Keys between frames are smoothed over: a sharp movement authored at 60 Hz loses detail
   // at 30.
   float clipSampleRate = 30.0f;
   // Whether clips are given curves that say when their feet are planted, found from how the feet
   // move (see MakeFootPlantCurves). They need root motion: in a clip authored in place, planted
   // feet slide. Root motion that is discarded still counts, as the curves are found first.
   // Additive clips are given none.
   bool areFootPlantCurvesMade = true;
   // Root motion for every clip, unless a clip's own settings say otherwise. Characters
   // exported together usually share one rig, and so one root joint.
   RootMotionSettings rootMotion;
   // Settings for particular clips, by clip name: the name of the animation it is made from,
   // followed by its skeleton's root joint in brackets when the animation moves several skeletons ("Walk (Hips)").
   std::map<std::string, ClipImportSettings, std::less<>> clips;

   bool operator==(const ModelImportSettings&) const = default;
};

// One asset produced by importing a source file.
template<typename T>
struct ImportedAsset {
   AssetId id;
   // The sub-asset's key, which its id is derived from (DeriveGuid), such as
   // "Mesh/Body". Empty for the main asset, whose id is the source's own.
   std::string key;
   T asset;
};

// Everything one model source file becomes.
struct ImportedModel {
   ImportedAsset<ModelAsset> model;
   std::vector<ImportedAsset<MeshAsset>> meshes;
   std::vector<ImportedAsset<MaterialAsset>> materials;
   std::vector<ImportedAsset<TextureAsset>> textures;
   std::vector<ImportedAsset<SkeletonAsset>> skeletons;
   std::vector<ImportedAsset<ClipAsset>> clips;
   // Left empty by SplitModel, and filled in by CookModelCollision (see CollisionCooking.h).
   std::vector<ImportedAsset<CollisionMeshAsset>> collisionMeshes;
};

// Splits an imported model into stand-alone assets: a ModelAsset, whose id is sourceId,
// for its node hierarchy, and a MeshAsset, MaterialAsset and TextureAsset for each of its
// meshes, materials and images, with references by index replaced by references by id. An
// image the model shares with an image file (ModelImage::sharedTexture) becomes no asset of
// its own: its materials refer to the image file's texture.
//
// The nodes its skins use become SkeletonAssets. A skeleton is made of a skin's joints and
// the nodes between them and their nearest common ancestor; skins whose joints are connected
// that way (a body's skin, and a head's that uses some of the same joints) share one
// skeleton. Joints are ordered parents first, depth first from the skeleton's root. Each
// skinned mesh gets a MeshSkin binding it to its skeleton, made from the skin of the first
// node that places it; a mesh placed with two different skins is bound with the first, and
// reported. Throws std::runtime_error if a skin's joints have no common ancestor, which
// glTF forbids.
//
// Each animation becomes a ClipAsset for each skeleton it moves, resampled at
// settings.clipSampleRate frames a second (adjusted slightly so that a whole number of frames
// spans it exactly, with its first frame at its first key and its last at its last). Every
// clip of one animation covers the animation's whole time span, so that clips of skeletons
// meant to move together stay together. A joint's rotation, translation and scale are
// resampled only if a channel drives them, and a track that does not change is kept as one
// value. Channels moving nodes that are not joints (a door, a prop) are skipped, and reported:
// only skeletons are animated for now. ModelSkeleton::clips lists each skeleton's clips.
//
// Root motion is extracted from the joint the settings name (ExtractRootMotion), in each clip
// whose skeleton has a joint of that name; a clip whose skeleton has none is reported and
// left as it is. Clips are given the events their settings list. A clip whose settings make it
// additive has its reference pose taken out of it (MakeAdditiveClip) once every clip has been
// made, so that its reference can be a frame of any of them; a reference clip that does not
// exist, or is of another skeleton, is reported, and the rest pose used instead.
//
// Sub-asset ids are derived from sourceId and a key made of the kind and name of each
// part, "Mesh/Body", "Material/Visor", "Texture/BaseColor", "Skeleton/Hips" (a skeleton's key
// uses its root joint), "Clip/Walk". Parts with no name use their
// index, "Mesh/#3", and a name used more than once gets the number of its earlier uses
// added, "Mesh/Body#1". So reimporting the source, even after it has been re-exported with
// its parts in a different order, gives each part the id it had before, and everything
// that refers to it keeps working, as long as the parts keep their names.
//
// name names the model (normally the source file's name without its extension), and its
// skeleton: several skeletons are named "<name> (<root joint>)".
ImportedModel SplitModel(ModelData model, AssetId sourceId, std::string name, const ModelImportSettings& settings);

}
