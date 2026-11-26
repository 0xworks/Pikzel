#include "PikzelEd/Panels/MaterialEditorPanel.h"
#include "Pikzel/Asset/AssetDatabase.h"
#include "Pikzel/Asset/AssetFile.h"
#include "Pikzel/Asset/MaterialFile.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/Profiler.h"
#include "Pikzel/Renderer/CommandList.h"
#include "Pikzel/Renderer/Exposure.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/SceneRenderer.h"
#include "Pikzel/Scene/Components/SkyLight.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/Components/MeshInstance.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "PikzelEd/Panels/ViewportPanel.h"
#include "PikzelImGui/AssetDragDrop.h"
#include "PikzelImGui/Icons.h"
#include "PikzelImGui/LogicalPixels.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Theme.h"
#include "PikzelImGui/Widgets.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <exception>
#include <format>
#include <map>
#include <ranges>
#include <string_view>

namespace Pikzel {

namespace {

// The textures start small; the first frame resizes them to the panel.
constexpr uint32_t s_InitialSize = 64;

// The preview's sun, as bright as the editor's default scene's, and exposed for it.
constexpr float s_SunIlluminance = 100'000.0f;


// A sun from above, behind the camera's left shoulder, so that the side of the shape facing the
// camera is lit, with its highlight and its shading towards the far edge in view, and a sky for
// the material to reflect.
void
AddLighting(Scene& scene) {
   const rtm::vector4f from = rtm::vector_set(0.0f, 0.0f, -1.0f);
   const rtm::vector4f to = rtm::vector_normalize3(rtm::vector_set(0.45f, -0.6f, -0.65f));
   const rtm::vector4f axis = rtm::vector_cross3(from, to);
   const float w = 1.0f + rtm::vector_dot3(from, to);
   const Entity sun = scene.CreateEntity("Sun");
   scene.Get<Transform>(sun).Rotation = rtm::quat_normalize(rtm::quat_set(rtm::vector_get_x(axis), rtm::vector_get_y(axis), rtm::vector_get_z(axis), w));
   scene.Add<Light>(sun, Light{.Type = LightType::Directional, .Color = {1.0f, 0.96f, 0.9f}, .Intensity = s_SunIlluminance});
   scene.Add<SkyLight>(scene.CreateEntity("Sky Light"));
}


// A material's texture slots, with the names the texture picker shows them by, and the color
// space each reads its texture in. These are the spaces the model importers decode each kind of
// texture in (see GltfImporter.cpp): color in sRGB, data in linear. The specular weight and fuzz
// roughness are in the alpha of an sRGB texture, whose alpha the GPU leaves linear, as is the
// opacity in the base color texture.
struct MaterialTextureSlot {
   std::optional<AssetId> MaterialAsset::* texture;
   const char* name;
   ColorSpace colorSpace;
};

constexpr std::array<MaterialTextureSlot, 17> s_MaterialTextureSlots = {{
   {&MaterialAsset::baseColorTexture, "Base Color", ColorSpace::Srgb},
   {&MaterialAsset::metalnessRoughnessTexture, "Metalness Roughness", ColorSpace::Linear},
   {&MaterialAsset::normalTexture, "Normal", ColorSpace::Linear},
   {&MaterialAsset::occlusionTexture, "Occlusion", ColorSpace::Linear},
   {&MaterialAsset::emissionColorTexture, "Emission Color", ColorSpace::Srgb},
   {&MaterialAsset::specularWeightTexture, "Specular Weight", ColorSpace::Srgb},
   {&MaterialAsset::specularColorTexture, "Specular Color", ColorSpace::Srgb},
   {&MaterialAsset::specularAnisotropyTexture, "Anisotropy", ColorSpace::Linear},
   {&MaterialAsset::transmissionWeightTexture, "Transmission Weight", ColorSpace::Linear},
   {&MaterialAsset::transmissionThicknessTexture, "Thickness", ColorSpace::Linear},
   {&MaterialAsset::coatWeightTexture, "Coat Weight", ColorSpace::Linear},
   {&MaterialAsset::coatRoughnessTexture, "Coat Roughness", ColorSpace::Linear},
   {&MaterialAsset::coatNormalTexture, "Coat Normal", ColorSpace::Linear},
   {&MaterialAsset::fuzzColorTexture, "Fuzz Color", ColorSpace::Srgb},
   {&MaterialAsset::fuzzRoughnessTexture, "Fuzz Roughness", ColorSpace::Srgb},
   {&MaterialAsset::thinFilmWeightTexture, "Thin Film Weight", ColorSpace::Linear},
   {&MaterialAsset::thinFilmThicknessTexture, "Thin Film Thickness", ColorSpace::Linear},
}};


const char*
DescribeColorSpace(const ColorSpace colorSpace) {
   return colorSpace == ColorSpace::Srgb ? "color (sRGB)" : "data (linear)";
}


// One slot a texture fills in a model's materials, and the names of the materials that put it there,
// each once, in the order the model lists them.
struct TextureUse {
   std::string_view slot;
   std::vector<std::string> materials;
};


void
AddTextureUse(std::vector<TextureUse>& uses, const std::string_view slot, const std::string& material) {
   auto use = std::ranges::find(uses, slot, &TextureUse::slot);
   if (use == uses.end()) {
      use = uses.insert(uses.end(), {.slot = slot});
   }
   if (!std::ranges::contains(use->materials, material)) {
      use->materials.push_back(material);
   }
}


// A texture's label, from its uses: "Bodymat Base Color" for one material, "Base Color: Bodymat,
// Topmat" for several, the first few named. A texture in more than one slot (rare: a slot decides
// how a texture is decoded) names the others after.
std::string
DescribeTextureUses(const std::vector<TextureUse>& uses) {
   constexpr std::size_t s_MaxNames = 3;
   const TextureUse& first = uses.front();
   std::string label;
   if (first.materials.size() == 1) {
      label = std::format("{} {}", first.materials.front(), first.slot);
   } else {
      label = std::format("{}: ", first.slot);
      for (std::size_t i = 0; i < std::min(first.materials.size(), s_MaxNames); ++i) {
         label += std::format("{}{}", i == 0 ? "" : ", ", first.materials[i]);
      }
      if (first.materials.size() > s_MaxNames) {
         label += std::format(" and {} more", first.materials.size() - s_MaxNames);
      }
   }
   for (std::size_t i = 1; i < uses.size(); ++i) {
      label += std::format("{}{}", i == 1 ? " (also " : ", ", uses[i].slot);
   }
   if (uses.size() > 1) {
      label += ")";
   }
   return label;
}


// Whether text contains search, ignoring case. Everything contains an empty search.
bool
ContainsIgnoringCase(const std::string_view text, const std::string_view search) {
   if (search.empty()) {
      return true;
   }
   const auto lower = [](const char c) {
      return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
   };
   return !std::ranges::search(text, search, {}, lower, lower).empty();
}

}


MaterialEditorPanel::MaterialEditorPanel(GraphicsDevice& device, const ImGuiRenderer& imGuiRenderer, AssetManager& assets, AssetDatabase& database, const uint32_t framesInFlight, CompileCallback onCompile)
: Panel("Material Editor", PKZL_ICON_PALETTE, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)
, m_Device(device)
, m_Assets(assets)
, m_Database(database)
, m_OnCompile(std::move(onCompile))
, m_FramesInFlight(framesInFlight)
, m_ColorTexture(device, {.width = s_InitialSize, .height = s_InitialSize, .format = ViewportPanel::ColorFormat, .usage = TextureUsage::ColorAttachment | TextureUsage::ShaderResource})
, m_DepthTexture(device, {.width = s_InitialSize, .height = s_InitialSize, .format = ViewportPanel::DepthFormat, .usage = TextureUsage::DepthAttachment})
, m_Image(imGuiRenderer, m_ColorTexture)
, m_Ev100(ComputeMeteredEv100(s_SunIlluminance)) {
   // Opened by choosing a material to edit.
   SetOpenByDefault(false);
   AddLighting(m_Scene);
   m_PreviewMaterial = GenerateGuid();
   m_Shape = m_Scene.CreateEntity("Shape");
   m_Scene.Add<MeshInstance>(m_Shape, MeshInstance{.Mesh = GetPrimitiveMeshId(m_ShapeType), .Materials = {MaterialOverride{.Material = m_PreviewMaterial}}});
   // The renderer reads world transforms, not Transforms. Nothing in the preview moves, so
   // they are worked out once; without this, the sun would shine down -Z, its unturned axis.
   m_Scene.UpdateWorldTransforms();
}


// The renderer's GPU resources may still be in use by frames in flight.
MaterialEditorPanel::~MaterialEditorPanel() {
   m_Device.WaitIdle();
}


void
MaterialEditorPanel::Open(const AssetId source) {
   if (source != m_Source) {
      Close();
      m_Source = source;
      if (!m_Renderer) {
         m_Renderer = std::make_unique<SceneRenderer>(m_Device, m_Assets, SceneRendererSettings{.colorFormat = ViewportPanel::ColorFormat, .depthFormat = ViewportPanel::DepthFormat, .framesInFlight = m_FramesInFlight});
      }
      Load();
   }
   SetOpen(true);
   ImGui::SetWindowFocus(GetTitle().c_str());
}


// A material file is read from its source, to be edited. A material compiled from a model has
// no file of its own: it is read from its compiled file, to be looked at, and is changed by
// changing the model (or copied into a file, with the asset browser's New Material From This).
void
MaterialEditorPanel::Load() {
   m_Error.clear();
   m_SavedMaterial = {};
   m_Name.clear();
   m_ModelFile.clear();
   const AssetSource* source = m_Database.FindSource(m_Source);
   const AssetInfo* asset = source == nullptr ? m_Database.FindAsset(m_Source) : nullptr;
   m_IsReadOnly = asset != nullptr;
   try {
      if (source != nullptr) {
         m_Name = Filesystem::ToUtf8(source->path.stem());
         m_SavedMaterial = LoadMaterialSource(m_Database.GetAssetsDirectory() / source->path);
      } else if (asset != nullptr) {
         m_Name = asset->name;
         if (const AssetSource* model = m_Database.FindSource(asset->sourceId)) {
            m_ModelFile = Filesystem::ToUtf8(model->path.filename());
         }
         m_SavedMaterial = ReadAssetFile<MaterialAsset>(m_Database.GetCompiledDirectory(), m_Source);
      } else {
         m_Error = "The material no longer exists.";
      }
   } catch (const std::exception& e) {
      m_Error = e.what();
   }
   m_EditedMaterial = m_SavedMaterial;
   m_History.Reset(m_EditedMaterial);
   m_EditDescription.clear();
   Preview(m_EditedMaterial);
}


void
MaterialEditorPanel::Close() {
   m_Source = {};
   m_EditedMaterial = {};
   m_SavedMaterial = {};
}


// A material compiled from a file is named after it (see AssetDatabase), so the material shown
// is too, to be the same as the one compiling it will make.
//
// The material goes to the asset manager under the preview's own id, so that the preview's
// renderer loads it from there when it has no copy yet (or has dropped its copy, as when one of
// its textures is recompiled), and to the renderer, which updates its copy in place if it has
// one. The scene's renderer never asks for that id, so the scene goes on showing the material as
// compiled.
void
MaterialEditorPanel::Preview(const MaterialAsset& material) {
   MaterialAsset named = material;
   named.name = m_Name;
   m_Assets.Add(m_PreviewMaterial, named);
   if (m_Renderer) {
      m_Renderer->ReplaceMaterial(m_PreviewMaterial, named);
   }
}


// As in the ragdoll editor (see RagdollEditorPanel::RecordEdit): once nothing is held, a copy that
// differs from the history's current step becomes a step, so a dragged slider is one step.
void
MaterialEditorPanel::RecordEdit() {
   if (ImGui::IsAnyItemActive() || m_EditedMaterial == m_History.GetCurrent()) {
      return;
   }
   std::string description = std::exchange(m_EditDescription, {});
   m_History.Record(description.empty() ? "Edit Material" : std::move(description), m_EditedMaterial);
}


void
MaterialEditorPanel::Undo() {
   if (m_History.CanUndo() && !ImGui::IsAnyItemActive()) {
      m_EditedMaterial = m_History.Undo();
      Preview(m_EditedMaterial);
   }
}


void
MaterialEditorPanel::Redo() {
   if (m_History.CanRedo() && !ImGui::IsAnyItemActive()) {
      m_EditedMaterial = m_History.Redo();
      Preview(m_EditedMaterial);
   }
}


void
MaterialEditorPanel::InvalidateAssets(const std::span<const AssetId> ids) {
   if (m_Renderer) {
      m_Renderer->InvalidateAssets(ids);
   }
   m_AreTextureChoicesStale = true;
   // The file may have been changed outside the editor. Edits not yet applied are kept.
   if (!m_Source.IsNull() && std::ranges::contains(ids, m_Source) && m_EditedMaterial == m_SavedMaterial) {
      Load();
   }
}


// Closing the panel stops editing, as opening another material does. This is not done in
// OnImGui, which is not called while the panel is closed.
void
MaterialEditorPanel::StopEditingIfClosed() {
   if (!IsOpen() && !m_Source.IsNull()) {
      Close();
   }
}


void
MaterialEditorPanel::Render(CommandList& commandList, const uint32_t inFlightIndex) {
   PKZL_PROFILE_FUNCTION();
   if (!m_IsImagePlaced || !m_Renderer) {
      return;
   }
   m_IsImagePlaced = false;

   // As the viewport renders the scene (see ViewportPanel::Render). The assets are asked for
   // every frame, as the editor asks for its scene's, so that a material or texture that was
   // recompiled or replaced is loaded again.
   m_Renderer->LoadAssets(m_Scene);
   commandList.TransitionTexture(m_ColorTexture, m_AreTexturesNew ? TextureState::Undefined : TextureState::ShaderResource, TextureState::ColorAttachment);
   commandList.TransitionTexture(m_DepthTexture, m_AreTexturesNew ? TextureState::Undefined : TextureState::DepthAttachment, TextureState::DepthAttachment);
   m_AreTexturesNew = false;
   m_Renderer->BeginFrame(m_Scene, commandList, inFlightIndex);
   m_Renderer->Render(m_Scene, GetSceneView(), commandList, m_ColorTexture.GetRenderTarget(), m_DepthTexture.GetRenderTarget());
   commandList.TransitionTexture(m_ColorTexture, TextureState::ColorAttachment, TextureState::ShaderResource);
}


SceneView
MaterialEditorPanel::GetSceneView() const {
   return {
      .viewMatrix = m_Camera.GetViewMatrix(),
      .position = m_Camera.GetPosition(),
      .forward = m_Camera.GetForward(),
      .verticalFov = m_Camera.GetVerticalFov(),
      .nearDistance = m_NearDistance,
      .ev100 = m_Ev100,
   };
}


void
MaterialEditorPanel::OnImGui(EditorContext&) {
   const auto showMessage = [](const char* message, const ImVec4& color) {
      const ScopedColor textColor(ImGuiCol_Text, color);
      ImGui::TextWrapped("%s", message);
   };
   if (m_Source.IsNull()) {
      showMessage("Double-click a material in the asset browser to edit it here (or, for a model's own materials, to look at them).", Theme::TextMuted);
      return;
   }
   if (!m_Error.empty()) {
      showMessage(m_Error.c_str(), Theme::Error);
      return;
   }

   // The material's name, and what there is to do with its edits, above the preview.
   ImGui::AlignTextToFramePadding();
   ImGui::TextUnformatted(m_Name.c_str());
   if (!m_IsReadOnly) {
      ImGui::SameLine();
      {
         const ScopedDisabled disabled(!m_History.CanUndo());
         if (ImGui::Button(PKZL_ICON_ARROW_U_UP_LEFT "##Undo")) {
            Undo();
         }
      }
      ImGui::SetItemTooltip("%s", m_History.CanUndo() ? std::format("Undo {} (Ctrl+Z)", m_History.GetUndoDescription()).c_str() : "Nothing to undo.");
      ImGui::SameLine(0.0f, 2_lp);
      {
         const ScopedDisabled disabled(!m_History.CanRedo());
         if (ImGui::Button(PKZL_ICON_ARROW_U_UP_RIGHT "##Redo")) {
            Redo();
         }
      }
      ImGui::SetItemTooltip("%s", m_History.CanRedo() ? std::format("Redo {} (Ctrl+Y)", m_History.GetRedoDescription()).c_str() : "Nothing to redo.");
   }
   if (m_IsReadOnly) {
      ImGui::SameLine();
      ImGui::TextDisabled("%s", std::format("{} Read only, from {}", PKZL_ICON_LOCK, m_ModelFile).c_str());
      ImGui::SetItemTooltip("This material is compiled from a model file, so it changes only when the model does. To edit a copy, use New Material From This on its menu in the asset browser.");
   } else if (m_EditedMaterial != m_SavedMaterial) {
      ImGui::SameLine();
      const bool isBeingCompiled = m_Database.IsCompiling(m_Source);
      {
         const ScopedDisabled disabled(isBeingCompiled);
         if (ImGui::Button(PKZL_ICON_CHECK " Apply")) {
            m_IsApplyRequested = true;
         }
      }
      ImGui::SetItemTooltip(isBeingCompiled ? "The material is being compiled. It can be applied once that is done." : "Save the material to its file, and compile it.");
      ImGui::SameLine();
      if (ImGui::Button(PKZL_ICON_ARROW_COUNTER_CLOCKWISE " Revert")) {
         m_EditedMaterial = m_SavedMaterial;
         m_EditDescription = "Revert";
         Preview(m_EditedMaterial);
      }
      ImGui::SetItemTooltip("Go back to the saved material. Undo brings the edits back.");
      ImGui::SameLine();
      const ScopedColor color(ImGuiCol_Text, Theme::Warning);
      ImGui::TextUnformatted("Not applied");
   }

   // In a panel wider than it is tall, the properties are on the left and the preview fills the
   // rest of the panel's height on the right, with a divider between them that can be dragged.
   // In one taller than it is wide, the preview is above the properties, taking at most half
   // the panel. Either way the properties scroll.
   const ImVec2 available = ImGui::GetContentRegionAvail();
   if (available.x > available.y) {
      if (ImGui::BeginTable("Layout", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV, available)) {
         ImGui::TableSetupColumn("Properties", ImGuiTableColumnFlags_WidthStretch, 0.45f);
         ImGui::TableSetupColumn("Preview", ImGuiTableColumnFlags_WidthStretch, 0.55f);
         ImGui::TableNextRow();
         ImGui::TableNextColumn();
         if (ImGui::BeginChild("Properties")) {
            const ScopedDisabled disabled(m_IsReadOnly);
            DrawProperties();
         }
         ImGui::EndChild();
         ImGui::TableNextColumn();
         DrawPreview(ImGui::GetContentRegionAvail());
         ImGui::EndTable();
      }
   } else {
      DrawPreview({available.x, std::max(std::min(available.x, available.y * 0.5f), 64_lp)});
      if (ImGui::BeginChild("Properties")) {
         const ScopedDisabled disabled(m_IsReadOnly);
         DrawProperties();
      }
      ImGui::EndChild();
   }

   if (!m_IsReadOnly) {
      RecordEdit();
      // Ahead of the editor's own shortcuts for the scene while the panel has the focus, as in the
      // graph panel.
      if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Z, ImGuiInputFlags_Repeat)) {
         Undo();
      }
      if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Y, ImGuiInputFlags_Repeat) || ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z, ImGuiInputFlags_Repeat)) {
         Redo();
      }
   }

   if (std::exchange(m_IsApplyRequested, false)) {
      Apply();
   }
}


