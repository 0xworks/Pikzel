#pragma once

#include <cstddef>
#include <cstdint>

// The native/managed boundary: the tables of function pointers the engine and its managed
// assembly (src/Pikzel.Managed) exchange when the script host starts, and the plain structs
// passed through them (see ScriptHost.h and docs/Scripting.md).
//
// Every type here has an exact twin on the managed side, in src/Pikzel.Managed/Interop, and the
// two must describe the same memory. So that a mismatch is caught rather than read as garbage,
// the managed Initialize is given an InteropLayout, the size of each shared type (and the offsets
// that could differ), and refuses to start if they differ from its own.
//
// The rules for anything crossing the boundary:
//
//  - Only blittable types: fixed-size integers and floats, enums with a fixed underlying type,
//    pointers, and structs of those. They have the same representation on both sides, so nothing
//    is converted or copied by a marshaller. bool is not used: C++ and .NET disagree on its size.
//  - Strings are UTF-8, passed as a pointer to the first byte and a length in bytes, with no
//    terminating zero required. The memory belongs to the caller and is only valid for the call.
//  - Exceptions never cross. Every managed entry point catches everything and returns a
//    ScriptResult, and every native function managed code calls catches everything too: an
//    exception unwinding into frames from the other side's runtime terminates the process.
//  - Calls are made on the main thread (the thread that created the ScriptHost).
namespace Pikzel {

// What a managed entry point reports back.
enum class ScriptResult : int32_t {
   Success = 0,
   // The managed code threw. The exception has already been logged.
   Exception = 1,
   // Initialize was given a layout it does not expect: the native and managed definitions in
   // this file and in Pikzel.Managed/Interop differ.
   LayoutMismatch = 2,
};

// The severity of a message logged from managed code. Matches Pikzel.LogLevel.
enum class ScriptLogLevel : int32_t {
   Info = 0,
   Warning = 1,
   Error = 2,
};

// Math values, as System.Numerics lays them out: Vector2 is X, Y; Vector3 is X, Y, Z; Quaternion
// is X, Y, Z, W, with W the scalar part, which is also RTM's order. Each is packed floats with no
// padding, unlike rtm::vector4f and rtm::quatf, which are 16-byte SIMD registers, so the engine
// converts component by component (see ScriptApi.cpp) rather than copying bytes.
struct ScriptVector2 {
   float x = 0.0f;
   float y = 0.0f;
};

struct ScriptVector3 {
   float x = 0.0f;
   float y = 0.0f;
   float z = 0.0f;
};

struct ScriptQuaternion {
   float x = 0.0f;
   float y = 0.0f;
   float z = 0.0f;
   float w = 1.0f;
};

// An entity's transform, local or world, as one value (Pikzel.Interop.TransformData).
struct ScriptTransform {
   ScriptVector3 translation;
   ScriptQuaternion rotation;
   ScriptVector3 scale = {1.0f, 1.0f, 1.0f};
};

static_assert(sizeof(ScriptVector2) == 8 && sizeof(ScriptVector3) == 12 && sizeof(ScriptQuaternion) == 16, "Script math types must be packed floats, as System.Numerics lays them out");
static_assert(offsetof(ScriptTransform, rotation) == 12 && offsetof(ScriptTransform, scale) == 28 && sizeof(ScriptTransform) == 40, "ScriptTransform must have no padding");

// A linear color with alpha (Pikzel.Color), as the renderer's debug lines take it.
struct ScriptColor {
   float r = 1.0f;
   float g = 1.0f;
   float b = 1.0f;
   float a = 1.0f;
};

static_assert(sizeof(ScriptColor) == 16, "ScriptColor must be four packed floats");

// A Guid (see Core/Guid.h), such as an asset's id (Pikzel.AssetId): two 64-bit halves, high first,
// as the engine's own Guid is.
struct ScriptGuid {
   uint64_t high = 0;
   uint64_t low = 0;
};

static_assert(sizeof(ScriptGuid) == 16, "ScriptGuid must be two packed 64-bit integers");

// How text is drawn by the UI (Pikzel.Ui.Text, see UI/UiContext.h): where, in what font, size and
// colours. font is a font asset's id, or null for the default font. anchor is a UiAnchor and align a
// TextAlign, as integers. Sizes and offsets are in the UI's units, the outline's width in ems.
struct ScriptUiText {
   ScriptGuid font;
   ScriptColor color;
   ScriptColor outlineColor;
   ScriptVector2 offset;
   float size = 0.0f;
   float maxWidth = 0.0f;
   float outlineWidth = 0.0f;
   int32_t anchor = 0;
   int32_t align = 0;
   int32_t reserved = 0;
};

static_assert(offsetof(ScriptUiText, offset) == 48 && offsetof(ScriptUiText, align) == 72 && sizeof(ScriptUiText) == 80, "ScriptUiText must have no hidden padding");

// How a button is drawn and placed by the UI (Pikzel.Ui.Button, see UiButtonStyle in
// UI/UiContext.h): its label's style, with the button's anchor and offset, and the button's own
// colours and sizes, in the UI's units. isDefaultFocus is 0 or 1.
struct ScriptUiButton {
   ScriptUiText text;
   ScriptColor background;
   ScriptColor hoveredBackground;
   ScriptColor pressedBackground;
   ScriptColor focusColor;
   ScriptVector2 padding;
   ScriptVector2 minSize;
   float focusWidth = 0.0f;
   int32_t isDefaultFocus = 0;
};

static_assert(offsetof(ScriptUiButton, padding) == 144 && offsetof(ScriptUiButton, isDefaultFocus) == 164 && sizeof(ScriptUiButton) == 168, "ScriptUiButton must have no hidden padding");

// Whether a transform is relative to the entity's parent (its Transform component) or to the scene.
enum class ScriptSpace : int32_t {
   Local = 0,
   World = 1,
};

// The kind of an entity's physics body (Pikzel.BodyType). The values after None match
// Pikzel::BodyType's.
enum class ScriptBodyType : int32_t {
   None = -1,
   Static = 0,
   Kinematic = 1,
   Dynamic = 2,
};

// What a ray or sphere cast hit (Pikzel.PhysicsHit): the entity whose collider it hit, the point
// on its surface and the surface's normal there, in world space, how far the cast travelled, and,
// for a ragdoll's body, which of the ragdoll's bones it was (-1 for none).
struct ScriptHit {
   uint64_t entity = 0;
   ScriptVector3 point;
   ScriptVector3 normal;
   float distance = 0.0f;
   int32_t bone = -1;
};

static_assert(offsetof(ScriptHit, point) == 8 && offsetof(ScriptHit, distance) == 32 && sizeof(ScriptHit) == 40, "ScriptHit must have no hidden padding");

// A blast from a point (Pikzel::RagdollBlast, Pikzel.Physics.Blast).
struct ScriptBlast {
   ScriptVector3 center;
   float radius = 0.0f;
   float speed = 0.0f;
   float spin = 0.0f;
   float lift = 0.0f;
   uint32_t layerMask = 0;
   int32_t isSwitchingOn = 0;
};

static_assert(offsetof(ScriptBlast, radius) == 12 && sizeof(ScriptBlast) == 36, "ScriptBlast must have no hidden padding");

// A kind of joint component (Pikzel::JointType, in the same order).
enum class ScriptJointType : int32_t {
   Hinge = 0,
   Slider = 1,
   Ball = 2,
   Fixed = 3,
   Distance = 4,
   Wheel = 5,
};

// What a CharacterController and physics say about a character (Pikzel.CharacterController).
struct ScriptCharacterState {
   // How fast the character really moved over the ground, as physics measured it.
   ScriptVector3 groundVelocity;
   // The normal of the ground its spring's ray last hit, and whether it hit anything.
   ScriptVector3 groundNormal = {0.0f, 1.0f, 0.0f};
   float verticalSpeed = 0.0f;
   int32_t isGrounded = 0;
   int32_t hasGround = 0;
   // 0 for kinematic movement, 1 for dynamic (Pikzel::CharacterMovement).
   int32_t movement = 0;
};

static_assert(offsetof(ScriptCharacterState, groundNormal) == 12 && sizeof(ScriptCharacterState) == 40, "ScriptCharacterState must have no hidden padding");

// What happened to an entity in the physics world, for its script (see ScriptPhysicsEvent).
enum class ScriptPhysicsEventKind : int32_t {
   SensorEnter = 0,
   SensorExit = 1,
   ContactBegin = 2,
   ContactEnd = 3,
   ContactHit = 4,
   JointBreak = 5,
};

// One call to make on one script: receiver's script is told kind, about other. An event between
// two scripted entities becomes two of these, one for each (see ScriptSystem::LateUpdate).
//
//  - Sensor events: other is the visitor, for the sensor's script, and the sensor, for the
//    visitor's.
//  - Contacts and hits: other is the other entity. A hit's point is in world space, and its
//    normal points from the receiver towards other.
//  - Joint breaks: joint is the entity the joint component is on, other is the entity it was
//    tied to (0 for the world) if the receiver is the joint's own entity, or the joint's entity if
//    the receiver is the one it was tied to.
struct ScriptPhysicsEvent {
   uint64_t receiver = 0;
   uint64_t other = 0;
   uint64_t joint = 0;
   ScriptVector3 point;
   ScriptVector3 normal;
   float approachSpeed = 0.0f;
   ScriptPhysicsEventKind kind = ScriptPhysicsEventKind::SensorEnter;
   ScriptJointType jointType = ScriptJointType::Hinge;
   int32_t reserved = 0;
};

static_assert(offsetof(ScriptPhysicsEvent, point) == 24 && offsetof(ScriptPhysicsEvent, kind) == 52 && sizeof(ScriptPhysicsEvent) == 64, "ScriptPhysicsEvent must have no hidden padding");

// What an Animator's animation did (see ScriptAnimationEvent). Matches Pikzel::AnimationEventKind.
enum class ScriptAnimationEventKind : int32_t {
   Clip = 0,
   StateEntered = 1,
   StateExited = 2,
};

// One animation event for one script: the script on the entity with the Animator whose clip, or
// graph, passed the event in this frame's update (see Animator::Events). The name, a clip event's
// or a state's, is nameLength bytes of UTF-8 at nameOffset in ScriptEvents::text, rather than a
// pointer into the Animator, so that a handler removing the Animator cannot leave later events
// pointing at freed memory. clip is the clip a clip event came from, and null for a state's.
// timeInState is AnimationEvent::timeInState.
struct ScriptAnimationEvent {
   uint64_t receiver = 0;
   ScriptGuid clip;
   int32_t nameOffset = 0;
   int32_t nameLength = 0;
   ScriptAnimationEventKind kind = ScriptAnimationEventKind::Clip;
   float timeInState = 0.0f;
};

static_assert(offsetof(ScriptAnimationEvent, nameOffset) == 24 && offsetof(ScriptAnimationEvent, kind) == 32 && sizeof(ScriptAnimationEvent) == 40, "ScriptAnimationEvent must have no hidden padding");

// What a native API function is called with, as its first argument: the scene and input the
// script system is running scripts against (see ScriptApi.h). Managed code never looks inside it.
// It holds it only while the engine is inside UpdateScripts, so a script cannot call the engine
// at any other time.
struct ScriptContext;

// The engine functions managed code can call (Pikzel.Interop.NativeApi).
//
// Entities are passed as a uint64_t script handle: the entity's own handle (Entity::GetHandle)
// in the low 32 bits, and the script system's session number in the high 32 (see ScriptSystem.h),
// so a handle kept from an earlier play, or another scene, is recognised as stale. Zero is the
// null handle. Functions given a stale handle log it, and return 0 (false) without touching
// anything; those that read something leave their outputs as they were.
struct NativeApi {
   // Logs a message to the application logger.
   void (*log)(ScriptLogLevel level, const char* message, int32_t length);
   // A trivial function for testing the managed->native direction.
   int32_t (*multiply)(int32_t a, int32_t b);

