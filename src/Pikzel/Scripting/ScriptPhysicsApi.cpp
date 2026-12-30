#include "Pikzel/Scripting/ScriptApi.h"

#include "Pikzel/Core/Log.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Physics/PhysicsWorld.h"
#include "Pikzel/Scene/Components/Ragdoll.h"
#include "Pikzel/Scene/RagdollSystem.h"
#include "Pikzel/Scene/Scene.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <vector>

// The physics functions C# scripts call, through NativeApi (see ScriptInterop.h): bodies,
// queries and characters. Joints, and the settings of bodies and characters, are components that
// scripts reach through the generated wrappers, like any other (see ScriptComponentApi.cpp).
//
// They follow the same rules as ScriptApi.cpp's (see "Exceptions never cross" in
// docs/Scripting.md): nothing may escape, and nothing given is trusted. A stale entity handle is
// reported and refused; a vector that is not finite is refused, rather than handed to the solver,
// where a NaN would spread to everything the body touches.
//
// Each is a thin translation onto PhysicsWorld (bodies, queries) or a component (characters), the
// same calls C++ gameplay makes, so a script can do no more and no less than a
// C++ gameplay system: the behaviour lives in the physics subsystem, not here.
namespace Pikzel {

namespace {

// The kinds of component the character and ragdoll functions report missing (see
// ReportMissingComponent). Animator's, 101, is ScriptComponentApi.cpp's.
constexpr int32_t CharacterComponentKind = 100;
constexpr int32_t RagdollComponentKind = 102;


rtm::vector4f
ToVector(const ScriptVector3& vector) {
   return rtm::vector_set(vector.x, vector.y, vector.z, 0.0f);
}


ScriptVector3
ToScriptVector3(const rtm::vector4f vector) {
   return {rtm::vector_get_x(vector), rtm::vector_get_y(vector), rtm::vector_get_z(vector)};
}


bool
IsFinite(const ScriptVector3& vector) {
   return std::isfinite(vector.x) && std::isfinite(vector.y) && std::isfinite(vector.z);
}


// A vector a script passed in, if it is there and finite. A NaN is refused and logged.
std::optional<rtm::vector4f>
ReadVector(const ScriptVector3* vector, const std::string_view what) {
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
Entity
ResolveBodyEntity(ScriptContext* context, const uint64_t handle) {
   return IsScriptContextValid(context) ? ResolveScriptEntity(*context, handle) : Entity{};
}


// Bodies

int32_t
GetBodyType(ScriptContext* context, const uint64_t entity, ScriptBodyType* type) {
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


int32_t
GetMass(ScriptContext* context, const uint64_t entity, float* mass) {
   return CallSafely("GetMass", 0, [&] {
      const Entity resolved = ResolveBodyEntity(context, entity);
      if (resolved.IsNull() || !mass) {
         return 0;
      }
      *mass = context->physics.GetMass(resolved);
      return 1;
   });
}


int32_t
GetLinearVelocity(ScriptContext* context, const uint64_t entity, ScriptVector3* velocity) {
   return CallSafely("GetLinearVelocity", 0, [&] {
      const Entity resolved = ResolveBodyEntity(context, entity);
      if (resolved.IsNull() || !velocity) {
         return 0;
      }
      *velocity = ToScriptVector3(context->physics.GetLinearVelocity(resolved));
      return 1;
   });
}


int32_t
SetLinearVelocity(ScriptContext* context, const uint64_t entity, const ScriptVector3* velocity) {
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


int32_t
GetAngularVelocity(ScriptContext* context, const uint64_t entity, ScriptVector3* velocity) {
   return CallSafely("GetAngularVelocity", 0, [&] {
      const Entity resolved = ResolveBodyEntity(context, entity);
      if (resolved.IsNull() || !velocity) {
         return 0;
      }
      *velocity = ToScriptVector3(context->physics.GetAngularVelocity(resolved));
      return 1;
   });
}


int32_t
SetAngularVelocity(ScriptContext* context, const uint64_t entity, const ScriptVector3* velocity) {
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


int32_t
ApplyForce(ScriptContext* context, const uint64_t entity, const ScriptVector3* force, const ScriptVector3* point) {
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


int32_t
ApplyTorque(ScriptContext* context, const uint64_t entity, const ScriptVector3* torque) {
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


int32_t
ApplyImpulse(ScriptContext* context, const uint64_t entity, const ScriptVector3* impulse, const ScriptVector3* point) {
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


int32_t
ApplyAngularImpulse(ScriptContext* context, const uint64_t entity, const ScriptVector3* impulse) {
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


int32_t
Teleport(ScriptContext* context, const uint64_t entity, const ScriptVector3* position) {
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
Entity
ResolveIgnored(const ScriptContext& context, const uint64_t ignored) {
   return ignored != 0 ? FromScriptHandle(context, ignored) : Entity{};
}


// A direction to cast along, which must be finite and not zero; it is made unit length, as the
// physics world expects.
std::optional<rtm::vector4f>
ReadDirection(const ScriptVector3* direction) {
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


void
WriteHit(const ScriptContext& context, const PhysicsHit& hit, ScriptHit& result) {
   result = {.entity = ToScriptHandle(hit.entity, context.session), .point = ToScriptVector3(hit.point), .normal = ToScriptVector3(hit.normal), .distance = hit.distance, .bone = hit.bone ? static_cast<int32_t>(*hit.bone) : -1};
}


int32_t
CastRay(ScriptContext* context, const ScriptVector3* origin, const ScriptVector3* direction, const float maxDistance, const uint64_t ignored, const uint32_t layerMask, ScriptHit* hit) {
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


int32_t
CastSphere(ScriptContext* context, const ScriptVector3* origin, const float radius, const ScriptVector3* direction, const float maxDistance, const uint64_t ignored, const uint32_t layerMask, ScriptHit* hit) {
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


int32_t
CastCapsule(ScriptContext* context, const ScriptVector3* start, const ScriptVector3* end, const float radius, const ScriptVector3* direction, const float maxDistance, const uint64_t ignored, const uint32_t layerMask, ScriptHit* hit) {
   return CallSafely("CastCapsule", 0, [&] {
      if (!IsScriptContextValid(context) || !hit || !std::isfinite(maxDistance) || !std::isfinite(radius) || radius < 0.0f) {
         return 0;
      }
      const std::optional<rtm::vector4f> from = ReadVector(start, "start");
      const std::optional<rtm::vector4f> to = ReadVector(end, "end");
      const std::optional<rtm::vector4f> along = ReadDirection(direction);
      if (!from || !to || !along) {
         return 0;
      }
      const std::optional<PhysicsHit> found = context->physics.CastCapsule(*from, *to, radius, *along, maxDistance, ResolveIgnored(*context, ignored), layerMask);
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
int32_t
OverlapSphere(ScriptContext* context, const ScriptVector3* center, const float radius, const uint32_t layerMask, uint64_t* entities, const int32_t capacity) {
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
int32_t
GetSensorOverlaps(ScriptContext* context, const uint64_t sensor, uint64_t* entities, const int32_t capacity) {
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


int32_t
FindCollisionLayer(ScriptContext* context, const char* name, const int32_t length) {
   return CallSafely("FindCollisionLayer", -1, [&] {
      std::string_view layerName;
      if (!IsScriptContextValid(context) || !ToScriptStringView(name, length, layerName)) {
         return -1;
      }
      const std::optional<uint32_t> layer = context->physics.GetCollisionLayers().Find(layerName);
      return layer ? static_cast<int32_t>(*layer) : -1;
   });
}


// Characters

// The entity's CharacterController, or null if the handle is stale or it has none (reported
// once).
CharacterController*
ResolveCharacter(ScriptContext* context, const uint64_t handle, Entity& entity) {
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


int32_t
GetCharacterState(ScriptContext* context, const uint64_t entity, ScriptCharacterState* state) {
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


int32_t
SetCharacterVerticalSpeed(ScriptContext* context, const uint64_t entity, const float speed) {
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


int32_t
JumpCharacter(ScriptContext* context, const uint64_t entity, const float speed) {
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


int32_t
SetCharacterSuspended(ScriptContext* context, const uint64_t entity, const int32_t isSuspended) {
   return CallSafely("SetCharacterSuspended", 0, [&] {
      Entity resolved;
      if (!ResolveCharacter(context, entity, resolved)) {
         return 0;
      }
      context->physics.SetCharacterSuspended(resolved, isSuspended != 0);
      return 1;
   });
}


int32_t
IsCharacterSuspended(ScriptContext* context, const uint64_t entity) {
   return CallSafely("IsCharacterSuspended", 0, [&] {
      Entity resolved;
      if (!ResolveCharacter(context, entity, resolved)) {
         return 0;
      }
      return context->physics.IsCharacterSuspended(resolved) ? 1 : 0;
   });
}


// Ragdolls

// The entity a ragdoll function is about, or null if the handle is stale, it has no Ragdoll
// (reported once), or there is no ragdoll system to ask (a context made outside a World).
Entity
ResolveRagdoll(ScriptContext* context, const uint64_t handle) {
   if (!IsScriptContextValid(context)) {
      return {};
   }
   const Entity entity = ResolveScriptEntity(*context, handle);
   if (entity.IsNull()) {
      return {};
   }
   if (!context->scene.Has<Ragdoll>(entity)) {
      ReportMissingComponent(*context, handle, RagdollComponentKind, "Ragdoll");
      return {};
   }
   if (!context->ragdolls) {
      PKZL_LOG_ERROR("A script called a ragdoll function where there are no ragdolls (outside a world). It was ignored.");
      return {};
   }
   return entity;
}


int32_t
GetRagdollBoneCount(ScriptContext* context, const uint64_t entity, int32_t* count) {
   return CallSafely("GetRagdollBoneCount", 0, [&] {
      const Entity resolved = count ? ResolveRagdoll(context, entity) : Entity{};
      if (resolved.IsNull()) {
         return 0;
      }
      *count = static_cast<int32_t>(context->ragdolls->GetBoneCount(context->scene, resolved));
      return 1;
   });
}


int32_t
FindRagdollBone(ScriptContext* context, const uint64_t entity, const char* name, const int32_t length) {
   return CallSafely("FindRagdollBone", -1, [&] {
      std::string_view joint;
      const Entity resolved = ResolveRagdoll(context, entity);
      if (resolved.IsNull() || !ToScriptStringView(name, length, joint)) {
         return -1;
      }
      const std::optional<uint32_t> bone = context->ragdolls->FindBone(context->scene, resolved, joint);
      return bone ? static_cast<int32_t>(*bone) : -1;
   });
}


int32_t
GetRagdollBoneName(ScriptContext* context, const uint64_t entity, const int32_t bone, const char** name, int32_t* length) {
   return CallSafely("GetRagdollBoneName", 0, [&] {
      const Entity resolved = name && length && bone >= 0 ? ResolveRagdoll(context, entity) : Entity{};
      if (resolved.IsNull()) {
         return 0;
      }
      const std::string* joint = context->ragdolls->GetBoneName(context->scene, resolved, static_cast<uint32_t>(bone));
      if (!joint) {
         return 0;
      }
      *name = joint->data();
      *length = static_cast<int32_t>(joint->size());
      return 1;
   });
}


int32_t
GetRagdollBonePose(ScriptContext* context, const uint64_t entity, const int32_t bone, ScriptVector3* position, ScriptQuaternion* rotation) {
   return CallSafely("GetRagdollBonePose", 0, [&] {
      const Entity resolved = position && rotation && bone >= 0 ? ResolveRagdoll(context, entity) : Entity{};
      if (resolved.IsNull()) {
         return 0;
      }
      const std::optional<RagdollBonePose> pose = context->physics.GetRagdollBonePose(resolved, static_cast<uint32_t>(bone));
      if (!pose) {
         return 0;
      }
      *position = ToScriptVector3(pose->position);
      *rotation = {rtm::quat_get_x(pose->rotation), rtm::quat_get_y(pose->rotation), rtm::quat_get_z(pose->rotation), rtm::quat_get_w(pose->rotation)};
      return 1;
   });
}


int32_t
ApplyRagdollImpulse(ScriptContext* context, const uint64_t entity, const int32_t bone, const ScriptVector3* impulse, const ScriptVector3* point) {
   return CallSafely("ApplyRagdollImpulse", 0, [&] {
      const Entity resolved = ResolveRagdoll(context, entity);
      const std::optional<rtm::vector4f> value = ReadVector(impulse, "impulse");
      const std::optional<rtm::vector4f> at = ReadVector(point, "point");
      // A point given but not finite refuses the call rather than pushing through the centre.
      if (resolved.IsNull() || !value || bone < 0 || (point && !at)) {
         return 0;
      }
      context->ragdolls->ApplyImpulse(context->scene, resolved, static_cast<uint32_t>(bone), *value, at);
      return 1;
   });
}


int32_t
ApplyRagdollAngularImpulse(ScriptContext* context, const uint64_t entity, const int32_t bone, const ScriptVector3* impulse) {
   return CallSafely("ApplyRagdollAngularImpulse", 0, [&] {
      const Entity resolved = ResolveRagdoll(context, entity);
      const std::optional<rtm::vector4f> value = ReadVector(impulse, "angular impulse");
      if (resolved.IsNull() || !value || bone < 0) {
         return 0;
      }
      context->ragdolls->ApplyAngularImpulse(context->scene, resolved, static_cast<uint32_t>(bone), *value);
      return 1;
   });
}


int32_t
StartRagdollMoving(ScriptContext* context, const uint64_t entity, const ScriptTransform* earlierPose, const int32_t count, const float elapsed) {
   return CallSafely("StartRagdollMoving", 0, [&] {
      const Entity resolved = earlierPose && count > 0 ? ResolveRagdoll(context, entity) : Entity{};
      if (resolved.IsNull()) {
         return 0;
      }
      std::vector<rtm::vqvf> pose;
      pose.reserve(static_cast<size_t>(count));
      for (const ScriptTransform& joint : std::span(earlierPose, static_cast<size_t>(count))) {
         const std::optional<rtm::vqvf> transform = ReadJointTransform(joint);
         if (!transform) {
            return 0;
         }
         pose.push_back(*transform);
      }
      if (!context->ragdolls->StartMoving(context->scene, resolved, pose, elapsed)) {
         PKZL_LOG_ERROR("A script called Ragdoll.StartMoving with {} joints and {} seconds. It takes every joint of the character's skeleton, once it has loaded, and a time above zero. It was ignored.", count, elapsed);
         return 0;
      }
      return 1;
   });
}


int32_t
GetRagdollFacing(ScriptContext* context, const uint64_t entity, int32_t* facing) {
   return CallSafely("GetRagdollFacing", 0, [&] {
      const Entity resolved = facing ? ResolveRagdoll(context, entity) : Entity{};
      if (resolved.IsNull()) {
         return 0;
      }
      const std::optional<RagdollFacing> found = context->ragdolls->GetFacing(context->physics, resolved);
      if (!found) {
         return 0;
      }
      *facing = *found == RagdollFacing::Up ? 0 : 1;
      return 1;
   });
}


int32_t
ApplyBlast(ScriptContext* context, const ScriptBlast* blast) {
   return CallSafely("ApplyBlast", 0, [&] {
      if (!IsScriptContextValid(context) || !blast) {
         return 0;
      }
      const std::optional<rtm::vector4f> center = ReadVector(&blast->center, "blast centre");
      const bool isFinite = std::isfinite(blast->radius) && std::isfinite(blast->speed) && std::isfinite(blast->spin) && std::isfinite(blast->lift);
      if (!center || !isFinite) {
         return 0;
      }
      if (!context->ragdolls) {
         PKZL_LOG_ERROR("A script called Physics.Blast where there are no ragdolls (outside a world). It was ignored.");
         return 0;
      }
      context->ragdolls->ApplyBlast(context->scene, context->physics, {
                                                                         .center = *center,
                                                                         .radius = blast->radius,
                                                                         .speed = blast->speed,
                                                                         .spin = blast->spin,
                                                                         .lift = blast->lift,
                                                                         .layerMask = blast->layerMask,
                                                                         .isSwitchingOn = blast->isSwitchingOn != 0,
                                                                      });
      return 1;
   });
}

}


void
SetScriptPhysicsApiFunctions(NativeApi& api) {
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
   api.castCapsule = &CastCapsule;
   api.overlapSphere = &OverlapSphere;
   api.getSensorOverlaps = &GetSensorOverlaps;
   api.findCollisionLayer = &FindCollisionLayer;

   api.getCharacterState = &GetCharacterState;
   api.setCharacterVerticalSpeed = &SetCharacterVerticalSpeed;
   api.jumpCharacter = &JumpCharacter;
   api.setCharacterSuspended = &SetCharacterSuspended;
   api.isCharacterSuspended = &IsCharacterSuspended;

   api.getRagdollBoneCount = &GetRagdollBoneCount;
   api.findRagdollBone = &FindRagdollBone;
   api.getRagdollBoneName = &GetRagdollBoneName;
   api.getRagdollBonePose = &GetRagdollBonePose;
   api.applyRagdollImpulse = &ApplyRagdollImpulse;
   api.applyRagdollAngularImpulse = &ApplyRagdollAngularImpulse;
   api.getRagdollFacing = &GetRagdollFacing;
   api.startRagdollMoving = &StartRagdollMoving;
   api.applyBlast = &ApplyBlast;
}

}
