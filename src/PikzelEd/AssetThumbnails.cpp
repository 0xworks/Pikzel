#include "PikzelEd/AssetThumbnails.h"
#include "Pikzel/Asset/AssetFile.h"
#include "Pikzel/Asset/Image.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Renderer/Camera.h"
#include "Pikzel/Renderer/Color.h"
#include "Pikzel/Renderer/CommandList.h"
#include "Pikzel/Renderer/Exposure.h"
#include "Pikzel/Renderer/GpuAssets.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/SceneRenderer.h"
#include "Pikzel/Renderer/SceneView.h"
#include "Pikzel/Renderer/Shader.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelAssetPipeline/AssetDatabase.h"
#include "PikzelEd/AssetPreviewScene.h"
#include "PikzelEd/Panels/ViewportPanel.h"

#include <rtm/vector4f.h>

#include <algorithm>
#include <cmath>
#include <exception>
#include <numbers>
#include <utility>

namespace Pikzel {

namespace {

constexpr uint32_t s_AtlasSize = 2048;
constexpr uint32_t s_CellsPerRow = s_AtlasSize / AssetThumbnails::CellSize;

// Scenes are rendered at four times the cell's size and filtered down (see the blit shader).
// Besides smoothing edges, this keeps textures sharp: the renderer picks mips for the size a
// surface appears, and at a thumbnail's size a texture atlas's small mips average its islands
// with the empty space between them, which is usually black, darkening the whole model.
constexpr uint32_t s_SceneSize = 4 * AssetThumbnails::CellSize;
constexpr std::size_t s_CellCount = static_cast<std::size_t>(s_CellsPerRow) * s_CellsPerRow;

constexpr uint32_t s_ImageSetIndex = 0;
constexpr uint32_t s_ImageRange = 0;
constexpr uint32_t s_SamplerRange = 1;

// Matches BlitConstants in AssetThumbnails.slang.
struct BlitConstants {
   float offset[2];
   float scale[2];
   float isAlphaKept;
};
static_assert(sizeof(BlitConstants) == 20, "BlitConstants must match the shader's layout");


Pipeline
CreateBlitPipeline(GraphicsDevice& device) {
   const Shader vertexShader(device, "AssetThumbnails", "VertexMain");
   const Shader fragmentShader(device, "AssetThumbnails", "FragmentMain");
   return Pipeline(
      device,
      {
         .vertexShader = &vertexShader,
         .fragmentShader = &fragmentShader,
         .descriptorSets = {
            {.registerSpace = 1, .ranges = {{.type = DescriptorType::Texture, .baseRegister = 0}, {.type = DescriptorType::Sampler, .baseRegister = 0}}},
         },
         .pushConstantsSize = sizeof(BlitConstants),
         .cullMode = CullMode::None,
         .colorFormat = ViewportPanel::ColorFormat,
      }
   );
}


// The image with its mips larger than twice a cell left out, as they would never be sampled.
// A block-compressed image keeps a level only if its size is a whole number of blocks, as a
// texture's top level must be.
TextureAsset
DropLargeMips(const TextureAsset& image) {
   uint32_t first = 0;
   while (first + 1 < image.mipCount) {
      const uint32_t width = GetMipDimension(image.width, first);
      const uint32_t height = GetMipDimension(image.height, first);
      const uint32_t nextWidth = GetMipDimension(image.width, first + 1);
      const uint32_t nextHeight = GetMipDimension(image.height, first + 1);
      const bool isNextUsable = !IsBlockCompressed(image.format) || (nextWidth % 4 == 0 && nextHeight % 4 == 0);
      if (std::max(width, height) <= 2 * AssetThumbnails::CellSize || !isNextUsable) {
         break;
      }
      ++first;
   }
   TextureAsset reduced{
      .name = image.name,
      .width = GetMipDimension(image.width, first),
      .height = GetMipDimension(image.height, first),
      .mipCount = image.mipCount - first,
      .colorSpace = image.colorSpace,
      .format = image.format,
   };
   const std::size_t offset = GetImageSize(image.format, image.width, image.height, first);
   reduced.texels.assign(image.texels.begin() + static_cast<std::ptrdiff_t>(offset), image.texels.end());
   return reduced;
}


// A camera looking at the box from above and in front, slightly to the right, as close as it
// can be with all eight of the box's corners in view. Fitting the corners rather than the box's
// bounding sphere matters for thumbnails: a character in its T-pose is wide and flat, and the
// sphere around it would leave the character a small figure in the middle of the cell.
//
// A corner at offset c from the box's centre, with the camera at distance d along direction,
// is d - dot(c, direction) in front of the camera, and dot(c, right) to the side of the view's
// axis. It is in view when its side offset is no more than tan(fov / 2) times its depth, so
// when d >= |dot(c, right)| / tan(fov / 2) + dot(c, direction), and likewise for up. The view
// is square, so one field of view serves both.
SceneView
FrameBounds(const BoundingBox& bounds) {
   const rtm::vector4f center = rtm::vector_mul(rtm::vector_add(bounds.min, bounds.max), 0.5f);
   const rtm::vector4f halfExtent = rtm::vector_mul(rtm::vector_sub(bounds.max, bounds.min), 0.5f);
   // A narrow field of view flattens the perspective, as product shots do.
   constexpr float fov = std::numbers::pi_v<float> / 6.0f;
   // A little room around the asset, so it does not touch the cell's edges.
   constexpr float margin = 1.08f;
   const float tanHalfFov = std::tan(fov * 0.5f) / margin;
   const rtm::vector4f direction = rtm::vector_normalize3(rtm::vector_set(0.55f, 0.45f, 1.0f));
   const rtm::vector4f right = rtm::vector_normalize3(rtm::vector_cross3(rtm::vector_set(0.0f, 1.0f, 0.0f), direction));
   const rtm::vector4f up = rtm::vector_cross3(direction, right);

   float distance = 0.0f;
   float nearestDepthOffset = 0.0f;
   for (uint32_t corner = 0; corner < 8; ++corner) {
      const rtm::vector4f sign = rtm::vector_set((corner & 1) != 0 ? 1.0f : -1.0f, (corner & 2) != 0 ? 1.0f : -1.0f, (corner & 4) != 0 ? 1.0f : -1.0f);
      const rtm::vector4f offset = rtm::vector_mul(halfExtent, sign);
      const float towardCamera = rtm::vector_dot3(offset, direction);
      const float side = std::max(std::abs(rtm::vector_dot3(offset, right)), std::abs(rtm::vector_dot3(offset, up)));
      distance = std::max(distance, side / tanHalfFov + towardCamera);
      nearestDepthOffset = std::max(nearestDepthOffset, towardCamera);
   }
   distance = std::max(distance, 0.001f);
   const rtm::vector4f eye = rtm::vector_add(center, rtm::vector_mul(direction, distance));
   return SceneView{
      .viewMatrix = CreateLookAtMatrix(eye, center, rtm::vector_set(0.0f, 1.0f, 0.0f)),
      .position = eye,
      .forward = rtm::vector_neg(direction),
      .verticalFov = fov,
      // Half the depth of the nearest corner: close enough to clip nothing, far enough to keep
      // depth precision for the small scene.
      .nearDistance = std::max((distance - nearestDepthOffset) * 0.5f, distance * 0.001f),
      .ev100 = GetPreviewEv100(),
      .bloomStrength = 0.0f,
   };
}

}


bool
AssetThumbnails::CanHaveThumbnail(const AssetType type) {
   return type == AssetType::Texture || type == AssetType::Material || type == AssetType::Mesh || type == AssetType::Model;
}


AssetThumbnails::AssetThumbnails(GraphicsDevice& device, const ImGuiRenderer& imGuiRenderer, AssetManager& assets, const AssetDatabase& database, const uint32_t framesInFlight)
: m_Device(device)
, m_Assets(assets)
, m_Database(database)
, m_BlitPipeline(CreateBlitPipeline(device))
, m_Sampler(device, {.addressMode = AddressMode::ClampToEdge})
, m_Atlas(device, {.width = s_AtlasSize, .height = s_AtlasSize, .format = ViewportPanel::ColorFormat, .usage = TextureUsage::ColorAttachment | TextureUsage::ShaderResource})
, m_AtlasImage(imGuiRenderer, m_Atlas)
, m_SourceTextures(framesInFlight)
, m_SceneColor(device, {.width = s_SceneSize, .height = s_SceneSize, .format = ViewportPanel::ColorFormat, .usage = TextureUsage::ColorAttachment | TextureUsage::ShaderResource})
, m_SceneDepth(device, {.width = s_SceneSize, .height = s_SceneSize, .format = ViewportPanel::DepthFormat, .usage = TextureUsage::DepthAttachment})
, m_SceneColorSet(device, m_BlitPipeline, s_ImageSetIndex)
, m_FramesInFlight(framesInFlight) {
   m_SceneColorSet.SetTexture(s_ImageRange, m_SceneColor);
   m_SceneColorSet.SetSampler(s_SamplerRange, m_Sampler);
   for (uint32_t frame = 0; frame < framesInFlight; ++frame) {
      DescriptorSet& set = m_SourceSets.emplace_back(device, m_BlitPipeline, s_ImageSetIndex);
      set.SetSampler(s_SamplerRange, m_Sampler);
   }
}


// The textures and the renderer's GPU resources may still be in use by frames in flight.
AssetThumbnails::~AssetThumbnails() {
   m_Device.WaitIdle();
}


std::optional<AssetThumbnails::Thumbnail>
AssetThumbnails::Find(const AssetId id, const AssetType type) {
   if (!CanHaveThumbnail(type) || id.IsNull() || m_Failed.contains(id)) {
      return std::nullopt;
   }
   const int frame = ImGui::GetFrameCount();
   if (const auto found = m_CellIndices.find(id); found != m_CellIndices.end()) {
      Cell& cell = m_Cells[found->second];
      cell.lastShownFrame = frame;
      // One skipped while out of view, or out of date, goes back in the queue.
      if (!cell.isQueued && (!cell.isReady || cell.isStale)) {
         cell.isQueued = true;
         m_Queue.push_back(found->second);
      }
      return cell.isReady ? std::optional(GetThumbnail(found->second)) : std::nullopt;
   }

   const std::optional<std::size_t> cellIndex = TakeCell();
   if (!cellIndex) {
      return std::nullopt;
   }
   Cell& cell = m_Cells[*cellIndex];
   // A cell taken from another asset may still be in the queue, where it now stands for this one.
   const bool isQueued = cell.isQueued;
   cell = Cell{.id = id, .type = type, .lastShownFrame = frame, .isQueued = true};
   if (!isQueued) {
      m_Queue.push_back(*cellIndex);
   }
   m_CellIndices[id] = *cellIndex;
   return std::nullopt;
}


std::optional<std::size_t>
AssetThumbnails::TakeCell() {
   if (m_Cells.size() < s_CellCount) {
      m_Cells.emplace_back();
      return m_Cells.size() - 1;
   }
   const int frame = ImGui::GetFrameCount();
   std::optional<std::size_t> oldest;
   for (std::size_t index = 0; index < m_Cells.size(); ++index) {
      const Cell& cell = m_Cells[index];
      if (cell.id.IsNull()) {
         oldest = index;
         break;
      }
      if (cell.lastShownFrame < frame && (!oldest || cell.lastShownFrame < m_Cells[*oldest].lastShownFrame)) {
         oldest = index;
      }
   }
   if (oldest && !m_Cells[*oldest].id.IsNull()) {
      m_CellIndices.erase(m_Cells[*oldest].id);
   }
   return oldest;
}


void
AssetThumbnails::Render(CommandList& commandList, const uint32_t inFlightIndex) {
   // Only thumbnails still being shown are made: one asked for and scrolled away before its turn
   // waits until it is shown again.
   const int frame = ImGui::GetFrameCount();
   std::optional<std::size_t> next;
   while (!m_Queue.empty() && !next) {
      const std::size_t index = m_Queue.front();
      m_Queue.pop_front();
      Cell& cell = m_Cells[index];
      cell.isQueued = false;
      if (!cell.id.IsNull() && cell.lastShownFrame >= frame - 1) {
         next = index;
      }
   }
   if (!next) {
      return;
   }

   if (m_IsAtlasNew) {
      ClearAtlas(commandList);
   }
   Cell& cell = m_Cells[*next];
   try {
      if (cell.type == AssetType::Texture) {
         RenderTexture(commandList, inFlightIndex, *next);
      } else {
         RenderScene(commandList, inFlightIndex, *next);
      }
      cell.isReady = true;
      cell.isStale = false;
   } catch (const std::exception& e) {
      // Shown with its icon from now on, until it is recompiled.
      PKZL_LOG_WARN("Cannot make a thumbnail of {} {}: {}", GetAssetTypeName(cell.type), cell.id, e.what());
      m_Failed.insert(cell.id);
      m_CellIndices.erase(cell.id);
      cell = Cell{};
   }
}


void
AssetThumbnails::Invalidate(const std::span<const AssetId> ids) {
   for (const AssetId id : ids) {
      m_Failed.erase(id);
      if (const auto found = m_CellIndices.find(id); found != m_CellIndices.end()) {
         // Requeued the next time it is shown (see Find).
         m_Cells[found->second].isStale = true;
      }
   }
   if (m_Renderer) {
      m_Renderer->InvalidateAssets(ids);
   }
}


void
AssetThumbnails::ClearAtlas(CommandList& commandList) {
   commandList.TransitionTexture(m_Atlas, TextureState::Undefined, TextureState::ColorAttachment);
   const RenderTarget target = m_Atlas.GetRenderTarget();
   commandList.BeginRendering({.colorTarget = &target, .clearColor = Color{.a = 0.0f}});
   commandList.EndRendering();
   commandList.TransitionTexture(m_Atlas, TextureState::ColorAttachment, TextureState::ShaderResource);
   m_IsAtlasNew = false;
}


// The texture is uploaded into this frame in flight's slot, replacing the one copied the last
// time this slot was recorded, which the GPU has finished with by now.
void
AssetThumbnails::RenderTexture(CommandList& commandList, const uint32_t inFlightIndex, const std::size_t cellIndex) {
   const TextureAsset image = DropLargeMips(ReadAssetFile<TextureAsset>(m_Database.GetCompiledDirectory(), m_Cells[cellIndex].id));
   std::optional<Texture>& texture = m_SourceTextures[inFlightIndex];
   texture = UploadTexture(m_Device, image);
   DescriptorSet& set = m_SourceSets[inFlightIndex];
   set.SetTexture(s_ImageRange, *texture);
   Blit(commandList, set, cellIndex, image.width, image.height, false);
}


void
AssetThumbnails::RenderScene(CommandList& commandList, const uint32_t inFlightIndex, const std::size_t cellIndex) {
   if (!m_Renderer) {
      m_Renderer = std::make_unique<SceneRenderer>(m_Device, m_Assets, SceneRendererSettings{.colorFormat = ViewportPanel::ColorFormat, .depthFormat = ViewportPanel::DepthFormat, .framesInFlight = m_FramesInFlight});
   }
   // Nothing the renderer has is in the commands being recorded, as it draws one thumbnail a frame,
   // and ReleaseAssets waits for the frames before.
   const AssetInfo* asset = m_Database.FindAsset(m_Cells[cellIndex].id);
   const AssetId source = asset != nullptr ? asset->sourceId : AssetId{};
   if (source != m_RenderedSource) {
      m_Renderer->ReleaseAssets();
      m_RenderedSource = source;
   }
   Scene scene;
   // With the sky behind it, as in the asset viewer: against black, dark materials (most
   // characters' clothing) disappear.
   AddPreviewLighting(scene, std::nullopt, true);
   PlaceAssetInScene(scene, m_Database, m_Cells[cellIndex].id, m_Cells[cellIndex].type);

   // Waits for the asset's files, so that it is drawn complete, and its bounds are known.
   m_Renderer->LoadAssets(scene);
   const std::optional<BoundingBox> bounds = m_Renderer->ComputeBounds(scene);
   if (!bounds) {
      throw std::runtime_error("it has nothing to draw");
   }

   commandList.TransitionTexture(m_SceneColor, m_AreSceneTexturesNew ? TextureState::Undefined : TextureState::ShaderResource, TextureState::ColorAttachment);
   commandList.TransitionTexture(m_SceneDepth, m_AreSceneTexturesNew ? TextureState::Undefined : TextureState::DepthAttachment, TextureState::DepthAttachment);
   m_AreSceneTexturesNew = false;
   m_Renderer->BeginFrame(scene, commandList, inFlightIndex);
   m_Renderer->Render(scene, FrameBounds(*bounds), commandList, m_SceneColor.GetRenderTarget(), m_SceneDepth.GetRenderTarget());
   commandList.TransitionTexture(m_SceneColor, TextureState::ColorAttachment, TextureState::ShaderResource);
   Blit(commandList, m_SceneColorSet, cellIndex, s_SceneSize, s_SceneSize, true);
}


void
AssetThumbnails::Blit(CommandList& commandList, const DescriptorSet& imageSet, const std::size_t cellIndex, const uint32_t imageWidth, const uint32_t imageHeight, const bool isAlphaKept) {
   const float aspect = static_cast<float>(imageWidth) / static_cast<float>(std::max(imageHeight, 1u));
   const float scaleX = aspect >= 1.0f ? 1.0f : aspect;
   const float scaleY = aspect >= 1.0f ? 1.0f / aspect : 1.0f;
   const BlitConstants constants = {
      .offset = {(1.0f - scaleX) * 0.5f, (1.0f - scaleY) * 0.5f},
      .scale = {scaleX, scaleY},
      .isAlphaKept = isAlphaKept ? 1.0f : 0.0f,
   };
   const uint32_t x = static_cast<uint32_t>(cellIndex % s_CellsPerRow) * CellSize;
   const uint32_t y = static_cast<uint32_t>(cellIndex / s_CellsPerRow) * CellSize;

   commandList.TransitionTexture(m_Atlas, TextureState::ShaderResource, TextureState::ColorAttachment);
   const RenderTarget target = m_Atlas.GetRenderTarget();
   commandList.BeginRendering({.colorTarget = &target});
   commandList.SetViewport({.x = static_cast<float>(x), .y = static_cast<float>(y), .width = static_cast<float>(CellSize), .height = static_cast<float>(CellSize)});
   commandList.SetScissor({.x = static_cast<int32_t>(x), .y = static_cast<int32_t>(y), .width = CellSize, .height = CellSize});
   commandList.BindPipeline(m_BlitPipeline);
   commandList.BindDescriptorSet(s_ImageSetIndex, imageSet);
   commandList.PushConstants(constants);
   commandList.Draw(3);
   commandList.EndRendering();
   commandList.TransitionTexture(m_Atlas, TextureState::ColorAttachment, TextureState::ShaderResource);
}


AssetThumbnails::Thumbnail
AssetThumbnails::GetThumbnail(const std::size_t cellIndex) const {
   constexpr float cellUv = static_cast<float>(CellSize) / static_cast<float>(s_AtlasSize);
   const float u = static_cast<float>(cellIndex % s_CellsPerRow) * cellUv;
   const float v = static_cast<float>(cellIndex / s_CellsPerRow) * cellUv;
   return Thumbnail{.texture = m_AtlasImage.GetId(), .uv0 = {u, v}, .uv1 = {u + cellUv, v + cellUv}};
}

}
