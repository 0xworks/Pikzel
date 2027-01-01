# PikzelContent looks at, changes and checks a project's scenes, prefabs, graphs and materials from
# the command line (see Main.cpp). It needs no window or graphics device.

add_executable(PikzelContent)

target_sources(PikzelContent
   PRIVATE
      ContentEdit.cpp
      ContentEdit.h
      ContentLookup.cpp
      ContentLookup.h
      Description.cpp
      Description.h
      FieldPath.cpp
      FieldPath.h
      GraphContent.cpp
      GraphContent.h
      GraphPlacement.cpp
      GraphPlacement.h
      Main.cpp
      MaterialContent.cpp
      MaterialContent.h
      SceneContent.cpp
      SceneContent.h
      Validation.cpp
      Validation.h
      ../Shared/ProjectBuild.cpp
      ../Shared/ProjectBuild.h
)

# Its own headers are included as "PikzelContent/FieldPath.h".
target_include_directories(PikzelContent PRIVATE "${PROJECT_SOURCE_DIR}/tools")

# nlohmann/json, as it works on fields as the files hold them (see Pikzel/Core/FieldSerialization.h).
target_link_libraries(PikzelContent PRIVATE Pikzel::PikzelAssetPipeline nlohmann_json::nlohmann_json)

# Reads what the project's C# scripts expose, so needs the engine's managed assembly built.
add_dependencies(PikzelContent PikzelManaged)

pikzel_set_compile_options(PikzelContent)
set_target_properties(PikzelContent PROPERTIES FOLDER "Tools")
