using System;
using System.Collections.Generic;
using System.Linq;
using System.Reflection;
using System.Reflection.Metadata;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Runtime.Loader;
using System.Text;

namespace Pikzel.Interop {

// The managed side of running scripts: the game's script assembly and its classes, and the
// script instances, one per entity, in a table keyed by entity handle.
//
// The engine holds no references to instances (no GCHandles): it names entities, and this table
// finds their instances. So everything that keeps a game's code alive is in this class, which is
// what lets the game's AssemblyLoadContext be unloaded by clearing it (see GameLoadContext).
//
// The engine calls UpdateScripts once a frame with that frame's lists of instances to destroy,
// create and update (see ScriptSystem.h), rather than once per instance per event: each call
// across the boundary has a fixed cost, and a frame with a thousand scripts would pay it
// thousands of times (see "Batching" in docs/Scripting.md).
internal static unsafe class ScriptRuntime {
   // What the engine knows a script by: the instance, the class it was made from, and whether
   // it has been disabled by an exception.
   private sealed class Instance {
      public required Script Script;
      public required string ClassName;
      public bool IsDisabled;
   }

   private enum Phase {
      OnCreate,
      OnFixedUpdate,
      OnUpdate,
      OnLateUpdate,
      OnDestroy,
      OnBeforeReload,
      OnAfterReload,
   }

   // How many garbage collections to wait for an old assembly's context to be freed. Unloading
   // takes two at least: one to find the context unreferenced and run its finalisation, which
   // releases the assembly's own handles, and one to collect what they held.
   private const int MaxUnloadCollections = 10;

   private static GameLoadContext? s_gameContext;
   // The contexts of earlier assemblies, until they are freed: one that never is, because
   // something still refers to it, stays here, and is counted in CountLiveContexts.
   // (AssemblyLoadContext.All stops listing a context as soon as it starts unloading.)
   private static readonly List<WeakReference> s_unloadingContexts = new();
   private static Dictionary<string, Type> s_classes = new();
   private static readonly Dictionary<ulong, Instance> s_instances = new();
   // The instances updated this frame, in the engine's order: the ones OnLateUpdate runs on.
   private static readonly List<ulong> s_updated = new();

   // The engine's ScriptContext, while it is inside UpdateScripts, and null otherwise. Every
   // engine API call passes it back to the engine, which is how the engine knows which scene a
   // call is about, and why the API is only usable while scripts run.
   private static void* s_context;

   // The entity of the script being constructed, which the Script constructor takes as its own.
   // A script's Entity is readonly (see Script.Entity), so it has to be known as it is constructed,
   // and Activator.CreateInstance calls the parameterless constructor a script class must have.
   internal static Entity ConstructingEntity { get; private set; }


   // The enabled script instance on the entity with this handle, if there is one. Handles carry
   // the play session, so one from an earlier play finds nothing.
   internal static Script? FindScript(ulong handle) {
      return handle != 0 && s_instances.TryGetValue(handle, out Instance? instance) && !instance.IsDisabled ? instance.Script : null;
   }


   internal static void* RequireContext() {
      if (s_context == null) {
         throw new InvalidOperationException("The engine API can only be used while scripts run: in OnCreate, OnFixedUpdate, OnUpdate, OnLateUpdate, OnDestroy or an event handler, on the main thread.");
      }
      return s_context;
   }