   // Entities. getEntityName gives the entity's Name (empty if it has none) as a pointer to
   // the engine's own copy, which is valid until the scene changes: the caller copies it at once.
   int32_t (*isEntityValid)(ScriptContext* context, uint64_t entity);
   int32_t (*getEntityName)(ScriptContext* context, uint64_t entity, const char** name, int32_t* length);
   // The first entity with the given Name, or 0. A linear search: for finding things once, in
   // OnCreate, not every frame.
   uint64_t (*findEntityByName)(ScriptContext* context, const char* name, int32_t length);
   // Destroys the entity, and everything below it, once the current call into managed code
   // returns: scripts later in the same batch, and events about it in the same batch, still find
   // it whole.
   int32_t (*destroyEntity)(ScriptContext* context, uint64_t entity);
   // An entity's Id (see Scene/Components/Identity.h), which, unlike its handle, is saved with
   // the scene, and the entity with a given Id, or 0. Script fields that hold entities are saved
   // as Ids (see "Script fields" in docs/Scripting.md). getEntityId fails, without logging, for a
   // stale handle: a field may well hold an entity that has since been destroyed.
   int32_t (*getEntityId)(ScriptContext* context, uint64_t entity, uint64_t* id);
   uint64_t (*findEntityById)(ScriptContext* context, uint64_t id);

