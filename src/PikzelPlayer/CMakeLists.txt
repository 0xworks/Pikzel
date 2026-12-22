# PikzelPlayer plays a project as a game, in a window of its own, without the editor (see
# Main.cpp). It is what a game ships as.

add_executable(PikzelPlayer)

target_sources(PikzelPlayer
   PRIVATE
      FrameRateCounter.cpp
      FrameRateCounter.h
      LoadingScreen.cpp
      LoadingScreen.h
      Main.cpp
)

target_link_libraries(PikzelPlayer PRIVATE Pikzel::Pikzel)

# On Windows a game is a windowed program, not a console one, so that starting it opens no console
# window beside the game's. It still starts at main, rather than the WinMain a windowed program
# starts at by default, so that it reads its arguments the same way everywhere. Started from a
# terminal, it writes its log there (see AttachParentConsole in Main.cpp).
if(WIN32)
   set_target_properties(PikzelPlayer PROPERTIES WIN32_EXECUTABLE TRUE)
   if(MSVC)
      target_link_options(PikzelPlayer PRIVATE /ENTRY:mainCRTStartup)
   endif()
endif()

# Runs C# scripts, so needs the engine's managed assembly built.
add_dependencies(PikzelPlayer PikzelManaged)

pikzel_set_compile_options(PikzelPlayer)

# The licences of the libraries linked into the player, which must go with every copy of it (see
# cmake/ThirdPartyNotices.cmake).
pikzel_write_third_party_notices("${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/ThirdPartyNotices.txt")
pikzel_add_player_files(ThirdPartyNotices.txt)

# The list of the files the player needs beside it, one per line, which the packager copies into a
# packaged game (see cmake/PlayerFiles.cmake). Written when the build files are generated, beside
# the player.
get_property(playerFiles GLOBAL PROPERTY PKZL_PLAYER_FILES)
list(REMOVE_DUPLICATES playerFiles)
list(JOIN playerFiles "\n" playerFileLines)
file(GENERATE OUTPUT "$<TARGET_FILE_DIR:PikzelPlayer>/PikzelPlayerFiles.txt" CONTENT "${playerFileLines}\n")
