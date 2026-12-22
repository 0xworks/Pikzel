# The files the player needs beside it at run time, for packaging a game.
#
# Every program in the build shares one runtime output directory (bin), and its Shaders, Fonts and
# Managed folders: the editor's shaders and fonts, the examples' shaders and the managed
# assembly's debug files sit there beside the engine's own. A packaged game needs only the files
# the player reads, so the packager cannot copy those folders whole, and cannot tell from the files
# themselves which program each belongs to. The build can: each file is added by the target that
# needs it. So the build lists the player's files as it adds them, with pikzel_add_player_files,
# and PikzelPlayer's CMakeLists.txt writes the list into bin, beside the player, as
# PikzelPlayerFiles.txt, which the packager copies exactly (see src/PikzelAssetPipeline/GamePackage.h).
#
# The alternatives were to name the files in the packager, which would go stale whenever a shader
# was added, or to give the player an output directory of its own, which would mean a second copy
# of every engine file in the build tree.

# pikzel_add_player_files(<path>...)
#
# Adds files to the player's list, each relative to the runtime output directory, with forward
# slashes, such as Shaders/Model.VertexMain.spv. Call it before src/PikzelPlayer is added.
function(pikzel_add_player_files)
   set_property(GLOBAL APPEND PROPERTY PKZL_PLAYER_FILES ${ARGN})
endfunction()