   // Loads the game's script assembly, or a rebuilt one in place of the one running: hot reload
   // (see "Hot reload" in docs/Scripting.md). In order:
   //
   //  1. The new assembly is loaded into a context of its own, and its classes found. If that
   //     fails, nothing else has changed: the old assembly, and every instance, carry on.
   //  2. Each instance has OnBeforeReload, and its fields are saved as text (ScriptFields).
   //  3. Every reference to the old assembly is dropped: the instances, the classes, the context.
   //     Its context is told to unload.
   //  4. The engine's list of instances is recreated from the new classes: fields restored, then
   //     OnAfterReload. An instance that had none to restore (it was disabled by an exception, or
   //     its class was missing before) is new, and gets OnCreate.
   //  5. Garbage collections run until the old context has been freed, a bounded number of times,
   //     with a warning if it was not.
   //
   // The engine calls this between frames, never from inside a batch, so no script code is on the
   // stack: a method of the old assembly still running would keep it loaded, and could find
   // itself running against new instances.
   [UnmanagedCallersOnly]
   internal static ScriptResult LoadGameAssembly(ScriptLoad* load, ScriptLoadResult* result) {
      try {
         *result = default;
         if (load->Context == null && s_instances.Count > 0) {
            throw new InvalidOperationException("The game's scripts cannot be replaced while script instances exist, except by the script system, which recreates them");
         }
         string assemblyPath = Bootstrap.StringFromNative(load->Path, load->PathLength);
         (GameLoadContext context, Dictionary<string, Type> classes) = LoadContext(assemblyPath);

         s_context = load->Context;
         try {
            Dictionary<ulong, string?> states = ReleaseGameScripts(out WeakReference? previous);
            s_gameContext = context;
            s_classes = classes;
            for (int i = 0; i < load->InstanceCount; ++i) {
               Recreate(&load->Instances[i], states, result);
            }
            if (previous != null) {
               WaitForUnload(previous, result);
            } else {
               result->IsPreviousUnloaded = 1;
            }
            result->LiveContextCount = CountLiveContexts();
         } finally {
            s_context = null;
         }
         return ScriptResult.Success;
      } catch (Exception exception) {
         return Bootstrap.ReportException(nameof(LoadGameAssembly), exception);
      }
   }


   // Reports each script class, with a description of its exposed fields and their defaults
   // (ScriptFields.Describe). The engine asks once after each load, so the editor's field lists
   // follow the scripts as they are rebuilt.
   [UnmanagedCallersOnly]
   internal static ScriptResult GetScriptClasses(void* receiver, delegate* unmanaged<void*, byte*, int, byte*, int, void> receive) {
      try {
         foreach ((string className, Type type) in s_classes) {
            byte[] name = Encoding.UTF8.GetBytes(className);
            byte[] fields = Encoding.UTF8.GetBytes(DescribeClass(type));
            fixed (byte* nameText = name)
            fixed (byte* fieldsText = fields) {
               receive(receiver, nameText, name.Length, fieldsText, fields.Length);
            }
         }
         return ScriptResult.Success;
      } catch (Exception exception) {
         return Bootstrap.ReportException(nameof(GetScriptClasses), exception);
      }
   }


   // The current values of the exposed fields of the entity's script instance, for the editor
   // while the game plays. Called between frames, with a context of its own, since entities are
   // written by their Ids, which takes the engine.
   [UnmanagedCallersOnly]
   internal static ScriptResult GetScriptFields(void* context, ulong handle, void* receiver, delegate* unmanaged<void*, byte*, int, void> receive) {
      try {
         s_context = context;
         if (s_instances.TryGetValue(handle, out Instance? instance)) {
            byte[] values = Encoding.UTF8.GetBytes(ScriptFields.CaptureExposed(instance.Script));
            fixed (byte* text = values) {
               receive(receiver, text, values.Length);
            }
         }
         return ScriptResult.Success;
      } catch (Exception exception) {
         return Bootstrap.ReportException(nameof(GetScriptFields), exception);
      } finally {
         s_context = null;
      }
   }