   // Transforms.
   int32_t (*getTransform)(ScriptContext* context, uint64_t entity, ScriptSpace space, ScriptTransform* transform);
   int32_t (*setTransform)(ScriptContext* context, uint64_t entity, ScriptSpace space, const ScriptTransform* transform);

   // Input actions, by name (see Input/InputMap.h). An action the project does not define reads
   // as nothing.
   int32_t (*isActionDown)(ScriptContext* context, const char* action, int32_t length);
   int32_t (*isActionPressed)(ScriptContext* context, const char* action, int32_t length);
   int32_t (*isActionReleased)(ScriptContext* context, const char* action, int32_t length);
   float (*getActionAxis)(ScriptContext* context, const char* action, int32_t length);
   void (*getActionAxis2D)(ScriptContext* context, const char* action, int32_t length, ScriptVector2* value);

   // The camera stack (see Scene/CameraSystem.h). getActiveCamera returns the camera the scene is
   // seen from, or 0 if the scene has none. pushCamera and removeCamera fail only for a stale
   // handle; pushing an entity without a Camera component is allowed, as in C++, and logged.
   uint64_t (*getActiveCamera)(ScriptContext* context);
   int32_t (*pushCamera)(ScriptContext* context, uint64_t camera);
   int32_t (*removeCamera)(ScriptContext* context, uint64_t camera);

   // Physics bodies (see Physics/PhysicsWorld.h). Vectors are in world space. An entity without a
   // body has type None, mass and velocities of zero, and ignores what is applied to it, as the
   // physics world does; only a stale handle fails. point may be null, for the centre of mass.
   int32_t (*getBodyType)(ScriptContext* context, uint64_t entity, ScriptBodyType* type);
   int32_t (*getMass)(ScriptContext* context, uint64_t entity, float* mass);
   int32_t (*getLinearVelocity)(ScriptContext* context, uint64_t entity, ScriptVector3* velocity);
   int32_t (*setLinearVelocity)(ScriptContext* context, uint64_t entity, const ScriptVector3* velocity);
   int32_t (*getAngularVelocity)(ScriptContext* context, uint64_t entity, ScriptVector3* velocity);
   int32_t (*setAngularVelocity)(ScriptContext* context, uint64_t entity, const ScriptVector3* velocity);
   int32_t (*applyForce)(ScriptContext* context, uint64_t entity, const ScriptVector3* force, const ScriptVector3* point);
   int32_t (*applyTorque)(ScriptContext* context, uint64_t entity, const ScriptVector3* torque);
   int32_t (*applyImpulse)(ScriptContext* context, uint64_t entity, const ScriptVector3* impulse, const ScriptVector3* point);
   int32_t (*applyAngularImpulse)(ScriptContext* context, uint64_t entity, const ScriptVector3* impulse);
   int32_t (*teleport)(ScriptContext* context, uint64_t entity, const ScriptVector3* position);

   // Queries. A cast returns 1 and fills in hit if it hit something. ignored may be 0. A stale
   // ignored handle ignores nothing. overlapSphere and getSensorOverlaps write up to capacity
   // entities and return how many they found, which may be more. findCollisionLayer returns a
   // layer's index, or -1.
   int32_t (*castRay)(ScriptContext* context, const ScriptVector3* origin, const ScriptVector3* direction, float maxDistance, uint64_t ignored, uint32_t layerMask, ScriptHit* hit);
   int32_t (*castSphere)(ScriptContext* context, const ScriptVector3* origin, float radius, const ScriptVector3* direction, float maxDistance, uint64_t ignored, uint32_t layerMask, ScriptHit* hit);
   int32_t (*castCapsule)(ScriptContext* context, const ScriptVector3* start, const ScriptVector3* end, float radius, const ScriptVector3* direction, float maxDistance, uint64_t ignored, uint32_t layerMask, ScriptHit* hit);
   int32_t (*overlapSphere)(ScriptContext* context, const ScriptVector3* center, float radius, uint32_t layerMask, uint64_t* entities, int32_t capacity);
   int32_t (*getSensorOverlaps)(ScriptContext* context, uint64_t sensor, uint64_t* entities, int32_t capacity);
   int32_t (*findCollisionLayer)(ScriptContext* context, const char* name, int32_t length);

