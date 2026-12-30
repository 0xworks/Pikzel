using System.Numerics;
using System.Runtime.InteropServices;

// The managed half of the native/managed boundary. Each type here has an exact twin in
// src/Pikzel/Scripting/ScriptInterop.h, and the two must describe the same memory: same fields, in
// the same order, of the same sizes. Bootstrap.Initialize checks the native layout against this
// one and refuses to start if they differ.
//
// Every field is a blittable type (integers, floats, enums with an int underlying type, pointers,
// and structs of those), so the runtime passes them as they are, with no marshalling.
namespace Pikzel.Interop {

// What a managed entry point reports back to the engine. Matches Pikzel::ScriptResult.
internal enum ScriptResult : int {
   Success = 0,
   Exception = 1,
   LayoutMismatch = 2,
}

// Matches Pikzel::ScriptSpace.
internal enum ScriptSpace : int {
   Local = 0,
   World = 1,
}

// An entity's transform. Matches Pikzel::ScriptTransform, whose Vector3 and Quaternion are
// System.Numerics' own layouts: packed floats, X, Y, Z (and W).
[StructLayout(LayoutKind.Sequential)]
internal struct TransformData {
   public Vector3 Translation;
   public Quaternion Rotation;
   public Vector3 Scale;

   public static readonly TransformData Identity = new() { Translation = Vector3.Zero, Rotation = Quaternion.Identity, Scale = Vector3.One };
}

// Matches Pikzel::ScriptHit. Pikzel.PhysicsHit is the public form.
[StructLayout(LayoutKind.Sequential)]
internal struct HitData {
   public ulong Entity;
   public Vector3 Point;
   public Vector3 Normal;
   public float Distance;
   public int Bone;
}

// Matches Pikzel::ScriptBlast.
[StructLayout(LayoutKind.Sequential)]
internal struct BlastData {
   public Vector3 Center;
   public float Radius;
   public float Speed;
   public float Spin;
   public float Lift;
   public uint LayerMask;
   public int IsSwitchingOn;
}

// Matches Pikzel::ScriptCharacterState.
[StructLayout(LayoutKind.Sequential)]
internal struct CharacterStateData {
   public Vector3 GroundVelocity;
   public Vector3 GroundNormal;
   public float VerticalSpeed;
   public int IsGrounded;
   public int HasGround;
   public int Movement;
}

// One animation event for one script. Matches Pikzel::ScriptAnimationEvent: the name is
// NameLength bytes of UTF-8 at NameOffset in ScriptEvents.Text.
[StructLayout(LayoutKind.Sequential)]
internal struct AnimationEventData {
   public ulong Receiver;
   public AssetId Clip;
   public int NameOffset;
   public int NameLength;
   public AnimationEventKind Kind;
   public float TimeInState;
}

// Matches Pikzel::ScriptPhysicsEventKind.
internal enum PhysicsEventKind : int {
   SensorEnter = 0,
   SensorExit = 1,
   ContactBegin = 2,
   ContactEnd = 3,
   ContactHit = 4,
   JointBreak = 5,
}

// One handler to call on one script. Matches Pikzel::ScriptPhysicsEvent, which says what each
// field holds for each kind.
[StructLayout(LayoutKind.Sequential)]
internal struct PhysicsEventData {
   public ulong Receiver;
   public ulong Other;
   public ulong Joint;
   public Vector3 Point;
   public Vector3 Normal;
   public float ApproachSpeed;
   public PhysicsEventKind Kind;
   public JointType JointType;
   public int Reserved;
}

// Matches Pikzel::ScriptEvents.
[StructLayout(LayoutKind.Sequential)]
internal unsafe struct ScriptEvents {
   public void* Context;
   public AnimationEventData* AnimationEvents;
   public PhysicsEventData* PhysicsEvents;
   public byte* Text;
   public int AnimationEventCount;
   public int PhysicsEventCount;
   public int TextLength;
   public float DeltaTime;
}

// Matches Pikzel::ScriptCreate.
[StructLayout(LayoutKind.Sequential)]
internal unsafe struct ScriptCreate {
   public ulong Entity;
   public byte* ClassName;
   public byte* Fields;
   public int ClassNameLength;
   public int FieldsLength;
}

// Matches Pikzel::ScriptUpdate. Context is the engine's ScriptContext, which managed code only
// hands back to it.
[StructLayout(LayoutKind.Sequential)]
internal unsafe struct ScriptUpdate {
   public void* Context;
   public ulong* Destroyed;
   public ScriptCreate* Created;
   public ulong* Updated;
   public int DestroyedCount;
   public int CreatedCount;
   public int UpdatedCount;
   public float DeltaTime;
   public float ElapsedTime;
   public float UnscaledDeltaTime;
   public float TimeScale;
   public float FixedDeltaTime;
   public int FixedStepCount;
   public float FixedStepFraction;
}

// Matches Pikzel::ScriptLoad. Instances lists every script instance the engine has asked for,
// for a reload during play; Context is null, and InstanceCount 0, when there are none.
[StructLayout(LayoutKind.Sequential)]
internal unsafe struct ScriptLoad {
   public void* Context;
   public byte* Path;
   public ScriptCreate* Instances;
   public int PathLength;
   public int InstanceCount;
}

// Matches Pikzel::ScriptLoadResult.
[StructLayout(LayoutKind.Sequential)]
internal struct ScriptLoadResult {
   public int RestoredCount;
   public int CreatedCount;
   public int MissingCount;
   public int FailedCount;
   public int IsPreviousUnloaded;
   public int CollectionCount;
   public int LiveContextCount;
   public int Reserved;
}

// The engine functions managed code can call. Matches Pikzel::NativeApi.
//
// delegate* unmanaged<...> is a C# function pointer to native code. The compiler checks every
// call against its signature, and the call is a plain indirect call: no delegate object, no
// marshalling stub, no lookup by name.
//
// Entities are script handles (see Pikzel.Entity). Functions returning int return 1 for success
// (or true) and 0 for failure (or false).
[StructLayout(LayoutKind.Sequential)]
internal unsafe struct NativeApi {
   public delegate* unmanaged<LogLevel, byte*, int, void> Log;
   public delegate* unmanaged<int, int, int> Multiply;