   // Sets one exposed field of the entity's script instance, as the editor does when a field is
   // edited while the game plays. Nothing else is called: the script sees the new value the next
   // time it reads the field.
   [UnmanagedCallersOnly]
   internal static ScriptResult SetScriptField(void* context, ulong handle, byte* name, int nameLength, byte* value, int valueLength, int* isSet) {
      try {
         *isSet = 0;
         s_context = context;
         if (s_instances.TryGetValue(handle, out Instance? instance)) {
            string fieldName = Bootstrap.StringFromNative(name, nameLength);
            string fieldValue = Bootstrap.StringFromNative(value, valueLength);
            *isSet = ScriptFields.SetExposedField(instance.Script, fieldName, fieldValue) ? 1 : 0;
         }
         return ScriptResult.Success;
      } catch (Exception exception) {
         return Bootstrap.ReportException(nameof(SetScriptField), exception);
      } finally {
         s_context = null;
      }
   }


   [UnmanagedCallersOnly]
   internal static ScriptResult UpdateScripts(ScriptUpdate* update) {
      try {
         s_context = update->Context;
         Time.Set(update);

         for (int i = 0; i < update->DestroyedCount; ++i) {
            Destroy(update->Destroyed[i]);
         }
         for (int i = 0; i < update->CreatedCount; ++i) {
            ScriptCreate* create = &update->Created[i];
            Create(create->Entity, Bootstrap.StringFromNative(create->ClassName, create->ClassNameLength), Bootstrap.StringFromNative(create->Fields, create->FieldsLength));
         }
         // Every script takes step n before any takes step n + 1 (see "Fixed steps" in
         // ScriptSystem.h). An instance disabled by an exception in one step skips the rest.
         float fixedDeltaTime = update->FixedDeltaTime;
         for (int step = 0; step < update->FixedStepCount; ++step) {
            for (int i = 0; i < update->UpdatedCount; ++i) {
               if (s_instances.TryGetValue(update->Updated[i], out Instance? instance) && !instance.IsDisabled) {
                  Run(instance, Phase.OnFixedUpdate, fixedDeltaTime);
               }
            }
         }
         float deltaTime = update->DeltaTime;
         s_updated.Clear();
         for (int i = 0; i < update->UpdatedCount; ++i) {
            s_updated.Add(update->Updated[i]);
         }
         for (int i = 0; i < update->UpdatedCount; ++i) {
            if (s_instances.TryGetValue(update->Updated[i], out Instance? instance) && !instance.IsDisabled) {
               Run(instance, Phase.OnUpdate, deltaTime);
            }
         }
         return ScriptResult.Success;
      } catch (Exception exception) {
         return Bootstrap.ReportException(nameof(UpdateScripts), exception);
      } finally {
         s_context = null;
      }
   }


   // Calls each event's handler on its receiver's script, in the order given: the animation
   // events, then the physics events. The engine has already left out events for entities without
   // an instance and events naming destroyed entities (see ScriptSystem::LateUpdate); a disabled
   // instance is skipped here, including one disabled by an earlier handler in the same call.
   // Then OnLateUpdate, on the instances updated this frame in the same order, so that it sees
   // what the handlers did, as well as where animation and physics left everything.
   [UnmanagedCallersOnly]
   internal static ScriptResult DeliverEvents(ScriptEvents* events) {
      try {
         s_context = events->Context;
         for (int i = 0; i < events->AnimationEventCount; ++i) {
            AnimationEventData* animationEvent = &events->AnimationEvents[i];
            if (s_instances.TryGetValue(animationEvent->Receiver, out Instance? instance) && !instance.IsDisabled) {
               string name = Encoding.UTF8.GetString(events->Text + animationEvent->NameOffset, animationEvent->NameLength);
               RunAnimationEvent(instance, new AnimationEvent(animationEvent->Kind, name, animationEvent->Clip, animationEvent->TimeInState));
            }
         }
         for (int i = 0; i < events->PhysicsEventCount; ++i) {
            PhysicsEventData* physicsEvent = &events->PhysicsEvents[i];
            if (s_instances.TryGetValue(physicsEvent->Receiver, out Instance? instance) && !instance.IsDisabled) {
               RunPhysicsEvent(instance, *physicsEvent);
            }
         }
         float deltaTime = events->DeltaTime;
         foreach (ulong handle in s_updated) {
            if (s_instances.TryGetValue(handle, out Instance? instance) && !instance.IsDisabled) {
               Run(instance, Phase.OnLateUpdate, deltaTime);
            }
         }
         return ScriptResult.Success;
      } catch (Exception exception) {
         return Bootstrap.ReportException(nameof(DeliverEvents), exception);
      } finally {
         s_context = null;
      }
   }


