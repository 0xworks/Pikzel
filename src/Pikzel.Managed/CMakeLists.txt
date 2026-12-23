# The engine's managed assembly, built with dotnet into the Managed directory next to the
# executables, where ScriptHost looks for it (see docs/Scripting.md).

# The typed component wrappers (Generated/Components.g.cs) are generated from the engine's
# ComponentRegistry by PikzelScriptComponents, which links the engine (see "Component access" in
# docs/Scripting.md). Generating them before every build of the assembly keeps them following the
# components: the tool is rebuilt whenever the engine is, and so runs again.
#
# The file is checked in, so the assembly builds without the tool (with PKZL_BUILD_TOOLS off),
# and so that a change to the scripting API shows in a diff. The tool only writes it when it
# differs, so Pikzel.Managed is rebuilt only when the wrappers change: the stamp says that the tool
# has run, the file is a byproduct whose time only moves when its contents do.
set(generatedComponents "${CMAKE_CURRENT_SOURCE_DIR}/Generated/Components.g.cs")
if(PKZL_BUILD_TOOLS)
   set(generatorStamp "${CMAKE_CURRENT_BINARY_DIR}/PikzelScriptComponents.stamp")
   add_custom_command(
      OUTPUT "${generatorStamp}"
      BYPRODUCTS "${generatedComponents}"
      COMMAND PikzelScriptComponents "${generatedComponents}" "${generatorStamp}"
      DEPENDS PikzelScriptComponents
      COMMENT "Generating Pikzel.Managed's component wrappers"
      VERBATIM
   )
   add_custom_target(PikzelManagedComponents DEPENDS "${generatorStamp}")
   set_target_properties(PikzelManagedComponents PROPERTIES FOLDER "Engine")
endif()

pikzel_add_dotnet_project(
   PikzelManaged
   PROJECT "${CMAKE_CURRENT_SOURCE_DIR}/Pikzel.Managed.csproj"
   OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/Managed"
   SOURCES
      "${CMAKE_CURRENT_SOURCE_DIR}/Application.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Cameras.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Audio.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/AudioClip.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Color.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/DebugDraw.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Entity.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Input.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Log.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Font.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Material.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Prefab.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/SaveData.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Scene.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Script.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/ScriptAttributes.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Texture.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Time.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Ui.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/AI/SteeringAgent.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Components/AnimationEvent.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Components/Animator.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Components/AssetId.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Components/AudioEmitter.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Components/Component.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Components/MeshInstance.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Components/SkeletonPose.cs"
      "${generatedComponents}"
      "${CMAKE_CURRENT_SOURCE_DIR}/Interop/Bootstrap.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Interop/Diagnostics.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Interop/GameLoadContext.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Interop/InteropTypes.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Interop/NativeText.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Interop/ScriptFields.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Interop/ScriptRuntime.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Physics/CharacterController.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Physics/EntityPhysics.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Physics/Joints.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Physics/Physics.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Physics/PhysicsTypes.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Physics/RigidBody.cs"
)
set_target_properties(PikzelManaged PROPERTIES FOLDER "Engine")

# What a packaged game needs to run scripts (see cmake/PlayerFiles.cmake): the assembly, and the
# files the .NET host reads beside it to start the runtime and resolve its dependencies. Not its
# .pdb, nor runtimeconfig.dev.json, which points the runtime at this machine's NuGet folders.
pikzel_add_player_files(Managed/Pikzel.Managed.dll Managed/Pikzel.Managed.deps.json Managed/Pikzel.Managed.runtimeconfig.json)
if(PKZL_BUILD_TOOLS)
   add_dependencies(PikzelManaged PikzelManagedComponents)
endif()