   // Characters (CharacterController). jumpCharacter does what PlayerCharacter does for its jump
   // action: if the character is on the ground, it sets VerticalSpeed and marks it no longer
   // grounded, and returns 1; otherwise it returns 0.
   int32_t (*getCharacterState)(ScriptContext* context, uint64_t entity, ScriptCharacterState* state);
   int32_t (*setCharacterVerticalSpeed)(ScriptContext* context, uint64_t entity, float speed);
   int32_t (*jumpCharacter)(ScriptContext* context, uint64_t entity, float speed);
   // Takes the character out of the physics world, or puts it back (PhysicsWorld::SetCharacterSuspended),
   // for moves that root motion carries where the capsule cannot go. isCharacterSuspended returns
   // 1 while it is suspended.
   int32_t (*setCharacterSuspended)(ScriptContext* context, uint64_t entity, int32_t isSuspended);
   int32_t (*isCharacterSuspended)(ScriptContext* context, uint64_t entity);

   // Ragdolls (see Scene/RagdollSystem.h), by bone index, as a hit names them. An entity without
   // a Ragdoll is reported (once) and refused. Its bones come from its ragdoll asset: none while it
   // loads. findRagdollBone returns a bone's index by its joint's name, or -1; getRagdollBoneName
   // gives the name as a pointer to the asset's own copy, which the caller copies at once.
   // getRagdollBonePose returns 0 while the ragdoll has no bodies. Impulses (point may be null) are
   // kept until the ragdoll simulates, at the next physics step (see RagdollSystem::ApplyImpulse).
   // getRagdollFacing writes 0 for face up and 1 for face down, and returns 0 while the ragdoll
   // has no bodies. applyBlast throws bodies and ragdolls (see RagdollSystem::ApplyBlast).
   int32_t (*getRagdollBoneCount)(ScriptContext* context, uint64_t entity, int32_t* count);
   int32_t (*findRagdollBone)(ScriptContext* context, uint64_t entity, const char* name, int32_t length);
   int32_t (*getRagdollBoneName)(ScriptContext* context, uint64_t entity, int32_t bone, const char** name, int32_t* length);
   int32_t (*getRagdollBonePose)(ScriptContext* context, uint64_t entity, int32_t bone, ScriptVector3* position, ScriptQuaternion* rotation);
   int32_t (*applyRagdollImpulse)(ScriptContext* context, uint64_t entity, int32_t bone, const ScriptVector3* impulse, const ScriptVector3* point);
   int32_t (*applyRagdollAngularImpulse)(ScriptContext* context, uint64_t entity, int32_t bone, const ScriptVector3* impulse);
   int32_t (*getRagdollFacing)(ScriptContext* context, uint64_t entity, int32_t* facing);
   // startRagdollMoving switches a ragdoll on at the speed that takes it from earlierPose to this
   // frame's pose in elapsed seconds. earlierPose has count transforms, one per joint, in model
   // space (see RagdollSystem::StartMoving).
   int32_t (*startRagdollMoving)(ScriptContext* context, uint64_t entity, const ScriptTransform* earlierPose, int32_t count, float elapsed);
   int32_t (*applyBlast)(ScriptContext* context, const ScriptBlast* blast);

   // Components (see "Component access" in docs/Scripting.md), by their index in the table of
   // components scripts know: the order of the generated C# wrappers, whose names the script
   // system resolved against its ComponentRegistry when it was made (see ScriptComponents.h).
   // hasComponent reports nothing missing: asking is not a mistake. addComponent adds a
   // default-constructed component, unless the entity has one already, and returns 1 if it has
   // one afterwards; removeComponent returns 1 if there was one to remove. Every entity has the
   // core components (Transform, Name), which can be neither added nor removed.
   int32_t (*hasComponent)(ScriptContext* context, uint64_t entity, int32_t component);
   int32_t (*addComponent)(ScriptContext* context, uint64_t entity, int32_t component);
   int32_t (*removeComponent)(ScriptContext* context, uint64_t entity, int32_t component);

   // A field of a component, by the component's index in the table and the field's among that
   // component's fields in it. One pair for each kind of value a field scripts see can hold,
   // written once for every component: each resolves the entity, finds the component through its
   // description's tryGet and the field through its access function, and checks that the field
   // holds that kind of value. A stale entity, or one without the component, is reported (once)
   // and refused, as is setting a field that is not editable, or to a value that is not finite, or
   // not one of an enum's. Vector3 covers Vector3 and Float3 fields; an enum is passed as its
   // value; an asset as its Guid; an entity as a script handle (0 for none), which the field holds
   // as the entity's Id.
   int32_t (*getBoolField)(ScriptContext* context, uint64_t entity, int32_t component, int32_t field, int32_t* value);
   int32_t (*setBoolField)(ScriptContext* context, uint64_t entity, int32_t component, int32_t field, int32_t value);
   int32_t (*getFloatField)(ScriptContext* context, uint64_t entity, int32_t component, int32_t field, float* value);
   int32_t (*setFloatField)(ScriptContext* context, uint64_t entity, int32_t component, int32_t field, float value);
   int32_t (*getUint32Field)(ScriptContext* context, uint64_t entity, int32_t component, int32_t field, uint32_t* value);
   int32_t (*setUint32Field)(ScriptContext* context, uint64_t entity, int32_t component, int32_t field, uint32_t value);
   int32_t (*getVector3Field)(ScriptContext* context, uint64_t entity, int32_t component, int32_t field, ScriptVector3* value);
   int32_t (*setVector3Field)(ScriptContext* context, uint64_t entity, int32_t component, int32_t field, const ScriptVector3* value);
   int32_t (*getQuaternionField)(ScriptContext* context, uint64_t entity, int32_t component, int32_t field, ScriptQuaternion* value);
   int32_t (*setQuaternionField)(ScriptContext* context, uint64_t entity, int32_t component, int32_t field, const ScriptQuaternion* value);
   int32_t (*getEnumField)(ScriptContext* context, uint64_t entity, int32_t component, int32_t field, int64_t* value);
   int32_t (*setEnumField)(ScriptContext* context, uint64_t entity, int32_t component, int32_t field, int64_t value);
   int32_t (*getAssetField)(ScriptContext* context, uint64_t entity, int32_t component, int32_t field, ScriptGuid* value);
   int32_t (*setAssetField)(ScriptContext* context, uint64_t entity, int32_t component, int32_t field, const ScriptGuid* value);
   int32_t (*getEntityField)(ScriptContext* context, uint64_t entity, int32_t component, int32_t field, uint64_t* value);
   int32_t (*setEntityField)(ScriptContext* context, uint64_t entity, int32_t component, int32_t field, uint64_t value);