   // Forgets every instance, without OnDestroy, and the game assembly, as the host shuts down.
   internal static void Release() {
      s_instances.Clear();
      ReleaseGameAssembly();
   }


   // Makes the instance, sets the fields its Script component overrides, then calls OnCreate, so
   // that OnCreate sees the values chosen in the editor.
   private static void Create(ulong handle, string className, string overrides) {
      if (s_instances.Remove(handle)) {
         // The engine destroys an instance before creating another for the same entity, so this
         // is a mistake in the engine's bookkeeping. The old instance is dropped.
         Log.Error($"A script instance was created for entity '{new Entity(handle).Name}' while it still had one");
      }
      if (Construct(handle, className) is Instance instance) {
         ApplyOverrides(instance, overrides);
         Run(instance, Phase.OnCreate, 0.0f);
      }
   }


   // Values that cannot be read at all (a hand-edited scene) are reported, and the instance runs
   // with its defaults: the component keeps the values, for someone to put right.
   private static void ApplyOverrides(Instance instance, string overrides) {
      if (overrides.Length == 0) {
         return;
      }
      try {
         ScriptFields.ApplyOverrides(instance.Script, overrides);
      } catch (Exception exception) {
         Log.Error($"The field values of script {instance.ClassName} on entity '{SafeName(instance.Script.Entity)}' could not be read, so it starts with its defaults: {exception.Message}");
      }
   }


   // A class's description, or an empty one if describing it fails, which is reported: the class
   // can still be chosen and run, without fields to edit.
   private static string DescribeClass(Type type) {
      try {
         return ScriptFields.Describe(type);
      } catch (Exception exception) {
         Log.Error($"The fields of script {type.FullName} could not be described for the editor: {exception}");
         return "[]";
      }
   }


   // Makes an instance of the class for the entity, and adds it to the table. Returns null, with
   // the reason logged, if the class does not exist or its constructor throws.
   private static Instance? Construct(ulong handle, string className) {
      var entity = new Entity(handle);
      if (!s_classes.TryGetValue(className, out Type? type)) {
         Log.Error($"Entity '{entity.Name}' has script class '{className}', which the game's scripts do not have. It will not run.");
         return null;
      }

      Script script;
      try {
         ConstructingEntity = entity;
         script = (Script)Activator.CreateInstance(type)!;
      } catch (Exception exception) {
         // A constructor that throws reaches here wrapped in a TargetInvocationException.
         Exception cause = exception is TargetInvocationException { InnerException: Exception inner } ? inner : exception;
         Log.Error($"Script {className} on entity '{entity.Name}' threw in its constructor, and has been disabled: {cause}");
         return null;
      } finally {
         ConstructingEntity = Entity.Null;
      }
      var instance = new Instance { Script = script, ClassName = className };
      s_instances.Add(handle, instance);
      return instance;
   }


   // Loads an assembly into a new context, and finds its script classes. If either fails, the
   // context is unloaded again and the exception passed on.
   private static (GameLoadContext, Dictionary<string, Type>) LoadContext(string assemblyPath) {
      var context = new GameLoadContext(assemblyPath);
      try {
         Assembly assembly = context.LoadGameAssembly(assemblyPath);
         var classes = new Dictionary<string, Type>();
         foreach (Type type in GetLoadableTypes(assembly)) {
            if (IsScriptClass(type)) {
               classes.Add(type.FullName!, type);
            }
         }
         return (context, classes);
      } catch {
         context.Unload();
         throw;
      }
   }


