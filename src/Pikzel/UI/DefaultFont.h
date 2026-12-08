#pragma once

#include "Pikzel/Asset/AssetId.h"

// The engine's own font, which the UI draws text with when a game gives none of its own: Noto
// Sans, from the Fonts folder the build copies next to every program (see
// src/Pikzel/Resources/Fonts).
//
// Like the primitive meshes (see Asset/PrimitiveMeshes.h), it has a fixed AssetId and is handed
// to the asset manager in memory, so every project has it without any files, and the UI loads it
// by id like any other font. Unlike them, it is compiled from a font file when it is added, by the
// same importer a project's fonts go through (see Asset/FontImport.h).
namespace Pikzel {

class AssetManager;

AssetId GetDefaultFontId();

// Compiles the default font and gives it to assets. Throws std::runtime_error if its file is
// missing or cannot be read.
void AddDefaultFont(AssetManager& assets);

}