   // The Animator's graph inputs, triggers and targets, by name (see Scene/Components/Animator.h),
   // which are maps and runtime state, not fields scripts see. As PlayerCharacter does in C++: a
   // Float input (or a Bool, as 1 or 0) is set in Inputs, a Vector3 in Vector3Inputs, a Quaternion
   // in QuaternionInputs; a trigger is pushed onto Triggers, for the graph's next update; a target
   // input follows an entity (by its Id in Targets; 0 clears it). A get returns 0, leaving value as
   // it was, if the input has no value set on the Animator: the graph then uses its own default,
   // which the Animator does not know. Names are not checked against the graph, as the C++
   // Animator does not check them either.
   int32_t (*getAnimatorFloat)(ScriptContext* context, uint64_t entity, const char* name, int32_t length, float* value);
   int32_t (*setAnimatorFloat)(ScriptContext* context, uint64_t entity, const char* name, int32_t length, float value);
   int32_t (*getAnimatorVector3)(ScriptContext* context, uint64_t entity, const char* name, int32_t length, ScriptVector3* value);
   int32_t (*setAnimatorVector3)(ScriptContext* context, uint64_t entity, const char* name, int32_t length, const ScriptVector3* value);
   int32_t (*getAnimatorQuaternion)(ScriptContext* context, uint64_t entity, const char* name, int32_t length, ScriptQuaternion* value);
   int32_t (*setAnimatorQuaternion)(ScriptContext* context, uint64_t entity, const char* name, int32_t length, const ScriptQuaternion* value);
   // The value of the curve of that name in the pose last made (Animator::Curves). Returns 0, leaving
   // value alone, if the pose has none.
   int32_t (*getAnimatorCurve)(ScriptContext* context, uint64_t entity, const char* name, int32_t length, float* value);
   int32_t (*fireAnimatorTrigger)(ScriptContext* context, uint64_t entity, const char* name, int32_t length);
   int32_t (*setAnimatorTarget)(ScriptContext* context, uint64_t entity, const char* name, int32_t length, uint64_t target);
   // Sets the Animator's warp target of that name (Animator::WarpTargets) to a world position and
   // facing, or, with position null, removes it.
   int32_t (*setAnimatorWarpTarget)(ScriptContext* context, uint64_t entity, const char* name, int32_t length, const ScriptVector3* position, const ScriptQuaternion* rotation);
   // Sets the Animator's fixed target of that name (Animator::TargetTransforms) to a world
   // position and rotation, or, with position null, removes it.
   int32_t (*setAnimatorTargetTransform)(ScriptContext* context, uint64_t entity, const char* name, int32_t length, const ScriptVector3* position, const ScriptQuaternion* rotation);

   // Debug drawing (Pikzel.DebugDraw). drawLine adds a line, in world space, to those drawn over
   // the scene until scripts next run (see ScriptSystem::GetDebugLines): a script draws its lines
   // every frame it wants them seen. A line with a coordinate or color that is not finite is
   // refused, as is any line past the frame's limit.
   int32_t (*drawLine)(ScriptContext* context, const ScriptVector3* from, const ScriptVector3* to, const ScriptColor* color);

   // The game's time scale (Pikzel.Time.TimeScale, see "Time scale" in Scene/World.h), which takes
   // effect from the next frame. A scale that is negative or not finite is refused. Read through
   // ScriptUpdate, which carries this frame's.
   int32_t (*setTimeScale)(ScriptContext* context, float timeScale);

   // Asks for the game to end after this frame (Pikzel.Application.Quit, see "Quitting" in
   // Scene/World.h). What ending means is the program's: a player closes, an editor stops playing.
   int32_t (*requestQuit)(ScriptContext* context);
   // Whether the game fills the screen (Pikzel.Application.IsFullscreen, see "Full screen" in
   // Scene/World.h). A change applies once the frame is over, where the program running the game
   // has a window to change: the editor keeps its own.
   int32_t (*getFullscreen)(ScriptContext* context, int32_t* isFullscreen);
   int32_t (*setFullscreen)(ScriptContext* context, int32_t isFullscreen);
   // How well the game is drawn (Pikzel.Application.RenderQuality, see "Quality" in Scene/World.h),
   // as a RenderQuality. Any other value is refused. A change applies from this frame's drawing,
   // where the program running the game follows it: the editor does not.
   int32_t (*getRenderQuality)(ScriptContext* context, int32_t* quality);
   int32_t (*setRenderQuality)(ScriptContext* context, int32_t quality);
   // Asks for the scene with the given asset id to play in place of this one once this frame is
   // over (Pikzel.Scene.Load, see "Changing scene" in Scene/World.h). A null id is refused.
   int32_t (*requestSceneLoad)(ScriptContext* context, const ScriptGuid* scene);

   // Skeletons (Pikzel.SkeletonPose, see "Procedural animation" in docs/Scripting.md), by joint
   // index, on an entity with a SkeletonPose; one without is reported (once) and refused. A
   // skeleton has no joints while it loads, in which case every joint is refused without a word.
   // findSkeletonJoint returns a joint's index by name, or -1; getSkeletonJointName gives the name
   // as a pointer to the skeleton asset's own copy, which the caller copies at once. Transforms
   // are in the skeleton's model space (the SkeletonPose entity's). getSkeletonJointTransforms
   // reads count joints from first: each one's override, if set, or else its place in the pose as
   // last posed. setSkeletonJointTransforms overrides count joints, joints[i] with transforms[i],
   // or joint i if joints is null; clearSkeletonJointOverrides gives count joints back to
   // animation, or every joint if joints is null. A batch with a joint out of range, or a
   // transform that is not finite or has a zero rotation, is refused whole.
   int32_t (*getSkeletonJointCount)(ScriptContext* context, uint64_t entity, int32_t* count);
   int32_t (*findSkeletonJoint)(ScriptContext* context, uint64_t entity, const char* name, int32_t length);
   int32_t (*getSkeletonJointName)(ScriptContext* context, uint64_t entity, int32_t joint, const char** name, int32_t* length);
   int32_t (*getSkeletonJointTransforms)(ScriptContext* context, uint64_t entity, int32_t first, int32_t count, ScriptTransform* transforms);
   int32_t (*setSkeletonJointTransforms)(ScriptContext* context, uint64_t entity, const int32_t* joints, const ScriptTransform* transforms, int32_t count);
   int32_t (*clearSkeletonJointOverrides)(ScriptContext* context, uint64_t entity, const int32_t* joints, int32_t count);