   // Steps 2 and 3 of a reload: saves every instance's fields, then drops every reference to the
   // old assembly and has its context unload. Returns the saved fields by entity handle (null for
   // an instance whose fields could not be saved), and a weak reference to the old context, which
   // is null if there was none.
   //
   // Not inlined, and the only place that touches the old instances, so that no reference to them
   // can linger in a local of the caller while it waits for the context to be collected: in
   // unoptimised code, the JIT keeps locals alive to the end of their method.
   [MethodImpl(MethodImplOptions.NoInlining)]
   private static Dictionary<ulong, string?> ReleaseGameScripts(out WeakReference? previous) {
      var states = new Dictionary<ulong, string?>();
      foreach ((ulong handle, Instance instance) in s_instances) {
         // A disabled instance has had its last call, and its state is suspect: it starts again.
         if (instance.IsDisabled) {
            continue;
         }
         Run(instance, Phase.OnBeforeReload, 0.0f);
         try {
            states[handle] = ScriptFields.Capture(instance.Script);
         } catch (Exception exception) {
            Log.Error($"The fields of script {instance.ClassName} on entity '{SafeName(instance.Script.Entity)}' could not be saved for the reload, and will start from their initial values: {exception}");
            states[handle] = null;
         }
      }
      s_instances.Clear();
      s_classes = new Dictionary<string, Type>();

      previous = null;
      if (s_gameContext != null) {
         s_gameContext.Unload();
         // trackResurrection, so the reference reads as alive until the context is really gone,
         // not just finalised.
         previous = new WeakReference(s_gameContext, trackResurrection: true);
         s_unloadingContexts.Add(previous);
         s_gameContext = null;
      }
      return states;
   }


   // Step 4 of a reload, for one instance the engine had asked for. One that is made new, rather
   // than carried over, gets its Script component's field values, as at any creation.
   private static void Recreate(ScriptCreate* create, Dictionary<ulong, string?> states, ScriptLoadResult* result) {
      ulong handle = create->Entity;
      string className = Bootstrap.StringFromNative(create->ClassName, create->ClassNameLength);
      if (!s_classes.ContainsKey(className)) {
         ++result->MissingCount;
         Log.Warn($"Entity '{SafeName(new Entity(handle))}' has script class '{className}', which the rebuilt scripts do not have. It will not run until a class of that name is back.");
         return;
      }
      if (Construct(handle, className) is not Instance instance) {
         ++result->FailedCount;
         return;
      }
      if (states.TryGetValue(handle, out string? state)) {
         if (state != null) {
            try {
               ScriptFields.Restore(instance.Script, state);
            } catch (Exception exception) {
               Log.Error($"The fields of script {className} on entity '{SafeName(instance.Script.Entity)}' could not be restored after the reload: {exception}");
            }
         }
         Run(instance, Phase.OnAfterReload, 0.0f);
         if (instance.IsDisabled) {
            ++result->FailedCount;
         } else {
            ++result->RestoredCount;
         }
      } else {
         ApplyOverrides(instance, Bootstrap.StringFromNative(create->Fields, create->FieldsLength));
         Run(instance, Phase.OnCreate, 0.0f);
         if (instance.IsDisabled) {
            ++result->FailedCount;
         } else {
            ++result->CreatedCount;
         }
      }
   }


