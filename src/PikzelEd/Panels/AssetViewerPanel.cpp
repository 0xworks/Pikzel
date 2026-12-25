#include "PikzelEd/Panels/AssetViewerPanel.h"
#include "Pikzel/Animation/Skeleton.h"
#include "Pikzel/Asset/AssetFile.h"
#include "Pikzel/Asset/Image.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Renderer/GpuAssets.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "PikzelAssetPipeline/AssetDatabase.h"
#include "PikzelEd/AssetPreviewScene.h"
#include "PikzelImGui/DuotoneIcons.h"
#include "PikzelImGui/Icons.h"
#include "PikzelImGui/LogicalPixels.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Theme.h"
#include "PikzelImGui/Widgets.h"

#include <rtm/vector4f.h>

#include <algorithm>
#include <cmath>
#include <exception>
#include <format>
#include <utility>

namespace Pikzel {

namespace {

// A panorama is rarely calibrated: its sky's brightness is set by the sky light's Intensity,
// whose default suits a sunlit scene (see SkyLight). Without the sun, a camera metered for it
// shows the sky too dark, so environments start a little brighter.
constexpr float s_EnvironmentEv100 = 13.0f;


std::string_view
GetImageFormatName(const ImageFormat format) {
   switch (format) {
      case ImageFormat::RGBA8:
         return "RGBA8";
      case ImageFormat::BC1:
         return "BC1 (RGB, 4 bits a texel)";
      case ImageFormat::BC3:
         return "BC3 (RGBA, 8 bits a texel)";
      case ImageFormat::BC4:
         return "BC4 (one channel)";
      case ImageFormat::BC5:
         return "BC5 (two channels)";
      case ImageFormat::BC7:
         return "BC7 (RGBA, 8 bits a texel)";
   }
   return "Unknown";
}


std::string
FormatBytes(const std::size_t bytes) {
   if (bytes >= 1024 * 1024) {
      return std::format("{:.1f} MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
   }
   return std::format("{:.1f} KB", static_cast<double>(bytes) / 1024.0);
}


std::string
FormatSize(const BoundingBox& bounds) {
   const rtm::vector4f size = rtm::vector_sub(bounds.max, bounds.min);
   const float x = rtm::vector_get_x(size);
   const float y = rtm::vector_get_y(size);
   const float z = rtm::vector_get_z(size);
   return std::format("{:.3g} x {:.3g} x {:.3g}", x, y, z);
}

}


AssetViewerPanel::AssetViewerPanel(GraphicsDevice& device, const ImGuiRenderer& imGuiRenderer, AssetManager& assets, const AssetDatabase& database, const uint32_t framesInFlight)
: Panel("Asset Viewer", PKZL_ICON_EYE)
, m_Device(device)
, m_ImGuiRenderer(imGuiRenderer)
, m_Database(database)
, m_Preview(device, imGuiRenderer, assets, framesInFlight) {
   // Opened by choosing something to view.
   SetOpenByDefault(false);
}


// The texture may still be in use by frames in flight.
AssetViewerPanel::~AssetViewerPanel() {
   m_Device.WaitIdle();
}


bool
AssetViewerPanel::CanView(const AssetType type) {
   return type == AssetType::Texture || type == AssetType::Mesh || type == AssetType::Model || type == AssetType::Skeleton || type == AssetType::Environment;
}


bool
AssetViewerPanel::IsTexture() const {
   return m_Type == AssetType::Texture;
}


// The grid is the ground things stand on, which a mesh, model or skeleton does, as imported. An
// environment's sphere floats in its sky, and the grid would only hide the sky's horizon.
bool
AssetViewerPanel::IsGridAvailable() const {
   return m_Type == AssetType::Mesh || m_Type == AssetType::Model || m_Type == AssetType::Skeleton;
}


void
AssetViewerPanel::Open(const AssetId id, const AssetType type) {
   if (id != m_Id) {
      m_Id = id;
      m_Type = type;
      m_IsSkeletonShown = type == AssetType::Skeleton;
      m_Preview.SetExposure(type == AssetType::Environment ? s_EnvironmentEv100 : GetPreviewEv100());
      m_Preview.SetGridAvailable(IsGridAvailable());
      m_IsFitRequested = true;
      Load();
   }
   SetOpen(true);
   ImGui::SetWindowFocus(GetTitle().c_str());
}


void
AssetViewerPanel::InvalidateAssets(const std::span<const AssetId> ids) {
   m_Preview.InvalidateAssets(ids);
   // A model's meshes and skeletons are recompiled with it, so the shown asset's own id is
   // enough to tell.
   if (!m_Id.IsNull() && std::ranges::contains(ids, m_Id)) {
      m_IsReloadRequested = true;
   }
}


void
AssetViewerPanel::Load() {
   m_Error.clear();
   m_Facts.clear();
   m_Joints.clear();
   // Let go of the last asset's scene, even if this one is a texture or cannot be read.
   m_Preview.SetScene(Scene());
   const AssetInfo* asset = m_Database.FindAsset(m_Id);
   m_Name = asset != nullptr ? asset->name : std::format("{}", m_Id);
   try {
      LoadFacts();
      if (IsTexture()) {
         const TextureAsset image = ReadAssetFile<TextureAsset>(m_Database.GetCompiledDirectory(), m_Id);
         // The image ImGui draws may be in use by frames in flight.
         m_Device.WaitIdle();
         m_Texture = UploadTexture(m_Device, image);
         m_TextureWidth = image.width;
         m_TextureHeight = image.height;
         if (m_TextureImage) {
            m_TextureImage->SetTexture(*m_Texture);
         } else {
            m_TextureImage = std::make_unique<ImGuiImage>(m_ImGuiRenderer, *m_Texture);
         }
      } else {
         Scene& scene = m_Preview.GetScene();
         AddPreviewLighting(scene, m_Type == AssetType::Environment ? std::optional(m_Id) : std::nullopt, true);
         PlaceAssetInScene(scene, m_Database, m_Id, m_Type);
      }
   } catch (const std::exception& e) {
      m_Error = std::format("Cannot show {}: {}", m_Name, e.what());
   }
}


// Facts are read from the compiled files, once, rather than every frame.
void
AssetViewerPanel::LoadFacts() {
   const std::filesystem::path& compiled = m_Database.GetCompiledDirectory();
   const AssetInfo* asset = m_Database.FindAsset(m_Id);
   if (const AssetSource* source = asset != nullptr ? m_Database.FindSource(asset->sourceId) : nullptr) {
      m_Facts.push_back({"From", Filesystem::ToUtf8(source->path.generic_u8string())});
   }
   const auto assetName = [&](const AssetId id) {
      const AssetInfo* info = m_Database.FindAsset(id);
      return info != nullptr ? info->name : std::format("{}", id);
   };

   switch (m_Type) {
      case AssetType::Texture: {
         const TextureAsset texture = ReadTextureDescription(compiled, m_Id);
         m_Facts.push_back({"Size", std::format("{} x {}", texture.width, texture.height)});
         m_Facts.push_back({"Format", std::string(GetImageFormatName(texture.format))});
         m_Facts.push_back({"Color Space", texture.colorSpace == ColorSpace::Srgb ? "sRGB (color)" : "Linear (data)"});
         m_Facts.push_back({"Mips", std::format("{}", texture.mipCount)});
         m_Facts.push_back({"Memory", FormatBytes(GetImageSize(texture.format, texture.width, texture.height, texture.mipCount))});
         break;
      }
      case AssetType::Mesh: {
         const MeshAsset mesh = ReadAssetFile<MeshAsset>(compiled, m_Id);
         m_Facts.push_back({"Vertices", std::format("{}", mesh.vertices.size())});
         // Not the size of indices, which holds the levels of detail too.
         uint32_t indexCount = 0;
         for (const MeshSubmesh& submesh : mesh.submeshes) {
            indexCount += submesh.indexCount;
         }
         m_Facts.push_back({"Triangles", std::format("{}", indexCount / 3)});
         m_Facts.push_back({"Size", FormatSize(mesh.bounds)});
         if (mesh.skin) {
            m_Facts.push_back({"Skinned To", std::format("{} ({} joints)", assetName(mesh.skin->skeleton), mesh.skin->joints.size())});
         }
         for (std::size_t index = 0; index < mesh.submeshes.size(); ++index) {
            const MeshSubmesh& submesh = mesh.submeshes[index];
            m_Facts.push_back({std::format("Submesh {}", index), std::format("{} triangles, {}", submesh.indexCount / 3, submesh.material ? assetName(*submesh.material) : std::string("default material"))});
            if (!submesh.lods.empty()) {
               m_Facts.push_back({"   Levels of Detail", std::format("{}, down to {} triangles", submesh.lods.size(), submesh.lods.back().indexCount / 3)});
            }
         }
         break;
      }
      case AssetType::Model: {
         const ModelAsset model = ReadAssetFile<ModelAsset>(compiled, m_Id);
         const auto meshCount = std::ranges::count_if(model.nodes, [](const ModelNode& node) {
            return node.mesh.has_value();
         });
         const auto lightCount = std::ranges::count_if(model.nodes, [](const ModelNode& node) {
            return node.light.has_value();
         });
         m_Facts.push_back({"Nodes", std::format("{}", model.nodes.size())});
         m_Facts.push_back({"Meshes Placed", std::format("{}", meshCount)});
         m_Facts.push_back({"Lights", std::format("{}", lightCount)});
         for (const ModelSkeleton& skeleton : model.skeletons) {
            m_Facts.push_back({"Skeleton", std::format("{} ({} joints, {} clips)", assetName(skeleton.skeleton), skeleton.jointNodes.size(), skeleton.clips.size())});
         }
         break;
      }
      case AssetType::Skeleton: {
         const SkeletonAsset skeletonAsset = ReadAssetFile<SkeletonAsset>(compiled, m_Id);
         const Skeleton& skeleton = skeletonAsset.skeleton;
         m_Facts.push_back({"Joints", std::format("{}", skeleton.GetJointCount())});
         for (uint32_t joint = 0; joint < skeleton.GetJointCount(); ++joint) {
            // Parents come before their children, so a parent's depth is already known.
            const uint16_t parent = skeleton.GetParents()[joint];
            m_Joints.push_back({.name = skeleton.GetJointNames()[joint], .depth = parent == NoParent ? 0 : m_Joints[parent].depth + 1});
         }
         break;
      }
      case AssetType::Environment:
         m_Facts.push_back({"Shown As", "The sky, around a sphere it lights"});
         break;
      default:
         throw std::runtime_error("it is not something the viewer shows");
   }
}


void
AssetViewerPanel::Render(CommandList& commandList, const uint32_t inFlightIndex) {
   m_Preview.Render(commandList, inFlightIndex, {.areSkeletonsVisible = m_IsSkeletonShown});
}


// Laid out as the material editor is: details on the left and the picture on the right in a
// wide panel, the picture above the details in a tall one.
void
AssetViewerPanel::OnImGui(EditorContext&) {
   if (std::exchange(m_IsReloadRequested, false)) {
      Load();
   }
   if (m_Id.IsNull()) {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::TextWrapped("Double-click a mesh, model, skeleton, texture or environment in the asset browser to look at it here.");
      return;
   }
   ImGui::TextUnformatted(m_Name.c_str());
   ImGui::SameLine();
   ImGui::TextDisabled("%s", GetAssetTypeName(m_Type).data());
   if (!m_Error.empty()) {
      const ScopedColor color(ImGuiCol_Text, Theme::Error);
      ImGui::TextWrapped("%s", m_Error.c_str());
      return;
   }

   const auto drawPicture = [&](const ImVec2& size) {
      if (IsTexture()) {
         DrawTexture(size);
      } else {
         DrawScene(size);
      }
   };
   const ImVec2 available = ImGui::GetContentRegionAvail();
   if (available.x > available.y) {
      if (ImGui::BeginTable("Layout", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV, available)) {
         ImGui::TableSetupColumn("Details", ImGuiTableColumnFlags_WidthStretch, 0.3f);
         ImGui::TableSetupColumn("Picture", ImGuiTableColumnFlags_WidthStretch, 0.7f);
         ImGui::TableNextRow();
         ImGui::TableNextColumn();
         if (ImGui::BeginChild("Details")) {
            DrawDetails();
         }
         ImGui::EndChild();
         ImGui::TableNextColumn();
         drawPicture(ImGui::GetContentRegionAvail());
         ImGui::EndTable();
      }
   } else {
      drawPicture({available.x, std::max(std::min(available.x, available.y * 0.6f), 64_lp)});
      if (ImGui::BeginChild("Details")) {
         DrawDetails();
      }
      ImGui::EndChild();
   }
}


void
AssetViewerPanel::DrawDetails() {
   if (const PropertyTable table("Facts"); table) {
      for (const Fact& fact : m_Facts) {
         Widgets::Text(fact.label.c_str(), fact.value);
      }
   }
   if (!m_Joints.empty() && ImGui::TreeNodeEx("Joints", ImGuiTreeNodeFlags_DefaultOpen)) {
      for (const Joint& joint : m_Joints) {
         ImGui::Text("%*s%s", static_cast<int>(joint.depth * 2), "", joint.name.c_str());
      }
      ImGui::TreePop();
   }
}


void
AssetViewerPanel::DrawScene(const ImVec2& previewSize) {
   if (!m_Preview.BeginDraw(previewSize)) {
      return;
   }
   m_Preview.EndDraw(false, {}, [this] {
      if (Widgets::IconButton("##Skeleton", DuotoneIcons::Bone, "Skeleton: draw the skeletons, in their rest poses: a line for each bone, and each joint's axes.", m_IsSkeletonShown)) {
         m_IsSkeletonShown = !m_IsSkeletonShown;
      }
   });
}


// The texture is drawn at m_Zoom screen pixels per texel, with the texel m_Pan at the centre of
// the view. The wheel zooms about the texel under the cursor, so it stays under the cursor, and
// dragging moves the texture with the mouse.
void
AssetViewerPanel::DrawTexture(const ImVec2& viewSize) {
   if (!ImGui::BeginChild("Texture", viewSize, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
      ImGui::EndChild();
      return;
   }
   const ImVec2 size = ImGui::GetContentRegionAvail();
   const ImVec2 position = ImGui::GetCursorScreenPos();
   const float textureWidth = static_cast<float>(m_TextureWidth);
   const float textureHeight = static_cast<float>(m_TextureHeight);
   if (m_IsFitRequested && size.x > 0.0f && size.y > 0.0f) {
      m_IsFitRequested = false;
      m_Zoom = std::min(size.x / textureWidth, size.y / textureHeight) * 0.95f;
      m_Pan = {textureWidth * 0.5f, textureHeight * 0.5f};
   }

   ImGui::InvisibleButton("##Texture", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
   const ImGuiIO& io = ImGui::GetIO();
   const ImVec2 center(position.x + size.x * 0.5f, position.y + size.y * 0.5f);
   if (ImGui::IsItemActive()) {
      m_Pan.x -= io.MouseDelta.x / m_Zoom;
      m_Pan.y -= io.MouseDelta.y / m_Zoom;
   }
   if (ImGui::IsItemHovered() && io.MouseWheel != 0.0f) {
      const ImVec2 texelUnderMouse(m_Pan.x + (io.MousePos.x - center.x) / m_Zoom, m_Pan.y + (io.MousePos.y - center.y) / m_Zoom);
      m_Zoom = std::clamp(m_Zoom * std::pow(1.2f, io.MouseWheel), 1.0f / 64.0f, 64.0f);
      m_Pan = {texelUnderMouse.x - (io.MousePos.x - center.x) / m_Zoom, texelUnderMouse.y - (io.MousePos.y - center.y) / m_Zoom};
   }

   ImDrawList& drawList = *ImGui::GetWindowDrawList();
   drawList.AddRectFilled(position, {position.x + size.x, position.y + size.y}, ImGui::GetColorU32(Theme::Background0));
   const ImVec2 imageMin(center.x - m_Pan.x * m_Zoom, center.y - m_Pan.y * m_Zoom);
   const ImVec2 imageMax(imageMin.x + textureWidth * m_Zoom, imageMin.y + textureHeight * m_Zoom);
   drawList.PushClipRect(position, {position.x + size.x, position.y + size.y}, true);
   drawList.AddImage(m_TextureImage->GetId(), imageMin, imageMax);
   drawList.AddRect(imageMin, imageMax, ImGui::GetColorU32(Theme::Border));
   drawList.PopClipRect();

   // Scoped so the overlay's style is popped before the texture's child window ends.
   ImGui::SetCursorScreenPos({position.x + 8_lp, position.y + 8_lp});
   {
      const ScopedColor background(ImGuiCol_ChildBg, Theme::WithAlpha(Theme::Background0, 0.75f));
      const ScopedStyle overlayPadding(ImGuiStyleVar_WindowPadding, ImVec2(6_lp, 4_lp));
      const ScopedStyle rounding(ImGuiStyleVar_ChildRounding, 4_lp);
      if (ImGui::BeginChild("##Overlay", {0.0f, 0.0f}, ImGuiChildFlags_AutoResizeX | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar)) {
         const float buttonSpacing = 2_lp;
         const float groupSpacing = 12_lp;
         if (Widgets::IconButton("##Fit", DuotoneIcons::FrameCorners, "Fit: show the whole texture in the view.")) {
            m_IsFitRequested = true;
         }
         ImGui::SameLine(0.0f, buttonSpacing);
         if (Widgets::IconButton("##ActualSize", DuotoneIcons::NumberSquareOne, "Actual size: one texel to a pixel of the display.")) {
            m_Zoom = 1.0f / io.DisplayFramebufferScale.x;
         }
         ImGui::SameLine(0.0f, groupSpacing);
         ImGui::AlignTextToFramePadding();
         ImGui::TextDisabled("%.0f%%", m_Zoom * io.DisplayFramebufferScale.x * 100.0f);
      }
      ImGui::EndChild();
   }
   ImGui::EndChild();
}

}
