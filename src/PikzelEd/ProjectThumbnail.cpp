#include "PikzelEd/ProjectThumbnail.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Renderer/CommandList.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/SceneRenderer.h"
#include "Pikzel/Renderer/SceneView.h"
#include "PikzelAssetPipeline/ImageFile.h"
#include "PikzelEd/Panels/ViewportPanel.h"
#include "PikzelEd/Toasts.h"

#include <cstddef>
#include <cstring>
#include <exception>
#include <format>
#include <span>
#include <system_error>
#include <utility>
#include <vector>

namespace Pikzel {

namespace {

constexpr uint32_t s_BytesPerTexel = 4;


uint32_t
GetRowPitch(const GraphicsDevice& device) {
   const uint32_t alignment = device.GetTextureCopyRowAlignment();
   return (ProjectThumbnailWidth * s_BytesPerTexel + alignment - 1) / alignment * alignment;
}

}


std::filesystem::path
GetProjectThumbnailPath(const std::filesystem::path& projectDirectory) {
   return projectDirectory / ProjectThumbnailFileName;
}


std::optional<ImageData>
LoadProjectThumbnail(const std::filesystem::path& projectDirectory) {
   const std::filesystem::path path = GetProjectThumbnailPath(projectDirectory);
   std::error_code error;
   if (!std::filesystem::is_regular_file(path, error)) {
      return std::nullopt;
   }
   ImageData image = DecodeImage(Filesystem::ReadBinaryFile(path), ColorSpace::Srgb);
   if (image.format != ImageFormat::RGBA8) {
      // A DDS file renamed to .png, say. Only PNG and JPEG are expected, which decode to RGBA8.
      throw std::runtime_error("the image is not an ordinary color image");
   }
   GenerateMipChain(image);
   return image;
}


ProjectThumbnailCapture::ProjectThumbnailCapture(GraphicsDevice& device, SceneRenderer& sceneRenderer, Toasts& toasts, std::filesystem::path projectDirectory)
: m_SceneRenderer(sceneRenderer)
, m_Toasts(toasts)
, m_ProjectDirectory(std::move(projectDirectory))
, m_ColorTexture(device, {.width = ProjectThumbnailWidth, .height = ProjectThumbnailHeight, .format = ViewportPanel::ColorFormat, .usage = TextureUsage::ColorAttachment})
, m_DepthTexture(device, {.width = ProjectThumbnailWidth, .height = ProjectThumbnailHeight, .format = ViewportPanel::DepthFormat, .usage = TextureUsage::DepthAttachment})
, m_ReadbackBuffer(device, BufferSettings{.size = static_cast<uint64_t>(GetRowPitch(device)) * ProjectThumbnailHeight, .isHostReadable = true})
, m_RowPitch(GetRowPitch(device)) {
}


void
ProjectThumbnailCapture::Request() {
   m_IsRequested = true;
}


void
ProjectThumbnailCapture::Render(const Scene& scene, const SceneView& view, CommandList& commandList, const uint32_t inFlightIndex) {
   // The swap chain has waited for the GPU to finish the last frame recorded with this slot.
   if (m_PendingInFlightIndex == inFlightIndex) {
      m_PendingInFlightIndex.reset();
      Save();
   }
   // One capture at a time, as there is one buffer: a request made while one is on its way waits
   // for it.
   if (!m_IsRequested || m_PendingInFlightIndex) {
      return;
   }
   m_IsRequested = false;

   // The last capture left the color texture as a copy source.
   commandList.TransitionTexture(m_ColorTexture, m_AreTexturesNew ? TextureState::Undefined : TextureState::CopySource, TextureState::ColorAttachment);
   commandList.TransitionTexture(m_DepthTexture, m_AreTexturesNew ? TextureState::Undefined : TextureState::DepthAttachment, TextureState::DepthAttachment);
   m_AreTexturesNew = false;

   // As the game would show it: none of the viewport's debugging views.
   SceneView thumbnailView = view;
   thumbnailView.debugLines = {};
   thumbnailView.isCascadeViewEnabled = false;
   thumbnailView.isLightClusterViewEnabled = false;
   thumbnailView.isSkeletonViewEnabled = false;
   m_SceneRenderer.Render(scene, thumbnailView, commandList, m_ColorTexture.GetRenderTarget(), m_DepthTexture.GetRenderTarget());

   commandList.TransitionTexture(m_ColorTexture, TextureState::ColorAttachment, TextureState::CopySource);
   commandList.CopyTextureToBuffer(m_ColorTexture, {.width = ProjectThumbnailWidth, .height = ProjectThumbnailHeight}, m_ReadbackBuffer, m_RowPitch);
   m_PendingInFlightIndex = inFlightIndex;
}


void
ProjectThumbnailCapture::SavePending() {
   if (m_PendingInFlightIndex) {
      m_PendingInFlightIndex.reset();
      Save();
   }
}


void
ProjectThumbnailCapture::Save() {
   const std::filesystem::path path = GetProjectThumbnailPath(m_ProjectDirectory);
   try {
      std::vector<std::byte> rows(static_cast<std::size_t>(m_RowPitch) * ProjectThumbnailHeight);
      m_ReadbackBuffer.Read(rows);

      // The texture is sRGB, so its bytes are already the encoded colors a PNG holds. Rows are
      // unpadded, and alpha made opaque: what the renderer leaves there is not coverage, and a
      // translucent picture would show the launcher through it.
      ImageData image{.name = "Thumbnail", .width = ProjectThumbnailWidth, .height = ProjectThumbnailHeight, .mipCount = 1};
      const std::size_t rowSize = static_cast<std::size_t>(ProjectThumbnailWidth) * s_BytesPerTexel;
      image.texels.resize(rowSize * ProjectThumbnailHeight);
      for (uint32_t y = 0; y < ProjectThumbnailHeight; ++y) {
         std::memcpy(image.texels.data() + y * rowSize, rows.data() + static_cast<std::size_t>(y) * m_RowPitch, rowSize);
      }
      for (std::size_t i = s_BytesPerTexel - 1; i < image.texels.size(); i += s_BytesPerTexel) {
         image.texels[i] = std::byte{255};
      }

      Filesystem::WriteFile(path, EncodePng(image));
      PKZL_LOG_INFO("Saved the project thumbnail to '{}'", Filesystem::ToUtf8(path));
   } catch (const std::exception& e) {
      m_Toasts.Show(std::format("The project thumbnail was not saved: {}", e.what()), ToastKind::Error);
   }
}

}