   public delegate* unmanaged<void*, ulong, int> IsEntityValid;
   public delegate* unmanaged<void*, ulong, byte**, int*, int> GetEntityName;
   public delegate* unmanaged<void*, byte*, int, ulong> FindEntityByName;
   public delegate* unmanaged<void*, ulong, int> DestroyEntity;
   public delegate* unmanaged<void*, ulong, ulong*, int> GetEntityId;
   public delegate* unmanaged<void*, ulong, ulong> FindEntityById;

   public delegate* unmanaged<void*, ulong, ScriptSpace, TransformData*, int> GetTransform;
   public delegate* unmanaged<void*, ulong, ScriptSpace, TransformData*, int> SetTransform;

   public delegate* unmanaged<void*, byte*, int, int> IsActionDown;
   public delegate* unmanaged<void*, byte*, int, int> IsActionPressed;
   public delegate* unmanaged<void*, byte*, int, int> IsActionReleased;
   public delegate* unmanaged<void*, byte*, int, float> GetActionAxis;
   public delegate* unmanaged<void*, byte*, int, Vector2*, void> GetActionAxis2D;

   public delegate* unmanaged<void*, ulong> GetActiveCamera;
   public delegate* unmanaged<void*, ulong, int> PushCamera;
   public delegate* unmanaged<void*, ulong, int> RemoveCamera;

   public delegate* unmanaged<void*, ulong, BodyType*, int> GetBodyType;
   public delegate* unmanaged<void*, ulong, float*, int> GetMass;
   public delegate* unmanaged<void*, ulong, Vector3*, int> GetLinearVelocity;
   public delegate* unmanaged<void*, ulong, Vector3*, int> SetLinearVelocity;
   public delegate* unmanaged<void*, ulong, Vector3*, int> GetAngularVelocity;
   public delegate* unmanaged<void*, ulong, Vector3*, int> SetAngularVelocity;
   public delegate* unmanaged<void*, ulong, Vector3*, Vector3*, int> ApplyForce;
   public delegate* unmanaged<void*, ulong, Vector3*, int> ApplyTorque;
   public delegate* unmanaged<void*, ulong, Vector3*, Vector3*, int> ApplyImpulse;
   public delegate* unmanaged<void*, ulong, Vector3*, int> ApplyAngularImpulse;
   public delegate* unmanaged<void*, ulong, Vector3*, int> Teleport;

