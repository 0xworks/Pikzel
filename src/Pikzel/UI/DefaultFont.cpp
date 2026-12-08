#include "Pikzel/UI/DefaultFont.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Asset/FontImport.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Guid.h"
#include "Pikzel/Core/Profiler.h"

#include <filesystem>

namespace Pikzel {

namespace {

constexpr Guid s_DefaultFontId = {.High = 0x5f0c2e9a7b3d4e18, .Low = 0xa46b1d03c8e27f95};
constexpr const char* s_DefaultFontFile = "NotoSans-Regular.ttf";

}


AssetId
GetDefaultFontId() {
   return s_DefaultFontId;
}


void
AddDefaultFont(AssetManager& assets) {
   PKZL_PROFILE_FUNCTION();
   const std::filesystem::path path = Filesystem::GetExecutableDirectory() / "Fonts" / s_DefaultFontFile;
   assets.Add(GetDefaultFontId(), FontAsset{.name = "Noto Sans", .font = ImportFont(Filesystem::ReadBinaryFile(path), GetDefaultFontCodepoints())});
}

}
