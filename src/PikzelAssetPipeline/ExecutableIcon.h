#pragma once

#include <array>
#include <cstddef>
#include <filesystem>
#include <span>
#include <vector>

// Gives an executable an icon after it has been built, so that a packaged game, whose executable is
// a copy of the player, has an icon of its own (see GamePackage.h).
//
// The usual way to give a Windows program an icon is to compile a .rc file into it. A packaged game
// is not compiled, so the icon goes into the copy as the resources the .rc file would have made.
//
// An icon is several images of different sizes, and Windows picks the nearest for each place it
// shows one. A .ico file is a directory of the images followed by the images themselves. In an
// executable, each image is a resource of its own (RT_ICON), and the directory is another
// (RT_GROUP_ICON) that names its images by resource id, where the file has their offsets.
namespace Pikzel {

// One image of a .ico file.
struct IconImage {
   // The image's directory entry up to where it says where the image is: its width, height, colour
   // count, planes, bits per pixel and size in bytes. An executable's directory has the same bytes.
   std::array<std::byte, 12> description = {};
   // The image itself, a PNG or a bitmap, as it is in the file.
   std::vector<std::byte> data;
};

// Reads the images from the contents of a .ico file. Throws std::runtime_error if it is not one, or
// is cut short.
std::vector<IconImage> ReadIconImages(std::span<const std::byte> file);

// Puts images into executable as its icon, for Explorer, and for the windows it opens and their
// taskbar buttons. Throws std::runtime_error if executable cannot be changed. Only a Windows
// executable holds an icon: on other platforms this logs a warning and does nothing.
void SetExecutableIcon(const std::filesystem::path& executable, std::span<const IconImage> images);

}