   // Step 5 of a reload. A collectible context is freed by the garbage collector once nothing
   // refers into it, so this collects, and waits for finalisers, until the weak reference to the
   // context dies or the limit is reached. If it is still alive then, something holds it, and it
   // and every assembly in it stay in memory, which happens again at each reload.
   [MethodImpl(MethodImplOptions.NoInlining)]
   private static void WaitForUnload(WeakReference previous, ScriptLoadResult* result) {
      ClearLibraryCaches();
      int collections = 0;
      while (previous.IsAlive && collections < MaxUnloadCollections) {
         GC.Collect();
         GC.WaitForPendingFinalizers();
         ++collections;
      }
      result->CollectionCount = collections;
      result->IsPreviousUnloaded = previous.IsAlive ? 0 : 1;
      if (previous.IsAlive) {
         Log.Warn($"The previous build of the game's scripts did not unload after {collections} garbage collections: something still refers to it, so it stays in memory. "
            + "Likely causes are a thread, Task or timer a script started and did not stop (stop them in OnBeforeReload or OnDestroy), a handler a script added to a static event outside its own code (remove it in OnBeforeReload), "
            + "a GCHandle a script allocated, or a debugger attached to the editor. Static fields of the scripts' own classes do not count: they go with the assembly.");
      }
   }


   // Has the libraries outside the game's context forget what they have cached about the game's
   // types, which would otherwise keep the old context alive.
   //
   // Some libraries keep static caches keyed by type. System.Text.Json is one: it keeps the code it
   // generates to read and write each type's members, shared by every JsonSerializerOptions, so a
   // script that saved one of its own types (Pikzel.SaveData) leaves the library holding a
   // reference into the game's assembly. Such a library lives in the default context, which is
   // never unloaded, so the reference never goes.
   //
   // .NET's own hot reload has the same problem, when it edits a type in place, and solves it with
   // [MetadataUpdateHandler]: an assembly names a class whose static ClearCache(Type[]?) drops what
   // it has cached about the types given, or about every type when given null. The base class
   // library declares handlers for its caches (System.Text.Json's, TypeDescriptor's and others).
   // Calling every handler in the default context before waiting for the old context does the same
   // here. Clearing them costs the libraries the time to cache again what they still need, which is
   // nothing next to rebuilding and reloading the scripts.
   private static void ClearLibraryCaches() {
      foreach (Assembly assembly in AssemblyLoadContext.Default.Assemblies) {
         foreach (MetadataUpdateHandlerAttribute handler in assembly.GetCustomAttributes<MetadataUpdateHandlerAttribute>()) {
            MethodInfo? clearCache = handler.HandlerType.GetMethod("ClearCache", BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Static, [typeof(Type[])]);
            try {
               clearCache?.Invoke(null, [null]);
            } catch (Exception exception) {
               Log.Warn($"{handler.HandlerType.FullName}.ClearCache failed, so what it caches about the old scripts may keep them in memory: {exception.InnerException?.Message ?? exception.Message}");
            }
         }
      }
   }


   // Game contexts not yet freed, whether in use or unloading.
   private static int CountLiveContexts() {
      s_unloadingContexts.RemoveAll(context => !context.IsAlive);
      return s_unloadingContexts.Count + (s_gameContext != null ? 1 : 0);
   }


   // OnDestroy runs only for an instance that is still enabled: one that threw has had its last
   // call. Its entity may be gone already (destroyed during the last frame), in which case
   // Entity.IsValid is false and the engine API ignores calls about it.
   private static void Destroy(ulong handle) {
      if (s_instances.Remove(handle, out Instance? instance) && !instance.IsDisabled) {
         Run(instance, Phase.OnDestroy, 0.0f);
      }
   }


   // Calls one of the script's methods. An exception it throws is the script's problem, not the
   // engine's: it is logged, with the entity and class, and that instance disabled, while every
   // other script carries on.
   private static void Run(Instance instance, Phase phase, float deltaTime) {
      try {
         switch (phase) {
            case Phase.OnCreate:
               instance.Script.OnCreate();
               break;
            case Phase.OnFixedUpdate:
               instance.Script.OnFixedUpdate(deltaTime);
               break;
            case Phase.OnUpdate:
               instance.Script.OnUpdate(deltaTime);
               break;
            case Phase.OnLateUpdate:
               instance.Script.OnLateUpdate(deltaTime);
               break;
            case Phase.OnDestroy:
               instance.Script.OnDestroy();
               break;
            case Phase.OnBeforeReload:
               instance.Script.OnBeforeReload();
               break;
            case Phase.OnAfterReload:
               instance.Script.OnAfterReload();
               break;
         }
      } catch (Exception exception) {
         instance.IsDisabled = true;
         Log.Error($"Script {instance.ClassName} on entity '{SafeName(instance.Script.Entity)}' threw in {phase}, and has been disabled: {exception}");
      }
   }


