using System;
using System.Collections.Generic;
using System.Linq;
using System.Reflection;
using System.Runtime.InteropServices;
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
      OnUpdate,
      OnDestroy,
   }

   private static GameLoadContext? s_gameContext;
   private static readonly Dictionary<string, Type> s_classes = new();
   private static readonly Dictionary<ulong, Instance> s_instances = new();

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
         throw new InvalidOperationException("The engine API can only be used while scripts run: in OnCreate, OnUpdate or OnDestroy, on the main thread.");
      }
      return s_context;
   }


   [UnmanagedCallersOnly]
   internal static ScriptResult LoadGameAssembly(byte* path, int length) {
      try {
         if (s_instances.Count > 0) {
            throw new InvalidOperationException("The game's scripts cannot be loaded while script instances exist");
         }
         ReleaseGameAssembly();

         string assemblyPath = Bootstrap.StringFromNative(path, length);
         var context = new GameLoadContext(assemblyPath);
         try {
            Assembly assembly = context.LoadGameAssembly(assemblyPath);
            foreach (Type type in GetLoadableTypes(assembly)) {
               if (IsScriptClass(type)) {
                  s_classes.Add(type.FullName!, type);
               }
            }
         } catch {
            s_classes.Clear();
            context.Unload();
            throw;
         }
         s_gameContext = context;
         return ScriptResult.Success;
      } catch (Exception exception) {
         return Bootstrap.ReportException(nameof(LoadGameAssembly), exception);
      }
   }


   [UnmanagedCallersOnly]
   internal static ScriptResult GetScriptClasses(void* receiver, delegate* unmanaged<void*, byte*, int, void> receive) {
      try {
         foreach (string className in s_classes.Keys) {
            byte[] utf8 = Encoding.UTF8.GetBytes(className);
            fixed (byte* text = utf8) {
               receive(receiver, text, utf8.Length);
            }
         }
         return ScriptResult.Success;
      } catch (Exception exception) {
         return Bootstrap.ReportException(nameof(GetScriptClasses), exception);
      }
   }


   [UnmanagedCallersOnly]
   internal static ScriptResult UpdateScripts(ScriptUpdate* update) {
      try {
         s_context = update->Context;
         Time.DeltaTime = update->DeltaTime;
         Time.ElapsedTime = update->ElapsedTime;

         for (int i = 0; i < update->DestroyedCount; ++i) {
            Destroy(update->Destroyed[i]);
         }
         for (int i = 0; i < update->CreatedCount; ++i) {
            ScriptCreate* create = &update->Created[i];
            Create(create->Entity, Bootstrap.StringFromNative(create->ClassName, create->ClassNameLength));
         }
         float deltaTime = update->DeltaTime;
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


   // Calls each event's handler on its receiver's script, in the order given. The engine has
   // already left out events for entities without an instance and events naming destroyed
   // entities (see ScriptSystem::LateUpdate); a disabled instance is skipped here.
   [UnmanagedCallersOnly]
   internal static ScriptResult DeliverPhysicsEvents(ScriptEvents* events) {
      try {
         s_context = events->Context;
         for (int i = 0; i < events->EventCount; ++i) {
            PhysicsEventData* physicsEvent = &events->Events[i];
            if (s_instances.TryGetValue(physicsEvent->Receiver, out Instance? instance) && !instance.IsDisabled) {
               RunEvent(instance, *physicsEvent);
            }
         }
         return ScriptResult.Success;
      } catch (Exception exception) {
         return Bootstrap.ReportException(nameof(DeliverPhysicsEvents), exception);
      } finally {
         s_context = null;
      }
   }


   // Forgets every instance, without OnDestroy, and the game assembly, as the host shuts down.
   internal static void Release() {
      s_instances.Clear();
      ReleaseGameAssembly();
   }


   private static void Create(ulong handle, string className) {
      var entity = new Entity(handle);
      if (s_instances.Remove(handle)) {
         // The engine destroys an instance before creating another for the same entity, so this
         // is a mistake in the engine's bookkeeping. The old instance is dropped.
         Log.Error($"A script instance was created for entity '{entity.Name}' while it still had one");
      }
      if (!s_classes.TryGetValue(className, out Type? type)) {
         Log.Error($"Entity '{entity.Name}' has script class '{className}', which the game's scripts do not have. It will not run.");
         return;
      }

      Script script;
      try {
         ConstructingEntity = entity;
         script = (Script)Activator.CreateInstance(type)!;
      } catch (Exception exception) {
         // A constructor that throws reaches here wrapped in a TargetInvocationException.
         Exception cause = exception is TargetInvocationException { InnerException: Exception inner } ? inner : exception;
         Log.Error($"Script {className} on entity '{entity.Name}' threw in its constructor, and has been disabled: {cause}");
         return;
      } finally {
         ConstructingEntity = Entity.Null;
      }
      var instance = new Instance { Script = script, ClassName = className };
      s_instances.Add(handle, instance);
      Run(instance, Phase.OnCreate, 0.0f);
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
            case Phase.OnUpdate:
               instance.Script.OnUpdate(deltaTime);
               break;
            case Phase.OnDestroy:
               instance.Script.OnDestroy();
               break;
         }
      } catch (Exception exception) {
         instance.IsDisabled = true;
         Log.Error($"Script {instance.ClassName} on entity '{SafeName(instance.Script.Entity)}' threw in {phase}, and has been disabled: {exception}");
      }
   }


   // Calls one physics event's handler. An exception it throws disables the instance, as in Run.
   private static void RunEvent(Instance instance, in PhysicsEventData physicsEvent) {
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


   // Drops every reference to the game's classes and asks for its context to be unloaded. The
   // context is freed by a later garbage collection, once nothing refers into it; phase 4 (hot
   // reload) adds waiting for that, and reloading during play.
   private static void ReleaseGameAssembly() {
      s_classes.Clear();
      s_gameContext?.Unload();
      s_gameContext = null;
   }
}

}
