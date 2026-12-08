#pragma once

#include "Pikzel/Asset/FontImport.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/UI/Font.h"

#include <filesystem>

inline std::filesystem::path
GetTestFontPath() {
   return std::filesystem::path(PKZL_SOURCE_DIRECTORY) / "src/Pikzel/Resources/Fonts/NotoSans-Regular.ttf";
}


// The engine's default font (Noto Sans), compiled once and shared by the UI tests: compiling it
// takes a moment, and every test would otherwise pay for it.
inline const Pikzel::Font&
GetTestFont() {
   static const Pikzel::Font font = Pikzel::ImportFont(Pikzel::Filesystem::ReadBinaryFile(GetTestFontPath()), Pikzel::GetDefaultFontCodepoints());
   return font;
}