   // Calls OnAnimationEvent. An exception it throws disables the instance, as in Run.
   private static void RunAnimationEvent(Instance instance, AnimationEvent animationEvent) {
      try {
         instance.Script.OnAnimationEvent(animationEvent);
      } catch (Exception exception) {
         instance.IsDisabled = true;
         Log.Error($"Script {instance.ClassName} on entity '{SafeName(instance.Script.Entity)}' threw in OnAnimationEvent, and has been disabled: {exception}");
      }
   }


   // Calls one physics event's handler. An exception it throws disables the instance, as in Run.
   private static void RunPhysicsEvent(Instance instance, in PhysicsEventData physicsEvent) {
      var other = new Entity(physicsEvent.Other);
      try {
         switch (physicsEvent.Kind) {
            case PhysicsEventKind.SensorEnter:
               instance.Script.OnSensorEnter(other);
               break;
            case PhysicsEventKind.SensorExit:
               instance.Script.OnSensorExit(other);
               break;
            case PhysicsEventKind.ContactBegin:
               instance.Script.OnContactBegin(other);
               break;
            case PhysicsEventKind.ContactEnd:
               instance.Script.OnContactEnd(other);
               break;
            case PhysicsEventKind.ContactHit:
               instance.Script.OnContactHit(new ContactHit(other, physicsEvent.Point, physicsEvent.Normal, physicsEvent.ApproachSpeed));
               break;
            case PhysicsEventKind.JointBreak: {
               // For the joint's own entity, other is what it was tied to; for that entity, other
               // is the joint's.
               var joint = new Entity(physicsEvent.Joint);
               Entity connected = joint == instance.Script.Entity ? other : instance.Script.Entity;
               instance.Script.OnJointBreak(new JointBreak(joint, connected, physicsEvent.JointType));
               break;
            }
         }
      } catch (Exception exception) {
         instance.IsDisabled = true;
         Log.Error($"Script {instance.ClassName} on entity '{SafeName(instance.Script.Entity)}' threw in On{physicsEvent.Kind}, and has been disabled: {exception}");
      }
   }


   private static string SafeName(Entity entity) {
      try {
         return entity.Name;
      } catch {
         return "?";
      }
   }


   // A script class is what a Script component can name: public, concrete, derived from Script,
   // and constructible without arguments.
   private static bool IsScriptClass(Type type) {
      return type.IsClass && !type.IsAbstract && type.IsVisible && type.IsSubclassOf(typeof(Script)) && type.GetConstructor(Type.EmptyTypes) != null && type.FullName != null;
   }


   // An assembly's types. If some cannot be loaded (a dependency is missing), the rest are still
   // usable, and the reasons are logged.
   private static IEnumerable<Type> GetLoadableTypes(Assembly assembly) {
      try {
         return assembly.GetTypes();
      } catch (ReflectionTypeLoadException exception) {
         foreach (Exception? loaderException in exception.LoaderExceptions.Distinct()) {
            if (loaderException != null) {
               Log.Error($"A type in {assembly.GetName().Name} could not be loaded: {loaderException.Message}");
            }
         }
         return exception.Types.OfType<Type>();
      }
   }


   // Drops every reference to the game's classes and asks for its context to be unloaded, as the
   // host shuts down. The context is freed by a later garbage collection; nothing waits for it.
   private static void ReleaseGameAssembly() {
      s_classes = new Dictionary<string, Type>();
      s_gameContext?.Unload();
      s_gameContext = null;
   }
}

}