   // The hierarchy (see Scene::SetParent). getParent returns the entity's parent, or 0 for a root.
   // setParent makes entity the last child of parent (0 for a root), keeping its place in the world
   // if keepWorldTransform is 1, or else its Transform, which is then relative to the new parent;
   // a parent that is the entity itself, or below it, is refused, as the hierarchy would become a
   // cycle. getChildren writes up to capacity children, in order, and returns how many there are,
   // which may be more.
   uint64_t (*getParent)(ScriptContext* context, uint64_t entity);
   int32_t (*setParent)(ScriptContext* context, uint64_t entity, uint64_t parent, int32_t keepWorldTransform);
   int32_t (*getChildren)(ScriptContext* context, uint64_t entity, uint64_t* children, int32_t capacity);

   // Prefabs (Pikzel.Prefab, see Scene/Prefab.h). Makes an instance of the prefab under parent (0
   // for a root) and returns its root, or 0 if the prefab cannot be loaded, which is logged. With a
   // position and rotation, the root is placed there, in world space; with neither (both null), it
   // keeps the prefab root's Transform, relative to parent. Its scale is the prefab root's either
   // way. The prefab is loaded, and waited for, the first time it is instantiated in a play.
   uint64_t (*instantiatePrefab)(ScriptContext* context, const ScriptGuid* prefab, uint64_t parent, const ScriptVector3* position, const ScriptQuaternion* rotation);

   // Sounds (Pikzel.AudioEmitter, see Scene/AudioSystem.h). playAudio starts a new voice of the
   // emitter's clip, overlapping any it is playing; playAudioOneShot one of another clip, from the
   // emitter, its volume and pitch multiplying the emitter's; stopAudio fades its voices out;
   // isAudioPlaying says whether it has a voice playing, or asked for. An entity without an
   // AudioEmitter is reported (once) and refused, as is a one-shot with no clip, or a volume or
   // pitch that is negative or not finite.
   int32_t (*playAudio)(ScriptContext* context, uint64_t entity);
   int32_t (*playAudioOneShot)(ScriptContext* context, uint64_t entity, const ScriptGuid* clip, float volume, float pitch);
   int32_t (*stopAudio)(ScriptContext* context, uint64_t entity);
   int32_t (*isAudioPlaying)(ScriptContext* context, uint64_t entity, int32_t* isPlaying);
   // The game's volume for an audio bus (an AudioBus), and whether it is muted (Pikzel.Audio, see
   // Audio/AudioBus.h). A bus that does not exist is refused, as is a volume that is negative or
   // not finite.
   int32_t (*getAudioBus)(ScriptContext* context, int32_t bus, float* volume, int32_t* isMuted);
   int32_t (*setAudioBusVolume)(ScriptContext* context, int32_t bus, float volume);
   int32_t (*setAudioBusMuted)(ScriptContext* context, int32_t bus, int32_t isMuted);

   // Feet (Pikzel.FootPlacement, see "Gameplay targets" in Scene/FootPlacementSystem.h). Plants
   // leg (an index into the component's legs) at a world position and rotation, by weight (0 to 1;
   // 0 gives the foot back to the animation and the ground). An entity without a FootPlacement is
   // reported (once) and refused, as is a leg out of range, a value that is not finite or a zero
   // rotation.
   int32_t (*setFootPlacementTarget)(ScriptContext* context, uint64_t entity, int32_t leg, const ScriptVector3* position, const ScriptQuaternion* rotation, float weight);

   // The material a MeshInstance draws one of its mesh's submeshes with in place of the mesh's own
   // (Pikzel.MeshInstance, see Scene/Components/MeshInstance.h): null for the mesh's own. An entity
   // without a MeshInstance is reported (once) and refused, as is a submesh that is negative or past
   // any a mesh could have. The mesh may not be loaded, so one past its last is not noticed.
   int32_t (*getMeshMaterial)(ScriptContext* context, uint64_t entity, int32_t submesh, ScriptGuid* material);
   int32_t (*setMeshMaterial)(ScriptContext* context, uint64_t entity, int32_t submesh, const ScriptGuid* material);

