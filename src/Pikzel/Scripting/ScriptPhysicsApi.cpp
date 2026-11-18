#include "Pikzel/Scripting/ScriptApi.h"

#include "Pikzel/Core/Log.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Physics/PhysicsWorld.h"
#include "Pikzel/Scene/Scene.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <string_view>
#include <type_traits>

// The physics functions C# scripts call, through NativeApi (see ScriptInterop.h): bodies,
// queries, joints and characters.
//
// They follow the same rules as ScriptApi.cpp's (see "Exceptions never cross" in
// docs/Scripting.md): nothing may escape, and nothing given is trusted. A stale entity handle is
// reported and refused; a vector that is not finite is refused, rather than handed to the solver,
// where a NaN would spread to everything the body touches.
//
// Each is a thin translation onto PhysicsWorld (bodies, queries) or a component (joints,
// characters), the same calls C++ gameplay makes, so a script can do no more and no less than a
// C++ gameplay system: the behaviour lives in the physics subsystem, not here.
namespace Pikzel {

namespace {

// Kinds of component reported missing, besides the joints' ScriptJointType values, for
// ReportMissingComponent.
constexpr int32_t CharacterComponentKind = 100;


// Runs function, returning its result, or failure if it throws, having logged the exception.
// Every function below is called from managed code and must not let an exception escape; this
// keeps each one's body to what it does.
template<typename Function>
auto CallSafely(const std::string_view name, const std::invoke_result_t<Function> failure, Function&& function) noexcept {
   try {
      return function();
   } catch (...) {
      ReportScriptApiException(name);
      return failure;
   }
}


// Component by component, as the layouts differ (see ScriptVector3 in ScriptInterop.h).
rtm::vector4f ToVector(const ScriptVector3& vector) {
   return rtm::vector_set(vector.x, vector.y, vector.z, 0.0f);
}


ScriptVector3 ToScriptVector3(const rtm::vector4f vector) {
   return {rtm::vector_get_x(vector), rtm::vector_get_y(vector), rtm::vector_get_z(vector)};
}


bool IsFinite(const ScriptVector3& vector) {
   return std::isfinite(vector.x) && std::isfinite(vector.y) && std::isfinite(vector.z);
}


// A vector a script passed in, if it is there and finite. A NaN is refused and logged.
std::optional<rtm::vector4f> ReadVector(const ScriptVector3* vector, const std::string_view what) {
   if (vector == nullptr) {
      return std::nullopt;
   }
   if (!IsFinite(*vector)) {
      PKZL_LOG_ERROR("A script passed a {} that is not finite (NaN or infinity). It was ignored.", what);
      return std::nullopt;
   }
   return ToVector(*vector);
}


// The entity a body function is about, or null (after reporting it) for a stale handle or no
// context.
Entity ResolveBodyEntity(ScriptContext* context, const uint64_t handle) {
   return IsScriptContextValid(context) ? ResolveScriptEntity(*context, handle) : Entity{};
}


// Bodies

int32_t GetBodyType(ScriptContext* context, const uint64_t entity, ScriptBodyType* type) {
   return CallSafely("GetBodyType", 0, [&] {
      const Entity resolved = ResolveBodyEntity(context, entity);
      if (resolved.IsNull() || !type) {
         return 0;
      }
      const std::optional<BodyType> bodyType = context->physics.GetBodyType(resolved);
      *type = bodyType ? static_cast<ScriptBodyType>(*bodyType) : ScriptBodyType::None;
      return 1;
   });
}


int32_t GetMass(ScriptContext* context, const uint64_t entity, float* mass) {
   return CallSafely("GetMass", 0, [&] {
      const Entity resolved = ResolveBodyEntity(context, entity);
      if (resolved.IsNull() || !mass) {
         return 0;
      }
      *mass = context->physics.GetMass(resolved);
      return 1;
   });
}


int32_t GetLinearVelocity(ScriptContext* context, const uint64_t entity, ScriptVector3* velocity) {
   return CallSafely("GetLinearVelocity", 0, [&] {
      const Entity resolved = ResolveBodyEntity(context, entity);
      if (resolved.IsNull() || !velocity) {
         return 0;
      }
      *velocity = ToScriptVector3(context->physics.GetLinearVelocity(resolved));
      return 1;
   });
}


int32_t SetLinearVelocity(ScriptContext* context, const uint64_t entity, const ScriptVector3* velocity) {
   return CallSafely("SetLinearVelocity", 0, [&] {
      const Entity resolved = ResolveBodyEntity(context, entity);
      const std::optional<rtm::vector4f> value = ReadVector(velocity, "velocity");
      if (resolved.IsNull() || !value) {
         return 0;
      }
      context->physics.SetLinearVelocity(resolved, *value);
      return 1;
   });
}


int32_t GetAngularVelocity(ScriptContext* context, const uint64_t entity, ScriptVector3* velocity) {
   return CallSafely("GetAngularVelocity", 0, [&] {
      const Entity resolved = ResolveBodyEntity(context, entity);
      if (resolved.IsNull() || !velocity) {
         return 0;
      }
      *velocity = ToScriptVector3(context->physics.GetAngularVelocity(resolved));
      return 1;
   });
}


int32_t SetAngularVelocity(ScriptContext* context, const uint64_t entity, const ScriptVector3* velocity) {
   return CallSafely("SetAngularVelocity", 0, [&] {
      const Entity resolved = ResolveBodyEntity(context, entity);
      const std::optional<rtm::vector4f> value = ReadVector(velocity, "angular velocity");
      if (resolved.IsNull() || !value) {
         return 0;
      }
      context->physics.SetAngularVelocity(resolved, *value);
      return 1;
   });
}


int32_t ApplyForce(ScriptContext* context, const uint64_t entity, const ScriptVector3* force, const ScriptVector3* point) {
   return CallSafely("ApplyForce", 0, [&] {
      const Entity resolved = ResolveBodyEntity(context, entity);
      const std::optional<rtm::vector4f> value = ReadVector(force, "force");
      const std::optional<rtm::vector4f> at = ReadVector(point, "point");
      if (resolved.IsNull() || !value || (point && !at)) {
         return 0;
      }
      if (at) {
         context->physics.ApplyForce(resolved, *value, *at);
      } else {
         context->physics.ApplyForce(resolved, *value);
      }
      return 1;
   });
}


int32_t ApplyTorque(ScriptContext* context, const uint64_t entity, const ScriptVector3* torque) {
   return CallSafely("ApplyTorque", 0, [&] {
      const Entity resolved = ResolveBodyEntity(context, entity);
      const std::optional<rtm::vector4f> value = ReadVector(torque, "torque");
      if (resolved.IsNull() || !value) {
         return 0;
      }
      context->physics.ApplyTorque(resolved, *value);
      return 1;
   });
}


int32_t ApplyImpulse(ScriptContext* context, const uint64_t entity, const ScriptVector3* impulse, const ScriptVector3* point) {
   return CallSafely("ApplyImpulse", 0, [&] {
      const Entity resolved = ResolveBodyEntity(context, entity);
      const std::optional<rtm::vector4f> value = ReadVector(impulse, "impulse");
      const std::optional<rtm::vector4f> at = ReadVector(point, "point");
      if (resolved.IsNull() || !value || (point && !at)) {
         return 0;
      }
      if (at) {
         context->physics.ApplyImpulse(resolved, *value, *at);
      } else {
         context->physics.ApplyImpulse(resolved, *value);
      }
      return 1;
   });
}


int32_t ApplyAngularImpulse(ScriptContext* context, const uint64_t entity, const ScriptVector3* impulse) {
   return CallSafely("ApplyAngularImpulse", 0, [&] {
      const Entity resolved = ResolveBodyEntity(context, entity);
      const std::optional<rtm::vector4f> value = ReadVector(impulse, "angular impulse");
      if (resolved.IsNull() || !value) {
         return 0;
      }
      context->physics.ApplyAngularImpulse(resolved, *value);
      return 1;
   });
}


int32_t Teleport(ScriptContext* context, const uint64_t entity, const ScriptVector3* position) {
   return CallSafely("Teleport", 0, [&] {
      const Entity resolved = ResolveBodyEntity(context, entity);
      const std::optional<rtm::vector4f> value = ReadVector(position, "position");
      if (resolved.IsNull() || !value) {
         return 0;
      }
      context->physics.Teleport(context->scene, resolved, *value);
      return 1;
   });
}


// Queries

// The entity a query should pass over. A stale handle passes over nothing, quietly: a script
// that ignores itself, as most do, and then is destroyed, should not have its last queries
// reported.
Entity ResolveIgnored(const ScriptContext& context, const uint64_t ignored) {
   return ignored != 0 ? FromScriptHandle(context, ignored) : Entity{};
}


// A direction to cast along, which must be finite and not zero; it is made unit length, as the
// physics world expects.
std::optional<rtm::vector4f> ReadDirection(const ScriptVector3* direction) {
   const std::optional<rtm::vector4f> value = ReadVector(direction, "direction");
   if (!value) {
      return std::nullopt;
   }
   const float length = rtm::vector_length3(*value);
   if (length <= 1e-6f) {
      PKZL_LOG_ERROR("A script cast along a direction of zero length. It was ignored.");
      return std::nullopt;
   }
   return rtm::vector_div(*value, rtm::vector_set(length));
}


void WriteHit(const ScriptContext& context, const PhysicsHit& hit, ScriptHit& result) {
   result = {.entity = ToScriptHandle(hit.entity, context.session), .point = ToScriptVector3(hit.point), .normal = ToScriptVector3(hit.normal), .distance = hit.distance};
}


int32_t CastRay(ScriptContext* context, const ScriptVector3* origin, const ScriptVector3* direction, const float maxDistance, const uint64_t ignored, const uint32_t layerMask, ScriptHit* hit) {
   return CallSafely("CastRay", 0, [&] {
      if (!IsScriptContextValid(context) || !hit || !std::isfinite(maxDistance)) {
         return 0;
      }
      const std::optional<rtm::vector4f> from = ReadVector(origin, "origin");
      const std::optional<rtm::vector4f> along = ReadDirection(direction);
      if (!from || !along) {
         return 0;
      }
      const std::optional<PhysicsHit> found = context->physics.CastRay(*from, *along, maxDistance, ResolveIgnored(*context, ignored), layerMask);
      if (!found) {
         return 0;
      }
      WriteHit(*context, *found, *hit);
      return 1;
   });
}


int32_t CastSphere(ScriptContext* context, const ScriptVector3* origin, const float radius, const ScriptVector3* direction, const float maxDistance, const uint64_t ignored, const uint32_t layerMask, ScriptHit* hit) {
   return CallSafely("CastSphere", 0, [&] {
      if (!IsScriptContextValid(context) || !hit || !std::isfinite(maxDistance) || !std::isfinite(radius) || radius < 0.0f) {
         return 0;
      }
      const std::optional<rtm::vector4f> from = ReadVector(origin, "origin");
      const std::optional<rtm::vector4f> along = ReadDirection(direction);
      if (!from || !along) {
         return 0;
      }
      const std::optional<PhysicsHit> found = context->physics.CastSphere(*from, radius, *along, maxDistance, ResolveIgnored(*context, ignored), layerMask);
      if (!found) {
         return 0;
      }
      WriteHit(*context, *found, *hit);
      return 1;
   });
}


// Writes what it finds into the caller's array rather than returning a list, so that managed
// code can pass a Span on the stack or a buffer it keeps, and a query allocates nothing on either
// side (see "Queries" in docs/Scripting.md). It returns how many there were, so a caller whose
// buffer was too small knows.
int32_t OverlapSphere(ScriptContext* context, const ScriptVector3* center, const float radius, const uint32_t layerMask, uint64_t* entities, const int32_t capacity) {
   return CallSafely("OverlapSphere", 0, [&] {
      if (!IsScriptContextValid(context) || capacity < 0 || (!entities && capacity > 0) || !std::isfinite(radius) || radius < 0.0f) {
         return 0;
      }
      const std::optional<rtm::vector4f> at = ReadVector(center, "centre");
      if (!at) {
         return 0;
      }
      std::vector<Entity>& found = context->queryResults;
      context->physics.OverlapSphere(*at, radius, found, layerMask);
      const size_t written = std::min(found.size(), static_cast<size_t>(capacity));
      for (size_t i = 0; i < written; ++i) {
         entities[i] = ToScriptHandle(found[i], context->session);
      }
      return static_cast<int32_t>(found.size());
   });
}


// As OverlapSphere, for the entities inside a sensor (PhysicsWorld::GetSensorOverlaps). A
// stale sensor handle is reported, as for any other; an entity that is not a sensor has nothing
// inside it.
int32_t GetSensorOverlaps(ScriptContext* context, const uint64_t sensor, uint64_t* entities, const int32_t capacity) {
   return CallSafely("GetSensorOverlaps", 0, [&] {
      if (!IsScriptContextValid(context) || capacity < 0 || (!entities && capacity > 0)) {
         return 0;
      }
      const Entity resolved = ResolveScriptEntity(*context, sensor);
      if (resolved.IsNull()) {
         return 0;
      }
      std::vector<Entity>& found = context->queryResults;
      context->physics.GetSensorOverlaps(resolved, found);
      // A visitor destroyed since the step (by a script this frame, say) is left out, as it is
      // from events: a script is never handed an entity that is already gone.
      std::erase_if(found, [&](const Entity visitor) {
         return !context->scene.IsValid(visitor);
      });
      const size_t written = std::min(found.size(), static_cast<size_t>(capacity));
      for (size_t i = 0; i < written; ++i) {
         entities[i] = ToScriptHandle(found[i], context->session);
      }
      return static_cast<int32_t>(found.size());
   });
}


int32_t FindCollisionLayer(ScriptContext* context, const char* name, const int32_t length) {
   return CallSafely("FindCollisionLayer", -1, [&] {
      std::string_view layerName;
      if (!IsScriptContextValid(context) || !ToScriptStringView(name, length, layerName)) {
         return -1;
      }
      const std::optional<uint32_t> layer = context->physics.GetCollisionLayers().Find(layerName);
      return layer ? static_cast<int32_t>(*layer) : -1;
   });
}


// Joints
//
// Each kind of joint component names its fields its own way (a hinge's TargetAngle, a slider's
// TargetTranslation), and scripts reach them through the general ScriptJointField names. The
// Find functions below map one to the other, one overload per kind, returning null where a kind
// has no such field. Setting a field writes the component; the physics world takes the change up
// in its next step, exactly as it takes one made in the editor (see "Driving and reading joints"
// in docs/Physics.md).

static_assert(static_cast<int32_t>(JointType::Hinge) == static_cast<int32_t>(ScriptJointType::Hinge) && static_cast<int32_t>(JointType::Wheel) == static_cast<int32_t>(ScriptJointType::Wheel), "ScriptJointType must match JointType");

template<typename T>
bool* FindFlag(T& joint, const ScriptJointField field) {
   switch (field) {
      case ScriptJointField::IsBroken:
         return &joint.IsBroken;
      case ScriptJointField::IsMotorEnabled:
         if constexpr (requires { joint.IsMotorEnabled; }) {
            return &joint.IsMotorEnabled;
         }
         break;
      case ScriptJointField::IsSpringEnabled:
         if constexpr (requires { joint.IsSpringEnabled; }) {
            return &joint.IsSpringEnabled;
         }
         break;
      case ScriptJointField::IsSteeringEnabled:
         if constexpr (requires { joint.IsSteeringEnabled; }) {
            return &joint.IsSteeringEnabled;
         }
         break;
      default:
         break;
   }
   return nullptr;
}


float* FindFloat(HingeJoint& joint, const ScriptJointField field) {
   switch (field) {
      case ScriptJointField::MotorSpeed:
         return &joint.MotorSpeed;
      case ScriptJointField::MaxMotorForce:
         return &joint.MaxMotorTorque;
      case ScriptJointField::SpringTarget:
         return &joint.TargetAngle;
      case ScriptJointField::Current:
         return &joint.CurrentAngle;
      default:
         return nullptr;
   }
}


float* FindFloat(SliderJoint& joint, const ScriptJointField field) {
   switch (field) {
      case ScriptJointField::MotorSpeed:
         return &joint.MotorSpeed;
      case ScriptJointField::MaxMotorForce:
         return &joint.MaxMotorForce;
      case ScriptJointField::SpringTarget:
         return &joint.TargetTranslation;
      case ScriptJointField::Current:
         return &joint.CurrentTranslation;
      default:
         return nullptr;
   }
}


float* FindFloat(BallJoint& joint, const ScriptJointField field) {
   switch (field) {
      case ScriptJointField::MaxMotorForce:
         return &joint.MaxMotorTorque;
      case ScriptJointField::Current:
         return &joint.CurrentConeAngle;
      case ScriptJointField::CurrentTwistAngle:
         return &joint.CurrentTwistAngle;
      default:
         return nullptr;
   }
}


float* FindFloat(FixedJoint&, ScriptJointField) {
   return nullptr;
}


float* FindFloat(DistanceJoint& joint, const ScriptJointField field) {
   switch (field) {
      case ScriptJointField::MotorSpeed:
         return &joint.MotorSpeed;
      case ScriptJointField::MaxMotorForce:
         return &joint.MaxMotorForce;
      case ScriptJointField::SpringTarget:
         return &joint.Length;
      case ScriptJointField::Current:
         return &joint.CurrentLength;
      default:
         return nullptr;
   }
}


float* FindFloat(WheelJoint& joint, const ScriptJointField field) {
   switch (field) {
      case ScriptJointField::MotorSpeed:
         return &joint.MotorSpeed;
      case ScriptJointField::MaxMotorForce:
         return &joint.MaxMotorTorque;
      case ScriptJointField::TargetSteeringAngle:
         return &joint.TargetSteeringAngle;
      case ScriptJointField::Current:
         return &joint.CurrentSteeringAngle;
      case ScriptJointField::CurrentSpinSpeed:
         return &joint.CurrentSpinSpeed;
      default:
         return nullptr;
   }
}


template<typename T>
rtm::vector4f* FindVector3(T& joint, const ScriptJointField field) {
   if constexpr (std::is_same_v<T, BallJoint>) {
      if (field == ScriptJointField::MotorVelocity) {
         return &joint.MotorVelocity;
      }
   }
   return nullptr;
}


template<typename T>
rtm::quatf* FindQuaternion(T& joint, const ScriptJointField field) {
   if constexpr (std::is_same_v<T, BallJoint>) {
      if (field == ScriptJointField::TargetRotation) {
         return &joint.TargetRotation;
      }
   }
   return nullptr;
}


// The readings physics writes back after each step. Setting one would be overwritten at once.
bool IsReadOnly(const ScriptJointField field) {
   return field == ScriptJointField::Current || field == ScriptJointField::CurrentTwistAngle || field == ScriptJointField::CurrentSpinSpeed;
}


std::string_view GetJointName(const ScriptJointType type) {
   switch (type) {
      case ScriptJointType::Hinge:
         return "HingeJoint";
      case ScriptJointType::Slider:
         return "SliderJoint";
      case ScriptJointType::Ball:
         return "BallJoint";
      case ScriptJointType::Fixed:
         return "FixedJoint";
      case ScriptJointType::Distance:
         return "DistanceJoint";
      case ScriptJointType::Wheel:
         return "WheelJoint";
   }
   return "joint";
}


// Calls access with the entity's joint component of the given kind, and returns what it returns,
// or 0 if the handle is stale or the entity has no such joint (which is reported, once).
template<typename Access>
int32_t AccessJoint(ScriptContext* context, const uint64_t handle, const ScriptJointType type, Access&& access) {
   if (!IsScriptContextValid(context)) {
      return 0;
   }
   const Entity entity = ResolveScriptEntity(*context, handle);
   if (entity.IsNull()) {
      return 0;
   }
   Scene& scene = context->scene;
   const auto visit = [&]<typename T>() -> int32_t {
      if (T* joint = scene.TryGet<T>(entity)) {
         return access(*joint);
      }
      ReportMissingComponent(*context, handle, static_cast<int32_t>(type), GetJointName(type));
      return 0;
   };
   switch (type) {
      case ScriptJointType::Hinge:
         return visit.template operator()<HingeJoint>();
      case ScriptJointType::Slider:
         return visit.template operator()<SliderJoint>();
      case ScriptJointType::Ball:
         return visit.template operator()<BallJoint>();
      case ScriptJointType::Fixed:
         return visit.template operator()<FixedJoint>();
      case ScriptJointType::Distance:
         return visit.template operator()<DistanceJoint>();
      case ScriptJointType::Wheel:
         return visit.template operator()<WheelJoint>();
   }
   return 0;
}


// Logs that a script asked a joint for a field its kind does not have, or tried to set one that
// cannot be set: a mistake in Pikzel.Managed's joint wrappers rather than in the script, since
// each wrapper offers only its kind's fields.
int32_t RefuseField(const ScriptJointType type, const ScriptJointField field, const std::string_view why) {
   PKZL_LOG_ERROR("A script asked a {} for field {}, which it {}. The call was ignored.", GetJointName(type), static_cast<int32_t>(field), why);
   return 0;
}


// Whether the entity has the component T. Asking is not using, so a missing component is not
// reported; a stale handle is, as for any call.
template<typename T>
int32_t HasComponent(ScriptContext* context, const uint64_t entity) {
   if (!IsScriptContextValid(context)) {
      return 0;
   }
   const Entity resolved = ResolveScriptEntity(*context, entity);
   return !resolved.IsNull() && context->scene.Has<T>(resolved) ? 1 : 0;
}


int32_t HasRigidBody(ScriptContext* context, const uint64_t entity) {
   return CallSafely("HasRigidBody", 0, [&] {
      return HasComponent<RigidBody>(context, entity);
   });
}


int32_t HasCharacterController(ScriptContext* context, const uint64_t entity) {
   return CallSafely("HasCharacterController", 0, [&] {
      return HasComponent<CharacterController>(context, entity);
   });
}


int32_t HasJoint(ScriptContext* context, const uint64_t entity, const ScriptJointType type) {
   return CallSafely("HasJoint", 0, [&] {
      if (!IsScriptContextValid(context)) {
         return 0;
      }
      const Entity resolved = ResolveScriptEntity(*context, entity);
      if (resolved.IsNull()) {
         return 0;
      }
      const Scene& scene = context->scene;
      switch (type) {
         case ScriptJointType::Hinge:
            return scene.Has<HingeJoint>(resolved) ? 1 : 0;
         case ScriptJointType::Slider:
            return scene.Has<SliderJoint>(resolved) ? 1 : 0;
         case ScriptJointType::Ball:
            return scene.Has<BallJoint>(resolved) ? 1 : 0;
         case ScriptJointType::Fixed:
            return scene.Has<FixedJoint>(resolved) ? 1 : 0;
         case ScriptJointType::Distance:
            return scene.Has<DistanceJoint>(resolved) ? 1 : 0;
         case ScriptJointType::Wheel:
            return scene.Has<WheelJoint>(resolved) ? 1 : 0;
      }
      return 0;
   });
}


int32_t GetJointFlag(ScriptContext* context, const uint64_t entity, const ScriptJointType type, const ScriptJointField field, int32_t* value) {
   return CallSafely("GetJointFlag", 0, [&] {
      return value == nullptr ? 0 : AccessJoint(context, entity, type, [&](auto& joint) {
         const bool* flag = FindFlag(joint, field);
         if (!flag) {
            return RefuseField(type, field, "does not have");
         }
         *value = *flag ? 1 : 0;
         return 1;
      });
   });
}


// Setting IsBroken to false mends a broken joint: the physics world builds it again from the
// frames it kept, pulling its bodies back together. Setting it to true breaks the joint, without
// a JointBreakEvent, since nothing broke it.
int32_t SetJointFlag(ScriptContext* context, const uint64_t entity, const ScriptJointType type, const ScriptJointField field, const int32_t value) {
   return CallSafely("SetJointFlag", 0, [&] {
      return AccessJoint(context, entity, type, [&](auto& joint) {
         bool* flag = FindFlag(joint, field);
         if (!flag) {
            return RefuseField(type, field, "does not have");
         }
         *flag = value != 0;
         return 1;
      });
   });
}


int32_t GetJointFloat(ScriptContext* context, const uint64_t entity, const ScriptJointType type, const ScriptJointField field, float* value) {
   return CallSafely("GetJointFloat", 0, [&] {
      return value == nullptr ? 0 : AccessJoint(context, entity, type, [&](auto& joint) {
         const float* number = FindFloat(joint, field);
         if (!number) {
            return RefuseField(type, field, "does not have");
         }
         *value = *number;
         return 1;
      });
   });
}


int32_t SetJointFloat(ScriptContext* context, const uint64_t entity, const ScriptJointType type, const ScriptJointField field, const float value) {
   return CallSafely("SetJointFloat", 0, [&] {
      if (!std::isfinite(value)) {
         PKZL_LOG_ERROR("A script set a joint's field to a value that is not finite (NaN or infinity). It was ignored.");
         return 0;
      }
      return AccessJoint(context, entity, type, [&](auto& joint) {
         float* number = FindFloat(joint, field);
         if (!number || IsReadOnly(field)) {
            return RefuseField(type, field, number ? "only reports" : "does not have");
         }
         *number = value;
         return 1;
      });
   });
}


int32_t GetJointVector3(ScriptContext* context, const uint64_t entity, const ScriptJointType type, const ScriptJointField field, ScriptVector3* value) {
   return CallSafely("GetJointVector3", 0, [&] {
      return value == nullptr ? 0 : AccessJoint(context, entity, type, [&](auto& joint) {
         const rtm::vector4f* vector = FindVector3(joint, field);
         if (!vector) {
            return RefuseField(type, field, "does not have");
         }
         *value = ToScriptVector3(*vector);
         return 1;
      });
   });
}


int32_t SetJointVector3(ScriptContext* context, const uint64_t entity, const ScriptJointType type, const ScriptJointField field, const ScriptVector3* value) {
   return CallSafely("SetJointVector3", 0, [&] {
      const std::optional<rtm::vector4f> read = ReadVector(value, "joint vector");
      if (!read) {
         return 0;
      }
      return AccessJoint(context, entity, type, [&](auto& joint) {
         rtm::vector4f* vector = FindVector3(joint, field);
         if (!vector) {
            return RefuseField(type, field, "does not have");
         }
         *vector = *read;
         return 1;
      });
   });
}


int32_t GetJointQuaternion(ScriptContext* context, const uint64_t entity, const ScriptJointType type, const ScriptJointField field, ScriptQuaternion* value) {
   return CallSafely("GetJointQuaternion", 0, [&] {
      return value == nullptr ? 0 : AccessJoint(context, entity, type, [&](auto& joint) {
         const rtm::quatf* rotation = FindQuaternion(joint, field);
         if (!rotation) {
            return RefuseField(type, field, "does not have");
         }
         *value = {rtm::quat_get_x(*rotation), rtm::quat_get_y(*rotation), rtm::quat_get_z(*rotation), rtm::quat_get_w(*rotation)};
         return 1;
      });
   });
}


int32_t SetJointQuaternion(ScriptContext* context, const uint64_t entity, const ScriptJointType type, const ScriptJointField field, const ScriptQuaternion* value) {
   return CallSafely("SetJointQuaternion", 0, [&] {
      if (value == nullptr) {
         return 0;
      }
      if (!std::isfinite(value->x) || !std::isfinite(value->y) || !std::isfinite(value->z) || !std::isfinite(value->w)) {
         PKZL_LOG_ERROR("A script set a joint's rotation to one that is not finite (NaN or infinity). It was ignored.");
         return 0;
      }
      return AccessJoint(context, entity, type, [&](auto& joint) {
         rtm::quatf* rotation = FindQuaternion(joint, field);
         if (!rotation) {
            return RefuseField(type, field, "does not have");
         }
         // As given, as transforms are: scripts pass unit quaternions (see ScriptApi.cpp).
         *rotation = rtm::quat_set(value->x, value->y, value->z, value->w);
         return 1;
      });
   });
}


// Characters

// The entity's CharacterController, or null if the handle is stale or it has none (reported
// once).
CharacterController* ResolveCharacter(ScriptContext* context, const uint64_t handle, Entity& entity) {
   if (!IsScriptContextValid(context)) {
      return nullptr;
   }
   entity = ResolveScriptEntity(*context, handle);
   if (entity.IsNull()) {
      return nullptr;
   }
   CharacterController* controller = context->scene.TryGet<CharacterController>(entity);
   if (!controller) {
      ReportMissingComponent(*context, handle, CharacterComponentKind, "CharacterController");
   }
   return controller;
}


int32_t GetCharacterState(ScriptContext* context, const uint64_t entity, ScriptCharacterState* state) {
   return CallSafely("GetCharacterState", 0, [&] {
      Entity resolved;
      const CharacterController* controller = state ? ResolveCharacter(context, entity, resolved) : nullptr;
      if (!controller) {
         return 0;
      }
      *state = ScriptCharacterState{
         .groundVelocity = {controller->GroundVelocity.x, controller->GroundVelocity.y, controller->GroundVelocity.z},
         .verticalSpeed = controller->VerticalSpeed,
         .isGrounded = controller->IsGrounded ? 1 : 0,
         .movement = controller->Movement == CharacterMovement::Dynamic ? 1 : 0,
      };
      // The ground normal is the physics world's, from the ray its spring cast in the last move.
      if (const std::optional<CharacterGroundProbe> probe = context->physics.InspectGroundProbe(resolved); probe && probe->hit) {
         state->groundNormal = ToScriptVector3(probe->normal);
         state->hasGround = 1;
      }
      return 1;
   });
}


int32_t SetCharacterVerticalSpeed(ScriptContext* context, const uint64_t entity, const float speed) {
   return CallSafely("SetCharacterVerticalSpeed", 0, [&] {
      Entity resolved;
      CharacterController* controller = ResolveCharacter(context, entity, resolved);
      if (!controller || !std::isfinite(speed)) {
         return 0;
      }
      controller->VerticalSpeed = speed;
      return 1;
   });
}


int32_t JumpCharacter(ScriptContext* context, const uint64_t entity, const float speed) {
   return CallSafely("JumpCharacter", 0, [&] {
      Entity resolved;
      CharacterController* controller = ResolveCharacter(context, entity, resolved);
      if (!controller || !std::isfinite(speed) || !controller->IsGrounded) {
         return 0;
      }
      // As PlayerCharacter jumps: from the ground only, and no longer on it from now on, so that
      // a second jump in the same frame does nothing.
      controller->VerticalSpeed = speed;
      controller->IsGrounded = false;
      return 1;
   });
}

}


void SetScriptPhysicsApiFunctions(NativeApi& api) {
   api.hasRigidBody = &HasRigidBody;
   api.getBodyType = &GetBodyType;
   api.getMass = &GetMass;
   api.getLinearVelocity = &GetLinearVelocity;
   api.setLinearVelocity = &SetLinearVelocity;
   api.getAngularVelocity = &GetAngularVelocity;
   api.setAngularVelocity = &SetAngularVelocity;
   api.applyForce = &ApplyForce;
   api.applyTorque = &ApplyTorque;
   api.applyImpulse = &ApplyImpulse;
   api.applyAngularImpulse = &ApplyAngularImpulse;
   api.teleport = &Teleport;

   api.castRay = &CastRay;
   api.castSphere = &CastSphere;
   api.overlapSphere = &OverlapSphere;
   api.getSensorOverlaps = &GetSensorOverlaps;
   api.findCollisionLayer = &FindCollisionLayer;

   api.hasJoint = &HasJoint;
   api.getJointFlag = &GetJointFlag;
   api.setJointFlag = &SetJointFlag;
   api.getJointFloat = &GetJointFloat;
   api.setJointFloat = &SetJointFloat;
   api.getJointVector3 = &GetJointVector3;
   api.setJointVector3 = &SetJointVector3;
   api.getJointQuaternion = &GetJointQuaternion;
   api.setJointQuaternion = &SetJointQuaternion;

   api.hasCharacterController = &HasCharacterController;
   api.getCharacterState = &GetCharacterState;
   api.setCharacterVerticalSpeed = &SetCharacterVerticalSpeed;
   api.jumpCharacter = &JumpCharacter;
}

}