   public delegate* unmanaged<void*, Vector3*, Vector3*, float, ulong, uint, HitData*, int> CastRay;
   public delegate* unmanaged<void*, Vector3*, float, Vector3*, float, ulong, uint, HitData*, int> CastSphere;
   public delegate* unmanaged<void*, Vector3*, Vector3*, float, Vector3*, float, ulong, uint, HitData*, int> CastCapsule;
   public delegate* unmanaged<void*, Vector3*, float, uint, ulong*, int, int> OverlapSphere;
   public delegate* unmanaged<void*, ulong, ulong*, int, int> GetSensorOverlaps;
   public delegate* unmanaged<void*, byte*, int, int> FindCollisionLayer;

   public delegate* unmanaged<void*, ulong, CharacterStateData*, int> GetCharacterState;
   public delegate* unmanaged<void*, ulong, float, int> SetCharacterVerticalSpeed;
   public delegate* unmanaged<void*, ulong, float, int> JumpCharacter;
   public delegate* unmanaged<void*, ulong, int, int> SetCharacterSuspended;
   public delegate* unmanaged<void*, ulong, int> IsCharacterSuspended;

   public delegate* unmanaged<void*, ulong, int*, int> GetRagdollBoneCount;
   public delegate* unmanaged<void*, ulong, byte*, int, int> FindRagdollBone;
   public delegate* unmanaged<void*, ulong, int, byte**, int*, int> GetRagdollBoneName;
   public delegate* unmanaged<void*, ulong, int, Vector3*, Quaternion*, int> GetRagdollBonePose;
   public delegate* unmanaged<void*, ulong, int, Vector3*, Vector3*, int> ApplyRagdollImpulse;
   public delegate* unmanaged<void*, ulong, int, Vector3*, int> ApplyRagdollAngularImpulse;
   public delegate* unmanaged<void*, ulong, int*, int> GetRagdollFacing;
   public delegate* unmanaged<void*, ulong, JointTransform*, int, float, int> StartRagdollMoving;
   public delegate* unmanaged<void*, BlastData*, int> ApplyBlast;

   public delegate* unmanaged<void*, ulong, int, int> HasComponent;
   public delegate* unmanaged<void*, ulong, int, int> AddComponent;
   public delegate* unmanaged<void*, ulong, int, int> RemoveComponent;

   public delegate* unmanaged<void*, ulong, int, int, int*, int> GetBoolField;
   public delegate* unmanaged<void*, ulong, int, int, int, int> SetBoolField;
   public delegate* unmanaged<void*, ulong, int, int, float*, int> GetFloatField;
   public delegate* unmanaged<void*, ulong, int, int, float, int> SetFloatField;
   public delegate* unmanaged<void*, ulong, int, int, uint*, int> GetUint32Field;
   public delegate* unmanaged<void*, ulong, int, int, uint, int> SetUint32Field;
   public delegate* unmanaged<void*, ulong, int, int, Vector3*, int> GetVector3Field;
   public delegate* unmanaged<void*, ulong, int, int, Vector3*, int> SetVector3Field;
   public delegate* unmanaged<void*, ulong, int, int, Quaternion*, int> GetQuaternionField;
   public delegate* unmanaged<void*, ulong, int, int, Quaternion*, int> SetQuaternionField;
   public delegate* unmanaged<void*, ulong, int, int, long*, int> GetEnumField;
   public delegate* unmanaged<void*, ulong, int, int, long, int> SetEnumField;
   public delegate* unmanaged<void*, ulong, int, int, AssetId*, int> GetAssetField;
   public delegate* unmanaged<void*, ulong, int, int, AssetId*, int> SetAssetField;
   public delegate* unmanaged<void*, ulong, int, int, ulong*, int> GetEntityField;
   public delegate* unmanaged<void*, ulong, int, int, ulong, int> SetEntityField;

