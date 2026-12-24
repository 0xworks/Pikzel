#pragma once

#include "Pikzel/Asset/Image.h"
#include "Pikzel/Renderer/Buffer.h"
#include "Pikzel/Renderer/Texture.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>

namespace Pikzel {

class CommandList;
class GraphicsDevice;
class Scene;
class SceneRenderer;
class Toasts;
struct SceneView;

// A project's thumbnail: a picture of it that the project launcher shows in place of an icon.
//
// It is a PNG file, Thumbnail.png, beside Project.json at the top of the project directory. It
// belongs to the project, not to the editor's own settings, so it is kept in version control
// with the rest of the project, and everyone working on the project sees the same picture. A
// project without one is shown with a placeholder.
//
// PNG rather than a compiled asset: the launcher shows projects before any of them is open, so
// it cannot rely on the asset database, and anyone can replace the picture with one made in a
// paint program. 16:9, the shape of a typical game window, at a size that stays sharp in the
// launcher's cards on a high-DPI display.
inline constexpr std::string_view ProjectThumbnailFileName = "Thumbnail.png";
inline constexpr uint32_t ProjectThumbnailWidth = 640;
inline constexpr uint32_t ProjectThumbnailHeight = 360;

std::filesystem::path GetProjectThumbnailPath(const std::filesystem::path& projectDirectory);

// Reads the thumbnail of the project at projectDirectory, sRGB, with a full mip chain so that it
// can be drawn smaller than it is. Nothing if the project has none. Throws std::runtime_error if
// the file is there but cannot be read.
std::optional<ImageData> LoadProjectThumbnail(const std::filesystem::path& projectDirectory);

// Captures a project's thumbnail from the scene, as the editor's viewport sees it, and saves it.
//
// The scene is rendered a second time, through the viewport's camera, into textures of the
// thumbnail's size: a picture of the viewport's own texture would have its shape (whatever the
// panel's is) and its editing aids (the grid, the selection outline). The thumbnail keeps the
// viewport camera's vertical field of view, so it shows as much of the scene top to bottom, and
// more or less of it side to side, as its shape differs from the panel's.
//
// The result reaches the CPU as a pick does (see "Picking" in ViewportPanel.h): the image is
// copied into a buffer the CPU can read, and read when the frame in flight that recorded the
// copy comes round again, by which time the GPU has finished with it. Nothing waits for the GPU,
// and the file is written a couple of frames after the request.
class ProjectThumbnailCapture {
public:
   ProjectThumbnailCapture(GraphicsDevice& device, SceneRenderer& sceneRenderer, Toasts& toasts, std::filesystem::path projectDirectory);

   ProjectThumbnailCapture(const ProjectThumbnailCapture&) = delete;
   ProjectThumbnailCapture& operator=(const ProjectThumbnailCapture&) = delete;

   // Asks for a thumbnail to be captured the next time Render is called.
   void Request();

   // Saves the thumbnail captured when inFlightIndex was last used, if one was, then renders a
   // requested capture through view and records its copy. Call it once per frame, after the
   // viewport's rendering. Failures to save are shown in a toast.
   void Render(const Scene& scene, const SceneView& view, CommandList& commandList, uint32_t inFlightIndex);

   // Saves a capture still on its way, so that closing the editor straight after asking for one
   // does not lose it. The GPU must be idle (GraphicsDevice::WaitIdle).
   void SavePending();

private:
   void Save();

   SceneRenderer& m_SceneRenderer;
   Toasts& m_Toasts;
   std::filesystem::path m_ProjectDirectory;

   Texture m_ColorTexture;
   Texture m_DepthTexture;
   // Rows of the image, each padded to the alignment copies need.
   Buffer m_ReadbackBuffer;
   uint32_t m_RowPitch = 0;
   // The textures have not been rendered into: their first transitions come from Undefined.
   bool m_AreTexturesNew = true;

   bool m_IsRequested = false;
   // The frame in flight whose commands copy a capture into m_ReadbackBuffer, until it is read.
   std::optional<uint32_t> m_PendingInFlightIndex;
};

}
