# The licence notices of the third-party code in the player, for packaging a game.
#
# The engine links its libraries statically, so a packaged game carries their code inside its
# executable. Nearly all of them are under licences (MIT, BSD, zlib, Apache) that allow that freely,
# but most ask that their copyright notice and licence text go with every copy. So the build
# gathers them into one file, ThirdPartyNotices.txt, beside the player, and the packager copies it
# into each game with the player's other files (see PlayerFiles.cmake).
#
# Each notice is added in Dependencies.cmake, beside the dependency it is for, and is read from the
# dependency's own licence file, so that it always matches the version built. A few come with no
# such file, only a comment in their source; for those the text is kept in cmake/Licenses, and has to
# be checked by hand when the dependency is upgraded.
#
# Only what the player contains is listed. The libraries that only PikzelAssetPipeline or the editor
# links, Catch2 and the shader compilers do not end up in a game. The font's licence and the .NET runtime's are files of their own in the
# package.

# pikzel_add_third_party_notice(<name> <file>...)
#
# Adds a notice for the library <name>: the text of its licence files, one after another.
# Configuring fails if one is missing, as when an upgrade renames it, rather than leave it out.
function(pikzel_add_third_party_notice name)
   string(REPEAT "=" 80 rule)
   set(notice "${rule}\n${name}\n${rule}\n")
   foreach(licenseFile IN LISTS ARGN)
      file(READ "${licenseFile}" license)
      string(REPLACE "\r\n" "\n" license "${license}")
      string(STRIP "${license}" license)
      string(APPEND notice "\n${license}\n")
      # So that editing one configures again, as editing a CMakeLists.txt does.
      set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${licenseFile}")
   endforeach()
   # One string, not a list: licences have semicolons, which would split them.
   set_property(GLOBAL APPEND_STRING PROPERTY PKZL_THIRD_PARTY_NOTICES "${notice}\n")
endfunction()

# pikzel_write_third_party_notices(<path>)
#
# Writes every notice added so far to the file <path>.
function(pikzel_write_third_party_notices path)
   get_property(notices GLOBAL PROPERTY PKZL_THIRD_PARTY_NOTICES)
   file(WRITE "${path}" "This program is built with the Pikzel engine, which contains the software below. Each part is\nunder its own licence. The licences of the .NET runtime and of the engine's font, where the\nprogram comes with them, are in the dotnet and Fonts folders.\n\n${notices}")
endfunction()