   public delegate* unmanaged<void*, ulong, byte*, int, float*, int> GetAnimatorFloat;
   public delegate* unmanaged<void*, ulong, byte*, int, float, int> SetAnimatorFloat;
   public delegate* unmanaged<void*, ulong, byte*, int, Vector3*, int> GetAnimatorVector3;
   public delegate* unmanaged<void*, ulong, byte*, int, Vector3*, int> SetAnimatorVector3;
   public delegate* unmanaged<void*, ulong, byte*, int, Quaternion*, int> GetAnimatorQuaternion;
   public delegate* unmanaged<void*, ulong, byte*, int, Quaternion*, int> SetAnimatorQuaternion;
   public delegate* unmanaged<void*, ulong, byte*, int, float*, int> GetAnimatorCurve;
   public delegate* unmanaged<void*, ulong, byte*, int, int> FireAnimatorTrigger;
   public delegate* unmanaged<void*, ulong, byte*, int, ulong, int> SetAnimatorTarget;
   public delegate* unmanaged<void*, ulong, byte*, int, Vector3*, Quaternion*, int> SetAnimatorWarpTarget;
   public delegate* unmanaged<void*, ulong, byte*, int, Vector3*, Quaternion*, int> SetAnimatorTargetTransform;

   public delegate* unmanaged<void*, Vector3*, Vector3*, Color*, int> DrawLine;

   public delegate* unmanaged<void*, float, int> SetTimeScale;

   public delegate* unmanaged<void*, int> RequestQuit;
   public delegate* unmanaged<void*, int*, int> GetFullscreen;
   public delegate* unmanaged<void*, int, int> SetFullscreen;
   public delegate* unmanaged<void*, int*, int> GetRenderQuality;
   public delegate* unmanaged<void*, int, int> SetRenderQuality;
   public delegate* unmanaged<void*, AssetId*, int> RequestSceneLoad;

   public delegate* unmanaged<void*, ulong, int*, int> GetSkeletonJointCount;
   public delegate* unmanaged<void*, ulong, byte*, int, int> FindSkeletonJoint;
   public delegate* unmanaged<void*, ulong, int, byte**, int*, int> GetSkeletonJointName;
   public delegate* unmanaged<void*, ulong, int, int, JointTransform*, int> GetSkeletonJointTransforms;
   public delegate* unmanaged<void*, ulong, int*, JointTransform*, int, int> SetSkeletonJointTransforms;
   public delegate* unmanaged<void*, ulong, int*, int, int> ClearSkeletonJointOverrides;

   public delegate* unmanaged<void*, ulong, ulong> GetParent;
   public delegate* unmanaged<void*, ulong, ulong, int, int> SetParent;
   public delegate* unmanaged<void*, ulong, ulong*, int, int> GetChildren;

   public delegate* unmanaged<void*, AssetId*, ulong, Vector3*, Quaternion*, ulong> InstantiatePrefab;

   public delegate* unmanaged<void*, ulong, int> PlayAudio;
   public delegate* unmanaged<void*, ulong, AssetId*, float, float, int> PlayAudioOneShot;
   public delegate* unmanaged<void*, ulong, int> StopAudio;
   public delegate* unmanaged<void*, ulong, int*, int> IsAudioPlaying;
   public delegate* unmanaged<void*, int, float*, int*, int> GetAudioBus;
   public delegate* unmanaged<void*, int, float, int> SetAudioBusVolume;
   public delegate* unmanaged<void*, int, int, int> SetAudioBusMuted;

   public delegate* unmanaged<void*, ulong, int, Vector3*, Quaternion*, float, int> SetFootPlacementTarget;

   public delegate* unmanaged<void*, ulong, int, AssetId*, int> GetMeshMaterial;
   public delegate* unmanaged<void*, ulong, int, AssetId*, int> SetMeshMaterial;