void
MaterialEditorPanel::DrawPreview(const ImVec2& previewSize) {
   const ScopedStyle padding(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
   if (!ImGui::BeginChild("Preview", previewSize, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
      ImGui::EndChild();
      return;
   }
   const ImVec2 size = ImGui::GetContentRegionAvail();
   if (size.x >= 1.0f && size.y >= 1.0f) {
      // As in the viewport: one texel per pixel, the image placed for Render to fill.
      const ImVec2 framebufferScale = ImGui::GetIO().DisplayFramebufferScale;
      const auto width = static_cast<uint32_t>(std::lround(size.x * framebufferScale.x));
      const auto pixelHeight = static_cast<uint32_t>(std::lround(size.y * framebufferScale.y));
      if (width != m_ColorTexture.GetWidth() || pixelHeight != m_ColorTexture.GetHeight()) {
         Resize(width, pixelHeight);
      }
      // FrameSphere fits the shape to the view's height. In a preview narrower than it is tall,
      // the width is the tighter fit, so the shape is framed as if it were larger by the
      // difference. (The fit is through the tangents of the half angles; scaling the radius by
      // the aspect ratio is close enough, given the margin FrameSphere leaves.)
      if (m_IsFramingRequested && m_Renderer) {
         if (const std::optional<BoundingBox> bounds = m_Renderer->ComputeBounds(m_Scene)) {
            m_IsFramingRequested = false;
            const rtm::vector4f center = rtm::vector_mul(rtm::vector_add(bounds->min, bounds->max), 0.5f);
            const float radius = std::max(0.5f * static_cast<float>(rtm::vector_length3(rtm::vector_sub(bounds->max, bounds->min))), 1e-3f);
            m_Camera.FrameSphere(center, radius / std::min(size.x / size.y, 1.0f));
            m_NearDistance = radius * 1e-3f;
         }
      }

      const ImVec2 position = ImGui::GetCursorScreenPos();
      ImGui::GetWindowDrawList()->AddImage(m_Image.GetId(), position, {position.x + size.x, position.y + size.y});
      m_IsImagePlaced = true;

      // Left drag orbits, middle drag pans, and the wheel zooms, as in the viewport.
      ImGui::InvisibleButton("##Preview", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
      const bool isActive = ImGui::IsItemActive();
      const ImGuiIO& io = ImGui::GetIO();
      m_Camera.Update({
         .deltaX = isActive ? io.MouseDelta.x : 0.0f,
         .deltaY = isActive ? io.MouseDelta.y : 0.0f,
         .scroll = ImGui::IsItemHovered() ? io.MouseWheel : 0.0f,
         .isOrbiting = isActive && ImGui::IsMouseDown(ImGuiMouseButton_Left),
         .isPanning = isActive && ImGui::IsMouseDown(ImGuiMouseButton_Middle),
         .deltaTime = io.DeltaTime,
         .viewportHeight = size.y,
      });

      // Preview settings, floating over the top-left corner, as the viewport's.
      ImGui::SetCursorScreenPos({position.x + 8_lp, position.y + 8_lp});
      const ScopedColor background(ImGuiCol_ChildBg, Theme::WithAlpha(Theme::Background0, 0.75f));
      const ScopedStyle overlayPadding(ImGuiStyleVar_WindowPadding, ImVec2(6_lp, 4_lp));
      const ScopedStyle rounding(ImGuiStyleVar_ChildRounding, 4_lp);
      if (ImGui::BeginChild("##Overlay", {0.0f, 0.0f}, ImGuiChildFlags_AutoResizeX | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar)) {
         ImGui::SetNextItemWidth(90_lp);
         if (ImGui::BeginCombo("##Shape", GetPrimitiveName(m_ShapeType).data())) {
            for (const PrimitiveShape shape : AllPrimitiveShapes) {
               if (ImGui::Selectable(GetPrimitiveName(shape).data(), shape == m_ShapeType)) {
                  m_ShapeType = shape;
                  m_Scene.Get<MeshInstance>(m_Shape).Mesh = GetPrimitiveMeshId(shape);
                  m_IsFramingRequested = true;
               }
            }
            ImGui::EndCombo();
         }
         ImGui::SetItemTooltip("The shape the material is shown on.");
         ImGui::SameLine();
         if (ImGui::Button(PKZL_ICON_FRAME_CORNERS " Frame")) {
            m_IsFramingRequested = true;
         }
         ImGui::SetItemTooltip("Point the camera at the shape.");
         ImGui::SameLine();
         ImGui::AlignTextToFramePadding();
         ImGui::TextUnformatted("EV100");
         ImGui::SameLine();
         ImGui::SetNextItemWidth(60_lp);
         Widgets::FloatValue("##Ev100", m_Ev100, {.speed = 0.05f, .min = -6.0f, .max = 24.0f, .format = "%.1f"});
         ImGui::SetItemTooltip("The camera's exposure value at ISO 100. The preview is lit by sunlight, which about 15 suits. Higher lets in less light, so the image is darker.");
      }
      ImGui::EndChild();
   }
   ImGui::EndChild();
}


void
MaterialEditorPanel::Resize(const uint32_t width, const uint32_t height) {
   // As the viewport: the old textures may be in use by frames in flight.
   m_Device.WaitIdle();
   m_ColorTexture = Texture(m_Device, {.width = width, .height = height, .format = ViewportPanel::ColorFormat, .usage = TextureUsage::ColorAttachment | TextureUsage::ShaderResource});
   m_DepthTexture = Texture(m_Device, {.width = width, .height = height, .format = ViewportPanel::DepthFormat, .usage = TextureUsage::DepthAttachment});
   m_Image.SetTexture(m_ColorTexture);
   m_AreTexturesNew = true;
}


// The rows follow OpenPBR's parameters (see MaterialData in ModelData.h), grouped by layer as the
// specification groups them, with the engine's own settings last. Each value scales its texture,
// or stands alone without one. Where OpenPBR allows a value beyond the usual range (a specular
// weight above 1, an index of refraction outside 1 to 3), the slider keeps to the usual range,
// which typing a value with Ctrl+click can go beyond.
void
MaterialEditorPanel::DrawProperties() {
   const MaterialAsset before = m_EditedMaterial;
   MaterialAsset& material = m_EditedMaterial;
   const Widgets::FloatSettings unitRange = {.speed = 0.005f, .min = 0.0f, .max = 1.0f, .format = "%.3f"};

   ImGui::SeparatorText("Base");
   if (const PropertyTable table("Base"); table) {
      Widgets::Float("Weight", material.baseWeight, unitRange);
      ImGui::SetItemTooltip("base_weight: scales the diffuse color, and a metal's color. Darkens the surface without changing its highlights.");
      Widgets::LinearColor("Color", material.baseColor);
      ImGui::SetItemTooltip("base_color: the diffuse color of a dielectric, and the color a metal reflects head-on.");
      DrawTextureRow("Color Map", material.baseColorTexture, ColorSpace::Srgb);
      ImGui::SetItemTooltip("Multiplied by the base color. Its alpha multiplies the geometry opacity.");
      Widgets::Float("Metalness", material.baseMetalness, unitRange);
      ImGui::SetItemTooltip("base_metalness: 0 for a dielectric (plastic, wood, stone), 1 for a metal. Values between are for blending the two, as at the edge of rust.");
      Widgets::Float("Diffuse Roughness", material.baseDiffuseRoughness, unitRange);
      ImGui::SetItemTooltip("base_diffuse_roughness: 0 for smooth (Lambertian) diffuse. Higher values flatten the shading, as on clay, plaster or the moon.");
      DrawTextureRow("Metalness Roughness Map", material.metalnessRoughnessTexture, ColorSpace::Linear);
      ImGui::SetItemTooltip("Specular roughness in its green channel and metalness in its blue, multiplied by the two values.");
   }

   ImGui::SeparatorText("Specular");
   if (const PropertyTable table("Specular"); table) {
      Widgets::Float("Weight", material.specularWeight, unitRange);
      ImGui::SetItemTooltip("specular_weight: scales a dielectric's reflection head-on, and a metal's whole reflection. 0 removes the reflection.");
      DrawTextureRow("Weight Map", material.specularWeightTexture, ColorSpace::Srgb);
      ImGui::SetItemTooltip("Specular weight in its alpha channel, multiplied by the weight.");
      Widgets::LinearColor("Color", material.specularColor);
      ImGui::SetItemTooltip("specular_color: tints a dielectric's reflection, and a metal's reflection near grazing angles (its edge tint).");
      DrawTextureRow("Color Map", material.specularColorTexture, ColorSpace::Srgb);
      Widgets::Float("Roughness", material.specularRoughness, unitRange);
      ImGui::SetItemTooltip("specular_roughness: 0 for a mirror-smooth surface, 1 for a fully rough one.");
      Widgets::Float("IOR", material.specularIor, {.speed = 0.005f, .min = 1.0f, .max = 3.0f, .format = "%.3f"});
      ImGui::SetItemTooltip("specular_ior: a dielectric's index of refraction, which sets how much it reflects head-on. Water is 1.33, most dielectrics about 1.5 (4%%), diamond 2.42.");
      Widgets::Float("Anisotropy", material.specularRoughnessAnisotropy, unitRange);
      ImGui::SetItemTooltip("specular_roughness_anisotropy: stretches highlights along the tangent, as on brushed metal. 0 for none. The tangent's direction is under Geometry.");
      ImGui::BeginDisabled(material.specularRoughnessAnisotropy <= 0.0f);
      DrawTextureRow("Anisotropy Map", material.specularAnisotropyTexture, ColorSpace::Linear);
      ImGui::SetItemTooltip("KHR_materials_anisotropy's texture: the direction of the stretch in its red and green channels, relative to the tangent, and a strength in blue that multiplies the anisotropy.");
      ImGui::EndDisabled();
   }

   // The optional layers. Each is off at weight 0, so its other settings are greyed out until it
   // has a weight, and the renderer skips it (see GetMaterialFeatures).
   //
   // OpenPBR gives lengths in centimetres unless told otherwise; the engine uses metres for all of
   // them, so the depth is shown in metres (see MaterialFile.h).
   ImGui::SeparatorText("Transmission");
   if (const PropertyTable table("Transmission"); table) {
      Widgets::Float("Weight", material.transmissionWeight, unitRange);
      ImGui::SetItemTooltip("transmission_weight: how much of the surface lets light through, refracted, as glass and water do, rather than scattering it diffusely. 0 for none. Metals do not transmit.");
      ImGui::BeginDisabled(material.transmissionWeight <= 0.0f);
      DrawTextureRow("Weight Map", material.transmissionWeightTexture, ColorSpace::Linear);
      ImGui::SetItemTooltip("Transmission weight in its red channel, multiplied by the weight.");
      Widgets::LinearColor("Color", material.transmissionColor);
      ImGui::SetItemTooltip("transmission_color: with a depth of 0, a tint on the light passing through. With a depth, the color white light takes on after travelling that far inside, so thicker parts are more deeply colored.");
      Widgets::Float("Depth", material.transmissionDepth, {.speed = 0.001f, .min = 0.0f, .max = 10.0f, .format = "%.3f m", .isLogarithmic = true});
      ImGui::SetItemTooltip("transmission_depth, in metres (the OpenPBR specification uses centimetres: 1 cm is 0.01 here): the distance at which light inside has the transmission color. 0 makes the color a tint instead. Unused by thin-walled surfaces.");
      ImGui::BeginDisabled(material.isThinWalled);
      Widgets::Float("Thickness", material.transmissionThickness, {.speed = 0.001f, .min = 0.0f, .max = 10.0f, .format = "%.3f m", .isLogarithmic = true});
      ImGui::SetItemTooltip("The engine's setting, outside OpenPBR: how thick the object is, in metres in the mesh's own space, which sets how far light is bent and how much it is absorbed. 0 neither bends nor absorbs, like a thin-walled surface. Thin-walled surfaces (under Geometry) have none.");
      DrawTextureRow("Thickness Map", material.transmissionThicknessTexture, ColorSpace::Linear);
      ImGui::SetItemTooltip("Thickness in its green channel, multiplied by the thickness, as KHR_materials_volume packs it.");
      ImGui::EndDisabled();
      ImGui::EndDisabled();
   }

   ImGui::SeparatorText("Coat");
   if (const PropertyTable table("Coat"); table) {
      Widgets::Float("Weight", material.coatWeight, unitRange);
      ImGui::SetItemTooltip("coat_weight: how much of the surface a clear or tinted coat covers, such as varnish or a car's clear coat. 0 for none.");
      ImGui::BeginDisabled(material.coatWeight <= 0.0f);
      DrawTextureRow("Weight Map", material.coatWeightTexture, ColorSpace::Linear);
      ImGui::SetItemTooltip("Coat weight in its red channel, multiplied by the weight.");
      Widgets::LinearColor("Color", material.coatColor);
      ImGui::SetItemTooltip("coat_color: the color light takes on passing through the coat and back, seen head-on. Deepens towards grazing angles, where the path through the coat is longer. The coat's own reflection is not tinted.");
      Widgets::Float("Roughness", material.coatRoughness, unitRange);
      ImGui::SetItemTooltip("coat_roughness: the roughness of the coat's own surface. A rough coat also blurs the reflection of the surface below.");
      DrawTextureRow("Roughness Map", material.coatRoughnessTexture, ColorSpace::Linear);
      ImGui::SetItemTooltip("Coat roughness in its green channel, multiplied by the roughness.");
      Widgets::Float("IOR", material.coatIor, {.speed = 0.005f, .min = 1.0f, .max = 3.0f, .format = "%.3f"});
      ImGui::SetItemTooltip("coat_ior: the coat's index of refraction, which sets how much it reflects head-on (1.6 is 5%%), and how much it weakens the reflection of the surface below.");
      Widgets::Float("Darkening", material.coatDarkening, unitRange);
      ImGui::SetItemTooltip("coat_darkening: how much light bouncing inside the coat darkens and saturates the surface below, as varnish deepens the color of wood. 1 is physical; glTF and FBX imports use 0, as the tools that make them do not darken.");
      ImGui::EndDisabled();
   }

   ImGui::SeparatorText("Fuzz");
   if (const PropertyTable table("Fuzz"); table) {
      Widgets::Float("Weight", material.fuzzWeight, unitRange);
      ImGui::SetItemTooltip("fuzz_weight: how much of the surface a layer of fibres or dust covers, such as velvet or peach skin. 0 for none.");
      ImGui::BeginDisabled(material.fuzzWeight <= 0.0f);
      Widgets::LinearColor("Color", material.fuzzColor);
      ImGui::SetItemTooltip("fuzz_color: the color of the light the fuzz reflects, a sheen strongest at grazing angles.");
      DrawTextureRow("Color Map", material.fuzzColorTexture, ColorSpace::Srgb);
      ImGui::SetItemTooltip("Multiplied by the fuzz color.");
      Widgets::Float("Roughness", material.fuzzRoughness, unitRange);
      ImGui::SetItemTooltip("fuzz_roughness: low for fibres standing up, with a sharp sheen at the silhouette; high for round dust, with a broad soft glow.");
      DrawTextureRow("Roughness Map", material.fuzzRoughnessTexture, ColorSpace::Srgb);
      ImGui::SetItemTooltip("Fuzz roughness in its alpha channel, multiplied by the roughness.");
      ImGui::EndDisabled();
   }

   ImGui::SeparatorText("Emission");
   if (const PropertyTable table("Emission"); table) {
      Widgets::Float("Luminance", material.emissionLuminance, {.speed = 0.002f, .min = 0.0f, .max = 10000000.0f, .format = "%.1f cd/m\xC2\xB2", .isLogarithmic = true});
      ImGui::SetItemTooltip("emission_luminance: the light the surface gives off, in cd/m\xC2\xB2 (nits), exposed like everything else. A phone screen is about 500; display white at the default exposure (EV 15) about 39,000.");
      Widgets::LinearColor("Color", material.emissionColor, true);
      ImGui::SetItemTooltip("emission_color: multiplies the luminance.");
      DrawTextureRow("Color Map", material.emissionColorTexture, ColorSpace::Srgb);
   }

   ImGui::SeparatorText("Thin Film");
   if (const PropertyTable table("Thin Film"); table) {
      Widgets::Float("Weight", material.thinFilmWeight, unitRange);
      ImGui::SetItemTooltip("thin_film_weight: how much of the surface an iridescent film covers, such as a soap bubble, oil on water or heated metal. 0 for none.");
      ImGui::BeginDisabled(material.thinFilmWeight <= 0.0f);
      DrawTextureRow("Weight Map", material.thinFilmWeightTexture, ColorSpace::Linear);
      ImGui::SetItemTooltip("Thin film weight in its red channel, multiplied by the weight.");
      Widgets::Float("Thickness", material.thinFilmThickness, {.speed = 0.002f, .min = 0.0f, .max = 1.0f, .format = "%.3f um"});
      ImGui::SetItemTooltip("thin_film_thickness, in micrometres: which colors the film shows. Colors cycle up to about 1 um; thicker films look white.");
      DrawTextureRow("Thickness Map", material.thinFilmThicknessTexture, ColorSpace::Linear);
      ImGui::SetItemTooltip("Thickness in its green channel, from the minimum below (at 0) to the thickness (at 1), as KHR_materials_iridescence maps it.");
      ImGui::BeginDisabled(!material.thinFilmThicknessTexture);
      Widgets::Float("Minimum Thickness", material.thinFilmThicknessMin, {.speed = 0.002f, .min = 0.0f, .max = 1.0f, .format = "%.3f um"});
      ImGui::SetItemTooltip("The thickness where the thickness map is 0.");
      ImGui::EndDisabled();
      Widgets::Float("IOR", material.thinFilmIor, {.speed = 0.005f, .min = 1.0f, .max = 3.0f, .format = "%.3f"});
      ImGui::SetItemTooltip("thin_film_ior: the film's index of refraction. Soap is about 1.33.");
      ImGui::EndDisabled();
   }

   ImGui::SeparatorText("Geometry");
   if (const PropertyTable table("Geometry"); table) {
      Widgets::Float("Opacity", material.geometryOpacity, unitRange);
      ImGui::SetItemTooltip("geometry_opacity: how much of the surface is there, used as the alpha mode says. Multiplied by the base color map's alpha.");
      Widgets::Checkbox("Thin Walled", material.isThinWalled);
      ImGui::SetItemTooltip("geometry_thin_walled: the surface is a thin shell, such as a leaf, a soap bubble or a window pane modelled as one face. Light passing through is not bent, and is tinted by the transmission color rather than absorbed over a distance. Only matters for transmission.");
      DrawTextureRow("Normal Map", material.normalTexture, ColorSpace::Linear);
      ImGui::SetItemTooltip("geometry_normal, as a tangent-space normal map.");
      Widgets::Float("Normal Scale", material.normalScale, {.speed = 0.01f});
      ImGui::SetItemTooltip("Scales the normal map's bumps: 0 flattens them, and a negative scale turns them inside out.");
      ImGui::BeginDisabled(material.coatWeight <= 0.0f);
      DrawTextureRow("Coat Normal Map", material.coatNormalTexture, ColorSpace::Linear);
      ImGui::SetItemTooltip("geometry_coat_normal, as a tangent-space normal map: the coat's own bumps, so that a smooth coat can lie over a bumpy surface.");
      Widgets::Float("Coat Normal Scale", material.coatNormalScale, {.speed = 0.01f});
      ImGui::EndDisabled();
      ImGui::BeginDisabled(material.specularRoughnessAnisotropy <= 0.0f);
      Widgets::Angle("Tangent Rotation", material.tangentRotation, -180.0f, 180.0f);
      ImGui::SetItemTooltip("geometry_tangent: turns the direction anisotropy stretches highlights along, about the normal, from the mesh's tangent towards its bitangent.");
      ImGui::EndDisabled();
   }

   ImGui::SeparatorText("Grid Pattern");
   if (const PropertyTable table("Grid Pattern"); table) {
      MaterialGrid& grid = material.grid;
      Widgets::Checkbox("Enabled", grid.isEnabled);
      ImGui::SetItemTooltip("Draws a procedural grid over the base color, for blocking out levels and prototypes. It needs no texture coordinates: it is projected along the three axes.");
      ImGui::BeginDisabled(!grid.isEnabled);
      constexpr std::array<const char*, 2> spaces = {"World", "Object"};
      int space = static_cast<int>(grid.space);
      if (Widgets::Combo("Space", space, spaces)) {
         grid.space = static_cast<GridSpace>(space);
      }
      ImGui::SetItemTooltip("World: fixed in the world, so lines continue from one object to the next. Object: moves and turns with the object; cells keep their size whatever its scale.");
      const Widgets::FloatSettings length = {.speed = 0.001f, .min = 0.001f, .max = 100.0f, .format = "%.3f m", .isLogarithmic = true};
      Widgets::Float("Cell Size", grid.cellSize, length);
      Widgets::Float("Line Width", grid.lineWidth, {.speed = 0.0005f, .min = 0.0f, .max = 1.0f, .format = "%.3f m"});
      Widgets::LinearColor("Line Color", grid.lineColor);
      if (Widgets::Uint32("Subdivisions", grid.subdivisions)) {
         grid.subdivisions = std::clamp(grid.subdivisions, 1u, 1000u);
      }
      ImGui::SetItemTooltip("How many finer cells each cell is divided into along each side. 1 for no finer lines.");
      ImGui::BeginDisabled(grid.subdivisions <= 1);
      Widgets::Float("Fine Line Width", grid.secondaryLineWidth, {.speed = 0.0005f, .min = 0.0f, .max = 1.0f, .format = "%.3f m"});
      Widgets::Float("Fine Line Strength", grid.secondaryStrength, unitRange);
      ImGui::EndDisabled();
      Widgets::Float("Checker Strength", grid.checkerStrength, unitRange);
      ImGui::SetItemTooltip("How much darker alternate cells are.");
      Widgets::LinearColor("Floor Color", grid.floorColor);
      ImGui::SetItemTooltip("Multiplies the base color on surfaces facing up or down.");
      Widgets::LinearColor("Wall Color", grid.wallColor);
      ImGui::SetItemTooltip("Multiplies the base color on the other surfaces.");
      Widgets::Float("Blend Sharpness", grid.blendSharpness, {.speed = 0.1f, .min = 1.0f, .max = 64.0f, .format = "%.1f"});
      ImGui::SetItemTooltip("How sharply the pattern changes between surfaces facing different ways. Low values blend the projections across curved and sloping surfaces.");
      ImGui::EndDisabled();
   }

   ImGui::SeparatorText("Rendering");
   if (const PropertyTable table("Rendering"); table) {
      DrawTextureRow("Occlusion Map", material.occlusionTexture, ColorSpace::Linear);
      ImGui::SetItemTooltip("Ambient occlusion, in its red channel: how much of the environment's light reaches each point.");
      Widgets::Float("Occlusion Strength", material.occlusionStrength, unitRange);

      constexpr std::array<const char*, 3> alphaModes = {"Opaque", "Mask", "Blend"};
      int alphaMode = static_cast<int>(material.alphaMode);
      if (Widgets::Combo("Alpha Mode", alphaMode, alphaModes)) {
         material.alphaMode = static_cast<AlphaMode>(alphaMode);
      }
      ImGui::SetItemTooltip("How opacity is used. Opaque ignores it. Mask cuts out where it is below the cutoff, as for leaves. Blend makes the surface see-through, drawn after opaque ones, back to front.");
      ImGui::BeginDisabled(material.alphaMode != AlphaMode::Mask);
      Widgets::Float("Alpha Cutoff", material.alphaCutoff, unitRange);
      ImGui::EndDisabled();
      Widgets::Checkbox("Double Sided", material.isDoubleSided);
      ImGui::SetItemTooltip("Draws the back faces too, lit as if they faced the viewer, as for thin surfaces such as leaves and cloth.");
   }
   if (m_EditedMaterial != before) {
      Preview(m_EditedMaterial);
   }
}


void
MaterialEditorPanel::Apply() {
   const AssetSource* source = m_Database.FindSource(m_Source);
   if (source == nullptr || m_Database.IsCompiling(m_Source)) {
      return;
   }
   try {
      SaveMaterialSource(m_Database.GetAssetsDirectory() / source->path, m_EditedMaterial);
   } catch (const std::exception& e) {
      PKZL_LOG_ERROR("{}", e.what());
      return;
   }
   m_SavedMaterial = m_EditedMaterial;
   m_OnCompile(m_Source);
}


void
MaterialEditorPanel::LoadTextureChoices() {
   m_TextureChoices.clear();
   const std::filesystem::path& compiled = m_Database.GetCompiledDirectory();

   // Image files first, as textures of their own, grouped by the folder they are in. Sources are
   // ordered by path, so each folder's images come together.
   for (const AssetSource& source : m_Database.GetSources()) {
      if (source.importer != AssetImporter::Texture || source.assets.empty()) {
         continue;
      }
      const AssetInfo& asset = source.assets.front();
      TextureAsset description;
      try {
         description = ReadTextureDescription(compiled, asset.id);
      } catch (const std::exception& e) {
         PKZL_LOG_WARN("Cannot list the texture '{}': {}", asset.name, e.what());
         continue;
      }
      const std::string folder = source.path.has_parent_path() ? Filesystem::ToUtf8(source.path.parent_path().generic_u8string()) + "/" : std::string("Assets");
      if (m_TextureChoices.empty() || m_TextureChoices.back().file != folder) {
         m_TextureChoices.push_back({.file = folder});
      }
      m_TextureChoices.back().textures.push_back({
         .id = asset.id,
         .label = asset.name,
         .details = std::format("{}, {}x{}, {}", Filesystem::ToUtf8(source.path.filename()), description.width, description.height, DescribeColorSpace(description.colorSpace)),
         .colorSpace = description.colorSpace,
      });
   }

   for (const AssetSource& source : m_Database.GetSources()) {
      if (!IsModelImporter(source.importer)) {
         continue;
      }
      // What each texture is used for, by the model's own materials: for each slot it fills, the
      // names of the materials that put it there. A model may have several materials of the
      // same name (FBX files often do), which are one use as far as anyone reading the list
      // can tell, so each name is listed once.
      std::map<AssetId, std::vector<TextureUse>> uses;
      for (const AssetInfo& asset : source.assets) {
         if (asset.type != AssetType::Material) {
            continue;
         }
         try {
            const MaterialAsset material = ReadAssetFile<MaterialAsset>(compiled, asset.id);
            for (const MaterialTextureSlot& slot : s_MaterialTextureSlots) {
               if (const std::optional<AssetId>& texture = material.*slot.texture) {
                  AddTextureUse(uses[*texture], slot.name, asset.name);
               }
            }
         } catch (const std::exception& e) {
            PKZL_LOG_WARN("Cannot list the textures of '{}': {}", asset.name, e.what());
         }
      }

      TextureGroup group{.file = Filesystem::ToUtf8(source.path.filename())};
      for (const AssetInfo& asset : source.assets) {
         if (asset.type != AssetType::Texture) {
            continue;
         }
         TextureAsset description;
         try {
            description = ReadTextureDescription(compiled, asset.id);
         } catch (const std::exception& e) {
            PKZL_LOG_WARN("Cannot list the texture '{}': {}", asset.name, e.what());
            continue;
         }
         const std::vector<TextureUse>& used = uses[asset.id];
         TextureChoice choice{.id = asset.id, .label = used.empty() ? asset.name : DescribeTextureUses(used), .colorSpace = description.colorSpace};
         choice.details = std::format("{}, {}x{}, {}", asset.name, description.width, description.height, DescribeColorSpace(description.colorSpace));
         for (const TextureUse& use : used) {
            for (const std::string& material : use.materials) {
               choice.details += std::format("\n{} {}", material, use.slot);
            }
         }
         group.textures.push_back(std::move(choice));
      }
      std::ranges::sort(group.textures, {}, &TextureChoice::label);
      if (!group.textures.empty()) {
         m_TextureChoices.push_back(std::move(group));
      }
   }
}


std::pair<const MaterialEditorPanel::TextureChoice*, const MaterialEditorPanel::TextureGroup*>
MaterialEditorPanel::FindTextureChoice(const AssetId id) const {
   for (const TextureGroup& group : m_TextureChoices) {
      const auto found = std::ranges::find(group.textures, id, &TextureChoice::id);
      if (found != group.textures.end()) {
         return {&*found, &group};
      }
   }
   return {nullptr, nullptr};
}


// Textures are listed under the folder of image files or the model they come from (a model's by
// what they are for), each list closed unless it holds the current texture, as a project may
// have hundreds. Only textures in
// the slot's color space are offered: one decoded in the other space would give wrong colors or
// wrong data (a normal map read as sRGB bends every normal). The search box opens every model
// with a match. A texture dropped from the asset browser is taken too, if it is in the right space.
bool
MaterialEditorPanel::DrawTextureRow(const char* label, std::optional<AssetId>& texture, const ColorSpace colorSpace) {
   if (std::exchange(m_AreTextureChoicesStale, false)) {
      LoadTextureChoices();
   }
   const ScopedId rowId(label);
   Widgets::Row(label);
   ImGui::SetNextItemWidth(-FLT_MIN);
   const auto [current, currentGroup] = texture ? FindTextureChoice(*texture) : std::pair<const TextureChoice*, const TextureGroup*>{};
   std::string preview = "None";
   if (current != nullptr) {
      preview = std::format("{} ({})", current->label, currentGroup->file);
   } else if (texture) {
      preview = std::format("Missing {}", *texture);
   }

   bool isChanged = false;
   if (ImGui::BeginCombo("##Value", preview.c_str(), ImGuiComboFlags_HeightLarge)) {
      if (ImGui::IsWindowAppearing()) {
         m_TextureSearch.clear();
         ImGui::SetKeyboardFocusHere();
      }
      ImGui::SetNextItemWidth(-FLT_MIN);
      ImGui::InputTextWithHint("##Search", "Search", &m_TextureSearch);
      if (ImGui::Selectable("None", !texture)) {
         texture.reset();
         isChanged = true;
      }
      bool isAnyListed = false;
      for (const TextureGroup& group : m_TextureChoices) {
         const bool isFileMatch = ContainsIgnoringCase(group.file, m_TextureSearch);
         const auto isListed = [&](const TextureChoice& choice) {
            return choice.colorSpace == colorSpace && (isFileMatch || ContainsIgnoringCase(choice.details, m_TextureSearch));
         };
         if (std::ranges::none_of(group.textures, isListed)) {
            continue;
         }
         isAnyListed = true;
         const ScopedId groupId(&group);
         if (!m_TextureSearch.empty()) {
            ImGui::SetNextItemOpen(true);
         } else {
            ImGui::SetNextItemOpen(&group == currentGroup, ImGuiCond_Appearing);
         }
         if (ImGui::TreeNodeEx(group.file.c_str(), ImGuiTreeNodeFlags_SpanAvailWidth)) {
            for (const TextureChoice& choice : group.textures | std::views::filter(isListed)) {
               const ScopedId choiceId(&choice);
               if (ImGui::Selectable(choice.label.c_str(), texture == choice.id)) {
                  texture = choice.id;
                  isChanged = true;
               }
               ImGui::SetItemTooltip("%s", choice.details.c_str());
            }
            ImGui::TreePop();
         }
      }
      if (!isAnyListed) {
         ImGui::TextDisabled("No %s textures%s", DescribeColorSpace(colorSpace), m_TextureSearch.empty() ? "" : " match");
      }
      ImGui::EndCombo();
   }
   if (current != nullptr) {
      ImGui::SetItemTooltip("%s", current->details.c_str());
   }
   if (ImGui::BeginDragDropTarget()) {
      if (const std::optional<AssetId> dropped = AcceptAssetDrop(m_Database, AssetType::Texture)) {
         const TextureChoice* choice = FindTextureChoice(*dropped).first;
         if (choice != nullptr && choice->colorSpace != colorSpace) {
            PKZL_LOG_WARN("'{}' is a {} texture, but this slot needs a {} one", choice->label, DescribeColorSpace(choice->colorSpace), DescribeColorSpace(colorSpace));
         } else {
            texture = *dropped;
            isChanged = true;
         }
      }
      ImGui::EndDragDropTarget();
   }
   if (isChanged) {
      m_EditDescription = std::format("Change {}", label);
   }
   return isChanged;
}

}
