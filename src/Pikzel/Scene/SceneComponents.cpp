#include "Pikzel/Scene/SceneComponents.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/Camera.h"
#include "Pikzel/Scene/Components/AudioEmitter.h"
#include "Pikzel/Scene/Components/AudioListener.h"
#include "Pikzel/Scene/Components/SkyLight.h"
#include "Pikzel/Scene/Components/Identity.h"
#include "Pikzel/Scene/Components/JiggleBones.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/Components/MeshInstance.h"
#include "Pikzel/Scene/Components/Prefab.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/Components/Socket.h"
#include "Pikzel/Scene/Components/Transform.h"

#include <array>
#include <numbers>

namespace Pikzel {

namespace {

constexpr std::array s_AudioBusValues = {
   EnumValue{AudioBusNames[0], static_cast<int64_t>(AudioBus::Master)},
   EnumValue{AudioBusNames[1], static_cast<int64_t>(AudioBus::Music)},
   EnumValue{AudioBusNames[2], static_cast<int64_t>(AudioBus::Effects)},
   EnumValue{AudioBusNames[3], static_cast<int64_t>(AudioBus::Voice)},
   EnumValue{AudioBusNames[4], static_cast<int64_t>(AudioBus::Interface)},
};
static_assert(s_AudioBusValues.size() == AudioBusCount);

constexpr std::array s_LightTypeValues = {
   EnumValue{"Directional", static_cast<int64_t>(LightType::Directional)},
   EnumValue{"Point", static_cast<int64_t>(LightType::Point)},
   EnumValue{"Spot", static_cast<int64_t>(LightType::Spot)},
};

constexpr std::array s_SkyTypeValues = {
   EnumValue{"Gradient", static_cast<int64_t>(SkyType::Gradient)},
   EnumValue{"Atmosphere", static_cast<int64_t>(SkyType::Atmosphere)},
};

}


void
RegisterSceneComponents(ComponentRegistry& registry) {
   // Registered in the order scene files list them and the editor shows them.

   registry.Register<Name>("Name")
      .Field<&Name::Value>("value");

   registry.Register<Transform>("Transform")
      .Vector3Field<&Transform::Translation>("translation", {.unit = "m"})
      .QuaternionField<&Transform::Rotation>("rotation")
      .Vector3Field<&Transform::Scale>("scale");

   // Placement too: it puts a joint of the parent's skeleton between the entity and its parent.
   registry.Register<Socket>("Socket")
      .Field<&Socket::Joint>("joint", {.hint = FieldHint::Joint, .isRequired = true});

   // Every field is saved, whatever the type of light: the cone angles are kept for a point
   // light, so that changing a light's type and back does not lose them.
   registry.Register<Light>("Light")
      .Field<&Light::Type>("type", {.enumValues = s_LightTypeValues})
      .Field<&Light::Color>("color", {.hint = FieldHint::Color})
      .Field<&Light::Intensity>("intensity", {.min = 0.0f, .max = 1e6f})
      .Field<&Light::Range>("range", {.min = 0.01f, .max = 1e4f, .speed = 0.002f, .unit = "m", .isLogarithmic = true})
      .Field<&Light::InnerConeAngle>("innerConeAngle", {.hint = FieldHint::Angle, .min = 0.0f, .max = std::numbers::pi_v<float> / 2.0f})
      .Field<&Light::OuterConeAngle>("outerConeAngle", {.hint = FieldHint::Angle, .min = 0.0f, .max = std::numbers::pi_v<float> / 2.0f});

   registry.Register<Camera>("Camera")
      .Field<&Camera::VerticalFov>("verticalFov", {.label = "Vertical FOV", .hint = FieldHint::Angle, .min = 0.01f, .max = 3.1f})
      .Field<&Camera::NearDistance>("nearDistance", {.min = 0.001f, .max = 100.0f, .speed = 0.002f, .unit = "m", .isLogarithmic = true})
      .Field<&Camera::Ev100>("ev100", {.label = "Exposure (EV100)", .min = -6.0f, .max = 24.0f, .speed = 0.05f})
      .Field<&Camera::IsAutoExposureEnabled>("isAutoExposureEnabled", {.label = "Auto Exposure"})
      .Field<&Camera::ExposureCompensation>("exposureCompensation", {.min = -8.0f, .max = 8.0f, .speed = 0.05f, .unit = "EV"})
      .Field<&Camera::MinEv100>("minEv100", {.label = "Min EV100", .min = -6.0f, .max = 24.0f, .speed = 0.05f})
      .Field<&Camera::MaxEv100>("maxEv100", {.label = "Max EV100", .min = -6.0f, .max = 24.0f, .speed = 0.05f})
      .Field<&Camera::BloomStrength>("bloomStrength", {.min = 0.0f, .max = 1.0f, .speed = 0.002f})
      .Field<&Camera::IsPrimary>("isPrimary", {.label = "Primary"});

   // The mesh is not editable yet: choosing a different mesh needs an asset picker in the editor.
   // The editor draws the material slots itself, one per submesh (see PropertiesPanel).
   registry.Register<MeshInstance>("MeshInstance")
      .Field<&MeshInstance::Mesh>("mesh", {.hint = FieldHint::Asset, .isEditable = false, .isRequired = true})
      .ListField<&MeshInstance::Materials>("materials", {
                                                           MakeField<&MaterialOverride::Material>("material", {.hint = FieldHint::Asset, .assetType = "material"}),
                                                        });

   // The skeleton is set when a model is instantiated, from the skeleton its skinned meshes are
   // bound to (see SkeletonPose), and is shown but not chosen.
   registry.Register<SkeletonPose>("SkeletonPose")
      .Field<&SkeletonPose::Skeleton>("skeleton", {.hint = FieldHint::Asset, .isEditable = false, .isRequired = true});

   // The clip starts as the model's first for the skeleton. The editor has a section of its
   // own for choosing a clip made for the skeleton the Animator plays.
   registry.Register<Animator>("Animator")
      .Field<&Animator::Graph>("graph", {.hint = FieldHint::Asset})
      .Field<&Animator::Clip>("clip", {.hint = FieldHint::Asset})
      .Field<&Animator::Speed>("speed", {.min = -10.0f, .max = 10.0f})
      .Field<&Animator::IsLooping>("isLooping", {.label = "Loop"})
      .Field<&Animator::IsRootMotionApplied>("isRootMotionApplied", {.label = "Apply Root Motion"})
      .Field<&Animator::Inputs>("inputs")
      .Vector3MapField<&Animator::Vector3Inputs>("vector3Inputs")
      .QuaternionMapField<&Animator::QuaternionInputs>("quaternionInputs")
      .Field<&Animator::ClipInputs>("clipInputs", {.hint = FieldHint::Asset})
      .Field<&Animator::Targets>("targets", {.hint = FieldHint::Entity})
      .Field<&Animator::JointLimits>("jointLimits", {.hint = FieldHint::Asset, .assetType = "ragdoll"});

   registry.Register<JiggleBones>("JiggleBones")
      .ListField<&JiggleBones::Chains>("chains", {
                                                    MakeField<&JiggleBonesChain::Start>("start", {.hint = FieldHint::Joint}),
                                                    MakeField<&JiggleBonesChain::End>("end", {.hint = FieldHint::Joint}),
                                                    MakeField<&JiggleBonesChain::Frequency>("frequency", {.min = 0.1f, .max = 15.0f, .speed = 0.05f, .unit = "Hz"}),
                                                    MakeField<&JiggleBonesChain::DampingRatio>("dampingRatio", {.min = 0.0f, .max = 1.0f, .speed = 0.01f}),
                                                    MakeField<&JiggleBonesChain::GravityScale>("gravityScale", {.min = 0.0f, .max = 2.0f, .speed = 0.01f}),
                                                    MakeField<&JiggleBonesChain::MaxAngle>("maxAngle", {.hint = FieldHint::Angle, .min = 0.0f, .max = std::numbers::pi_v<float>}),
                                                    MakeField<&JiggleBonesChain::Radius>("radius", {.min = 0.0f, .max = 1.0f, .speed = 0.001f, .unit = "m"}),
                                                 })
      .ListField<&JiggleBones::Colliders>("colliders", {
                                                          MakeField<&JiggleBonesCollider::Joint>("joint", {.hint = FieldHint::Joint}),
                                                          MakeField<&JiggleBonesCollider::Start>("start", {.speed = 0.001f, .unit = "m"}),
                                                          MakeField<&JiggleBonesCollider::End>("end", {.speed = 0.001f, .unit = "m"}),
                                                          MakeField<&JiggleBonesCollider::Radius>("radius", {.min = 0.0f, .max = 2.0f, .speed = 0.001f, .unit = "m"}),
                                                       })
      .Field<&JiggleBones::ResetDistance>("resetDistance", {.min = 0.0f, .max = 100.0f, .speed = 0.01f, .unit = "m"})
      .Field<&JiggleBones::Weight>("weight", {.min = 0.0f, .max = 1.0f, .speed = 0.01f});

   // The sky's type and colors are saved even with a panorama, so that removing the panorama
   // brings the same sky back. Scenes saved before there was a type have a gradient. The
   // component was called Environment until 2026-11, and scenes saved under that name still
   // load.
   registry.Register<SkyLight>("SkyLight")
      .FormerName("Environment")
      .Field<&SkyLight::Panorama>("panorama", {.hint = FieldHint::Asset})
      .Field<&SkyLight::Type>("type", {.enumValues = s_SkyTypeValues})
      .Field<&SkyLight::SkyColor>("skyColor", {.hint = FieldHint::Color})
      .Field<&SkyLight::GroundColor>("groundColor", {.hint = FieldHint::Color})
      .Field<&SkyLight::Intensity>("intensity", {.min = 0.0f, .max = 1e6f, .unit = "cd/m\xC2\xB2"})
      .Field<&SkyLight::IsBackgroundVisible>("isBackgroundVisible", {.label = "Show Background"})
      .Field<&SkyLight::AirDensity>("airDensity", {.min = 0.0f, .max = 10.0f, .speed = 0.01f})
      .Field<&SkyLight::Haze>("haze", {.min = 0.0f, .max = 50.0f, .speed = 0.01f});

   registry.Register<AudioEmitter>("AudioEmitter")
      .Field<&AudioEmitter::Clip>("clip", {.hint = FieldHint::Asset, .assetType = "audio clip"})
      .Field<&AudioEmitter::Volume>("volume", {.min = 0.0f, .max = 4.0f, .speed = 0.01f})
      .Field<&AudioEmitter::Pitch>("pitch", {.min = 0.125f, .max = 8.0f, .speed = 0.01f})
      .Field<&AudioEmitter::IsLooping>("isLooping", {.label = "Loop"})
      .Field<&AudioEmitter::IsPlayingOnStart>("isPlayingOnStart", {.label = "Play on Start"})
      .Field<&AudioEmitter::IsSpatial>("isSpatial", {.label = "Spatial"})
      .Field<&AudioEmitter::MinDistance>("minDistance", {.min = 0.01f, .max = 1e4f, .speed = 0.002f, .unit = "m", .isLogarithmic = true})
      .Field<&AudioEmitter::MaxDistance>("maxDistance", {.min = 0.01f, .max = 1e4f, .speed = 0.002f, .unit = "m", .isLogarithmic = true})
      .Field<&AudioEmitter::DopplerFactor>("dopplerFactor", {.min = 0.0f, .max = 4.0f, .speed = 0.01f})
      .Field<&AudioEmitter::Bus>("bus", {.tooltip = "The group the sound is mixed in, with a volume of its own: the project's, in the Mixer panel, and the game's, such as from its options.", .enumValues = s_AudioBusValues})
      .Field<&AudioEmitter::Priority>("priority");

   registry.Register<AudioListener>("AudioListener")
      .Field<&AudioListener::Volume>("volume", {.min = 0.0f, .max = 4.0f, .speed = 0.01f});

   // Prefab instances (see Scene/Prefab.h). Kept up to date by the prefab functions, not edited
   // by hand: the editor shows them as a prefab bar rather than as sections of fields, and scripts
   // do not see them. The Ids name entities in the prefab, not in the scene, so they have no
   // FieldHint::Entity, which would have copies remap them.
   registry.Register<PrefabInstance>("PrefabInstance")
      .Field<&PrefabInstance::Prefab>("prefab", {.hint = FieldHint::Asset, .isEditable = false, .isRequired = true, .isScriptVisible = false, .assetType = "prefab"})
      .ListField<&PrefabInstance::Overrides>("overrides", {MakeField<&PrefabOverride::Entity>("entity"), MakeField<&PrefabOverride::Component>("component"), MakeField<&PrefabOverride::Field>("field")}, {.isEditable = false, .isScriptVisible = false})
      .ListField<&PrefabInstance::RemovedComponents>("removedComponents", {MakeField<&PrefabComponentRemoval::Entity>("entity"), MakeField<&PrefabComponentRemoval::Component>("component")}, {.isEditable = false, .isScriptVisible = false})
      .ListField<&PrefabInstance::RemovedEntities>("removedEntities", {MakeField<&PrefabEntityRemoval::Entity>("entity")}, {.isEditable = false, .isScriptVisible = false});

   registry.Register<PrefabSource>("PrefabSource")
      .Field<&PrefabSource::Entity>("entity", {.isEditable = false, .isRequired = true, .isScriptVisible = false});
}
}