   public delegate* unmanaged<void*, ulong, byte*, int, UiTextData*, int> DrawUiText;
   public delegate* unmanaged<void*, ulong, byte*, int, UiTextData*, Vector2*, int> MeasureUiText;
   public delegate* unmanaged<void*, ulong, int, Vector2*, Vector2*, Color*, int> DrawUiRect;
   public delegate* unmanaged<void*, ulong, AssetId*, int, Vector2*, Vector2*, Color*, int> DrawUiImage;
   public delegate* unmanaged<void*, ulong, Vector2*, int> GetUiScreenSize;
   public delegate* unmanaged<void*, ulong, byte*, int, UiButtonData*, int> UiButton;
   public delegate* unmanaged<void*, ulong, int, int, Vector2*, float, float, int> BeginUiLayout;
   public delegate* unmanaged<void*, ulong, int> EndUiLayout;
   public delegate* unmanaged<void*, ulong, byte*, int, int> PushUiId;
   public delegate* unmanaged<void*, ulong, int> PopUiId;
   public delegate* unmanaged<void*, ulong, byte*, int, int> SetUiFocusIfNone;
   public delegate* unmanaged<void*, ulong, int*, int*, int> GetUiState;
   public delegate* unmanaged<void*, int, int> SetUiCursorVisible;
}

// How text is drawn by the UI. Matches Pikzel::ScriptUiText.
[StructLayout(LayoutKind.Sequential)]
internal struct UiTextData {
   public AssetId Font;
   public Color Color;
   public Color OutlineColor;
   public Vector2 Offset;
   public float Size;
   public float MaxWidth;
   public float OutlineWidth;
   public int Anchor;
   public int Align;
   public int Reserved;
}

// How a button is drawn and placed by the UI. Matches Pikzel::ScriptUiButton.
[StructLayout(LayoutKind.Sequential)]
internal struct UiButtonData {
   public UiTextData Text;
   public Color Background;
   public Color HoveredBackground;
   public Color PressedBackground;
   public Color FocusColor;
   public Vector2 Padding;
   public Vector2 MinSize;
   public float FocusWidth;
   public int IsDefaultFocus;
}

// The managed functions the engine can call, filled in by Bootstrap.Initialize. Matches
// Pikzel::ManagedApi.
[StructLayout(LayoutKind.Sequential)]
internal unsafe struct ManagedApi {
   public delegate* unmanaged<ScriptResult> Shutdown;

   public delegate* unmanaged<int, int, int*, ScriptResult> Add;
   public delegate* unmanaged<int, int, int*, ScriptResult> MultiplyThroughNative;
   public delegate* unmanaged<LogLevel, byte*, int, ScriptResult> Log;
   public delegate* unmanaged<byte*, int, ScriptResult> ThrowException;

   public delegate* unmanaged<ScriptLoad*, ScriptLoadResult*, ScriptResult> LoadGameAssembly;
   public delegate* unmanaged<void*, delegate* unmanaged<void*, byte*, int, byte*, int, void>, ScriptResult> GetScriptClasses;
   public delegate* unmanaged<ScriptUpdate*, ScriptResult> UpdateScripts;
   public delegate* unmanaged<ScriptEvents*, ScriptResult> DeliverEvents;

   public delegate* unmanaged<void*, ulong, void*, delegate* unmanaged<void*, byte*, int, void>, ScriptResult> GetScriptFields;
   public delegate* unmanaged<void*, ulong, byte*, int, byte*, int, int*, ScriptResult> SetScriptField;

   public delegate* unmanaged<void*, delegate* unmanaged<void*, byte*, int, void>, ScriptResult> GetComponentTable;

   public delegate* unmanaged<byte*, int, ScriptResult> SetSaveDirectory;
}

// The size of each shared type, and the offsets most likely to differ. Matches
// Pikzel::InteropLayout. Initialize compares the engine's with Expected.
[StructLayout(LayoutKind.Sequential)]
internal unsafe struct InteropLayout : System.IEquatable<InteropLayout> {
   public int NativeApiSize;
   public int ManagedApiSize;
   public int Vector2Size;
   public int Vector3Size;
   public int QuaternionSize;
   public int TransformSize;
   public int TransformRotationOffset;
   public int TransformScaleOffset;
   public int CreateSize;
   public int UpdateSize;
   public int UpdateDeltaTimeOffset;
   public int UpdateFixedStepCountOffset;
   public int HitSize;
   public int HitDistanceOffset;
   public int BlastSize;
   public int CharacterStateSize;
   public int AnimationEventSize;
   public int AnimationEventKindOffset;
   public int PhysicsEventSize;
   public int PhysicsEventKindOffset;
   public int EventsSize;
   public int EventsAnimationEventCountOffset;
   public int LoadSize;
   public int LoadResultSize;
   public int GuidSize;
   public int ColorSize;
   public int UiTextSize;
   public int UiButtonSize;

