# The engine's managed assembly, built with dotnet into the Managed directory next to the
# executables, where ScriptHost looks for it (see docs/Scripting.md).

pikzel_add_dotnet_project(
   PikzelManaged
   PROJECT "${CMAKE_CURRENT_SOURCE_DIR}/Pikzel.Managed.csproj"
   OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/Managed"
   SOURCES
      "${CMAKE_CURRENT_SOURCE_DIR}/Entity.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Input.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Log.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Script.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/ScriptAttributes.cs"
      "${CMAKE_CURRENT_SOURCE_DIR}/Time.cs"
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