   // The UI (Pikzel.Ui and Pikzel.UiCanvas, see UI/UiContext.h), drawn this frame on a canvas:
   // 0 for the screen, the only canvas so far. Text (UTF-8), rectangles, images and buttons are
   // each placed by an anchor (a UiAnchor) and an offset, in the UI's units, or by the layout
   // stack they are in. measureUiText gives the size text would take; getUiScreenSize the canvas's
   // size in units. uiButton returns 1 if the button was clicked. beginUiLayout's direction is a
   // UiLayoutDirection. getUiState gives whether the UI wants the input and whether Cancel was
   // pressed. setUiCursorVisible asks the host to show the cursor, or not. A canvas, anchor,
   // alignment or direction that does not exist, or a value that is not finite, is refused.
   int32_t (*drawUiText)(ScriptContext* context, uint64_t canvas, const char* text, int32_t length, const ScriptUiText* style);
   int32_t (*measureUiText)(ScriptContext* context, uint64_t canvas, const char* text, int32_t length, const ScriptUiText* style, ScriptVector2* size);
   int32_t (*drawUiRect)(ScriptContext* context, uint64_t canvas, int32_t anchor, const ScriptVector2* offset, const ScriptVector2* size, const ScriptColor* color);
   int32_t (*drawUiImage)(ScriptContext* context, uint64_t canvas, const ScriptGuid* texture, int32_t anchor, const ScriptVector2* offset, const ScriptVector2* size, const ScriptColor* tint);
   int32_t (*getUiScreenSize)(ScriptContext* context, uint64_t canvas, ScriptVector2* size);
   int32_t (*uiButton)(ScriptContext* context, uint64_t canvas, const char* label, int32_t length, const ScriptUiButton* style);
   int32_t (*beginUiLayout)(ScriptContext* context, uint64_t canvas, int32_t direction, int32_t anchor, const ScriptVector2* offset, float size, float spacing);
   int32_t (*endUiLayout)(ScriptContext* context, uint64_t canvas);
   int32_t (*pushUiId)(ScriptContext* context, uint64_t canvas, const char* id, int32_t length);
   int32_t (*popUiId)(ScriptContext* context, uint64_t canvas);
   int32_t (*setUiFocusIfNone)(ScriptContext* context, uint64_t canvas, const char* label, int32_t length);
   int32_t (*getUiState)(ScriptContext* context, uint64_t canvas, int32_t* wantsInput, int32_t* isCancelPressed);
   int32_t (*setUiCursorVisible)(ScriptContext* context, int32_t isVisible);
};

// A script instance to create: on entity, of the class named className (a C# type's full name),
// with the values in fields (the Script component's Fields, a JSON object, see
// Scripting/ScriptFields.h) set before its OnCreate. fields may be empty.
struct ScriptCreate {
   uint64_t entity = 0;
   const char* className = nullptr;
   const char* fields = nullptr;
   int32_t classNameLength = 0;
   int32_t fieldsLength = 0;
};

// One frame's work for the managed side, given to UpdateScripts in a single call (see "Batching"
// in docs/Scripting.md). Instances are destroyed, then created, then given fixedStepCount fixed
// steps (OnFixedUpdate, every updated instance in turn for each step), then updated: an instance
// created this frame is also stepped and updated this frame.
struct ScriptUpdate {
   ScriptContext* context = nullptr;
   const uint64_t* destroyed = nullptr;
   const ScriptCreate* created = nullptr;
   const uint64_t* updated = nullptr;
   int32_t destroyedCount = 0;
   int32_t createdCount = 0;
   int32_t updatedCount = 0;
   // The game's clock (Pikzel.Time, see GameplayContext): how far it advanced this frame, scaled,
   // and since play started, in seconds; this frame before scaling; and the scale.
   float deltaTime = 0.0f;
   float elapsedTime = 0.0f;
   float unscaledDeltaTime = 0.0f;
   float timeScale = 1.0f;
   // The fixed steps due this frame, their length in seconds, and how far the clock is into the
   // next one, from 0 to 1 (see "The fixed step" in Scene/World.h).
   float fixedDeltaTime = 0.0f;
   int32_t fixedStepCount = 0;
   float fixedStepFraction = 0.0f;
};

static_assert(offsetof(ScriptUpdate, deltaTime) == 44 && offsetof(ScriptUpdate, fixedStepCount) == 64 && sizeof(ScriptUpdate) == 72, "ScriptUpdate must have no hidden padding");

// One frame's animation and physics events for the managed side, given to DeliverEvents in a
// single call, after the frame's physics steps (see "Animation events" and "Physics events" in
// docs/Scripting.md). The animation events are delivered first, as animation ran before physics.
// Only events whose receiver has a script instance, and whose entities are all still alive, are
// included. text holds the animation events' names, one after another. After the events, the same
// call runs OnLateUpdate on the instances updated this frame (see "Late update" in
// docs/Scripting.md), with deltaTime, the frame's scaled length.
struct ScriptEvents {
   ScriptContext* context = nullptr;
   const ScriptAnimationEvent* animationEvents = nullptr;
   const ScriptPhysicsEvent* physicsEvents = nullptr;
   const char* text = nullptr;
   int32_t animationEventCount = 0;
   int32_t physicsEventCount = 0;
   int32_t textLength = 0;
   float deltaTime = 0.0f;
};

static_assert(offsetof(ScriptEvents, animationEventCount) == 32 && sizeof(ScriptEvents) == 48, "ScriptEvents must have no hidden padding");

// A game script assembly to load (see ManagedApi::loadGameAssembly), and, when it replaces one
// during play, every script instance the engine has asked for: the managed side recreates them
// from the new assembly (see "Hot reload" in docs/Scripting.md). context is null, and
// instanceCount 0, when there are none, as in edit mode.
struct ScriptLoad {
   ScriptContext* context = nullptr;
   const char* path = nullptr;
   const ScriptCreate* instances = nullptr;
   int32_t pathLength = 0;
   int32_t instanceCount = 0;
};

// What loading a game script assembly did (Pikzel.Interop.ScriptLoadResult).
struct ScriptLoadResult {
   // Instances recreated with their fields carried over, and OnAfterReload.
   int32_t restoredCount = 0;
   // Instances made new, with OnCreate: ones that had no state to carry (disabled before, or
   // their class was missing before).
   int32_t createdCount = 0;
   // Instances whose class the new assembly does not have, which have none now.
   int32_t missingCount = 0;
   // Instances whose constructor, OnAfterReload or OnCreate threw, now disabled.
   int32_t failedCount = 0;
   // 1 if the assembly loaded before has been freed (or there was none), 0 if something still
   // refers to it.
   int32_t isPreviousUnloaded = 0;
   // The garbage collections it took to free it.
   int32_t collectionCount = 0;
   // Game assembly contexts still in memory, the new one included: 1 when every earlier one has
   // been freed.
   int32_t liveContextCount = 0;
   int32_t reserved = 0;
};

// Receives the script classes found in a game assembly, one call per class, with a description of
// the class's fields as a JSON array (see ManagedApi::getScriptClasses, and
// ParseScriptClassDescription in Scripting/ScriptFields.h).
using ScriptClassReceiver = void (*)(void* receiver, const char* className, int32_t length, const char* fields, int32_t fieldsLength);

// Receives a piece of UTF-8 text from managed code, valid only for the call.
using ScriptTextReceiver = void (*)(void* receiver, const char* text, int32_t length);

// The managed functions the engine can call (Pikzel.Interop.ManagedApi), filled in by
// Initialize. Each returns a ScriptResult, with any other result through an out pointer.
struct ManagedApi {
   // Releases what Initialize set up. The table must not be used afterwards.
   ScriptResult (*shutdown)();

