# PikzelRun plays a project's scene without the editor (see Main.cpp). It needs no window, and no
# graphics device unless asked for a screenshot, so it can check on a build machine that a game still
# plays through.

add_executable(PikzelRun)

target_sources(PikzelRun
   PRIVATE
      InputScript.cpp
      InputScript.h
      Main.cpp
      ScreenshotRenderer.cpp
      ScreenshotRenderer.h
      StateTrace.cpp
      StateTrace.h
      ../Shared/ProjectBuild.cpp
      ../Shared/ProjectBuild.h
)

# Its own headers are included as "PikzelRun/InputScript.h".
target_include_directories(PikzelRun PRIVATE "${PROJECT_SOURCE_DIR}/tools")

target_link_libraries(PikzelRun PRIVATE Pikzel::PikzelAssetPipeline)

# Runs C# scripts, so needs the engine's managed assembly built.
add_dependencies(PikzelRun PikzelManaged)

pikzel_set_compile_options(PikzelRun)
set_target_properties(PikzelRun PROPERTIES FOLDER "Tools")