   public static InteropLayout Expected {
      get {
         TransformData transform = default;
         ScriptUpdate update = default;
         HitData hit = default;
         AnimationEventData animationEvent = default;
         PhysicsEventData physicsEvent = default;
         ScriptEvents events = default;
         return new InteropLayout {
            NativeApiSize = sizeof(NativeApi),
            ManagedApiSize = sizeof(ManagedApi),
            Vector2Size = sizeof(Vector2),
            Vector3Size = sizeof(Vector3),
            QuaternionSize = sizeof(Quaternion),
            TransformSize = sizeof(TransformData),
            TransformRotationOffset = (int)((byte*)&transform.Rotation - (byte*)&transform),
            TransformScaleOffset = (int)((byte*)&transform.Scale - (byte*)&transform),
            CreateSize = sizeof(ScriptCreate),
            UpdateSize = sizeof(ScriptUpdate),
            UpdateDeltaTimeOffset = (int)((byte*)&update.DeltaTime - (byte*)&update),
            UpdateFixedStepCountOffset = (int)((byte*)&update.FixedStepCount - (byte*)&update),
            HitSize = sizeof(HitData),
            HitDistanceOffset = (int)((byte*)&hit.Distance - (byte*)&hit),
            BlastSize = sizeof(BlastData),
            CharacterStateSize = sizeof(CharacterStateData),
            AnimationEventSize = sizeof(AnimationEventData),
            AnimationEventKindOffset = (int)((byte*)&animationEvent.Kind - (byte*)&animationEvent),
            PhysicsEventSize = sizeof(PhysicsEventData),
            PhysicsEventKindOffset = (int)((byte*)&physicsEvent.Kind - (byte*)&physicsEvent),
            EventsSize = sizeof(ScriptEvents),
            EventsAnimationEventCountOffset = (int)((byte*)&events.AnimationEventCount - (byte*)&events),
            LoadSize = sizeof(ScriptLoad),
            LoadResultSize = sizeof(ScriptLoadResult),
            GuidSize = sizeof(AssetId),
            ColorSize = sizeof(Color),
            UiTextSize = sizeof(UiTextData),
            UiButtonSize = sizeof(UiButtonData),
         };
      }
   }

   // System.Numerics' math types are what the engine's ScriptVector2, ScriptVector3 and
   // ScriptQuaternion copy: packed floats in X, Y, Z, W order. Their sizes are checked against the
   // engine's; this checks the order of their fields, which sizes cannot show.
   public static bool AreMathTypesPacked() {
      Vector3 vector = default;
      Quaternion quaternion = default;
      byte* v = (byte*)&vector;
      byte* q = (byte*)&quaternion;
      return (byte*)&vector.X - v == 0 && (byte*)&vector.Y - v == 4 && (byte*)&vector.Z - v == 8
         && (byte*)&quaternion.X - q == 0 && (byte*)&quaternion.Y - q == 4 && (byte*)&quaternion.Z - q == 8 && (byte*)&quaternion.W - q == 12;
   }

   public bool Equals(InteropLayout other) {
      return NativeApiSize == other.NativeApiSize && ManagedApiSize == other.ManagedApiSize && Vector2Size == other.Vector2Size
         && Vector3Size == other.Vector3Size && QuaternionSize == other.QuaternionSize && TransformSize == other.TransformSize
         && TransformRotationOffset == other.TransformRotationOffset && TransformScaleOffset == other.TransformScaleOffset
         && CreateSize == other.CreateSize && UpdateSize == other.UpdateSize && UpdateDeltaTimeOffset == other.UpdateDeltaTimeOffset && UpdateFixedStepCountOffset == other.UpdateFixedStepCountOffset
         && HitSize == other.HitSize && HitDistanceOffset == other.HitDistanceOffset && BlastSize == other.BlastSize && CharacterStateSize == other.CharacterStateSize
         && AnimationEventSize == other.AnimationEventSize && AnimationEventKindOffset == other.AnimationEventKindOffset
         && PhysicsEventSize == other.PhysicsEventSize && PhysicsEventKindOffset == other.PhysicsEventKindOffset && EventsSize == other.EventsSize && EventsAnimationEventCountOffset == other.EventsAnimationEventCountOffset
         && LoadSize == other.LoadSize && LoadResultSize == other.LoadResultSize && GuidSize == other.GuidSize && ColorSize == other.ColorSize && UiTextSize == other.UiTextSize && UiButtonSize == other.UiButtonSize;
   }

   public override bool Equals(object? other) => other is InteropLayout layout && Equals(layout);

   public override int GetHashCode() => System.HashCode.Combine(NativeApiSize, ManagedApiSize, TransformSize, CreateSize, UpdateSize);
}

}