   // Boundary checks, used by tests, and as small examples of each kind of call.
   ScriptResult (*add)(int32_t a, int32_t b, int32_t* result);
   ScriptResult (*multiplyThroughNative)(int32_t a, int32_t b, int32_t* result);
   ScriptResult (*log)(ScriptLogLevel level, const char* message, int32_t length);
   ScriptResult (*throwException)(const char* message, int32_t length);

   // Loads a game's script assembly (a UTF-8 path) into a collectible AssemblyLoadContext of its
   // own, in place of the one loaded before, recreating the instances listed from the new
   // assembly's classes, and waits for the old context to be freed (see ScriptLoad). If the new
   // assembly cannot be loaded, the old one, and its instances, carry on untouched. Without a
   // context, no script instances may exist.
   ScriptResult (*loadGameAssembly)(const ScriptLoad* load, ScriptLoadResult* result);
   // Calls receive once for each script class in the game assembly: every public, non-abstract
   // subclass of Pikzel.Script with a parameterless constructor. Each comes with its exposed
   // fields, their types and their defaults, which the class's constructor gives them: the
   // managed side makes an instance of each class, with no entity, to read them.
   ScriptResult (*getScriptClasses)(void* receiver, ScriptClassReceiver receive);
   // Runs one frame of scripts (see ScriptUpdate). An exception in a script does not fail the
   // call: the instance is disabled and the rest carry on.
   ScriptResult (*updateScripts)(const ScriptUpdate* update);
   // Calls each event's handler on its receiver's script, in order, the animation events first
   // (see ScriptEvents). As with updateScripts, an exception in a handler disables only that
   // script.
   ScriptResult (*deliverEvents)(const ScriptEvents* events);

   // Script fields, for the editor while the game plays (see "Script fields" in
   // docs/Scripting.md). getScriptFields calls receive once, with the current values of the
   // exposed fields of the entity's script instance, as a JSON object in the Script component's
   // format; not at all if the entity has no instance. setScriptField sets one exposed field of
   // the instance from a value in that format, {"type": ..., "value": ...}, and sets isSet to 1 if
   // the instance has the field, with that type, and the value fits it.
   ScriptResult (*getScriptFields)(ScriptContext* context, uint64_t entity, void* receiver, ScriptTextReceiver receive);
   ScriptResult (*setScriptField)(ScriptContext* context, uint64_t entity, const char* name, int32_t nameLength, const char* value, int32_t valueLength, int32_t* isSet);

   // Calls receive once, with the table of components the generated C# wrappers know, by name,
   // with their fields' names and types, as JSON (see ParseScriptComponentTable in
   // ScriptComponents.h). The script system checks it against its ComponentRegistry.
   ScriptResult (*getComponentTable)(void* receiver, ScriptTextReceiver receive);

   // Sets the directory Pikzel.SaveData keeps the game's saves in (a UTF-8 path; see "Saving data"
   // in docs/Scripting.md). An empty path means none: saving is refused, and loading finds
   // nothing.
   ScriptResult (*setSaveDirectory)(const char* path, int32_t length);
};

// The size of every type shared across the boundary, and the offsets most likely to differ, for
// Initialize to check against its own. Every field is an int32_t, so the struct itself cannot
// be laid out differently.
struct InteropLayout {
   int32_t nativeApiSize = sizeof(NativeApi);
   int32_t managedApiSize = sizeof(ManagedApi);
   int32_t vector2Size = sizeof(ScriptVector2);
   int32_t vector3Size = sizeof(ScriptVector3);
   int32_t quaternionSize = sizeof(ScriptQuaternion);
   int32_t transformSize = sizeof(ScriptTransform);
   int32_t transformRotationOffset = offsetof(ScriptTransform, rotation);
   int32_t transformScaleOffset = offsetof(ScriptTransform, scale);
   int32_t createSize = sizeof(ScriptCreate);
   int32_t updateSize = sizeof(ScriptUpdate);
   int32_t updateDeltaTimeOffset = offsetof(ScriptUpdate, deltaTime);
   int32_t updateFixedStepCountOffset = offsetof(ScriptUpdate, fixedStepCount);
   int32_t hitSize = sizeof(ScriptHit);
   int32_t hitDistanceOffset = offsetof(ScriptHit, distance);
   int32_t blastSize = sizeof(ScriptBlast);
   int32_t characterStateSize = sizeof(ScriptCharacterState);
   int32_t animationEventSize = sizeof(ScriptAnimationEvent);
   int32_t animationEventKindOffset = offsetof(ScriptAnimationEvent, kind);
   int32_t physicsEventSize = sizeof(ScriptPhysicsEvent);
   int32_t physicsEventKindOffset = offsetof(ScriptPhysicsEvent, kind);
   int32_t eventsSize = sizeof(ScriptEvents);
   int32_t eventsAnimationEventCountOffset = offsetof(ScriptEvents, animationEventCount);
   int32_t loadSize = sizeof(ScriptLoad);
   int32_t loadResultSize = sizeof(ScriptLoadResult);
   int32_t guidSize = sizeof(ScriptGuid);
   int32_t colorSize = sizeof(ScriptColor);
   int32_t uiTextSize = sizeof(ScriptUiText);
   int32_t uiButtonSize = sizeof(ScriptUiButton);
};

// The managed entry point fetched through hostfxr (Pikzel.Interop.Bootstrap.Initialize). Every
// other managed function comes back in the ManagedApi table it fills in.
using ManagedInitializeFn = ScriptResult (*)(const InteropLayout* layout, const NativeApi* nativeApi, ManagedApi* managedApi);

}
