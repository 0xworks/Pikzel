#include "PikzelEd/SelectionOutline.h"
#include "Pikzel/Renderer/CommandList.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/SceneRenderer.h"
#include "Pikzel/Renderer/Shader.h"

namespace Pikzel {

namespace {

// Matches OutlineConstants in SelectionOutline.slang.
struct OutlineConstants {
   float color[4];
   float width;
};
static_assert(sizeof(OutlineConstants) == 20, "OutlineConstants must match the shader's layout");

constexpr uint32_t s_MaskSetIndex = 0;
constexpr uint32_t s_MaskRange = 0;


Pipeline CreatePipeline(GraphicsDevice& device, const Format colorFormat) {
   const Shader vertexShader(device, "SelectionOutline", "VertexMain");
   const Shader fragmentShader(device, "SelectionOutline", "FragmentMain");
   return Pipeline(
      device,
      {
         .vertexShader = &vertexShader,
         .fragmentShader = &fragmentShader,
         .descriptorSets = {
            {.registerSpace = 1, .ranges = {{.type = DescriptorType::Texture, .baseRegister = 0}}},
         },
         .pushConstantsSize = sizeof(OutlineConstants),
         .cullMode = CullMode::None,
         .blendMode = BlendMode::Alpha,
         .colorFormat = colorFormat,
      }
   );
}


Texture CreateMask(GraphicsDevice& device, const uint32_t width, const uint32_t height) {
   return Texture(device, {.width = width, .height = height, .format = SceneRenderer::EntityIdFormat, .usage = TextureUsage::ColorAttachment | TextureUsage::ShaderResource});
}

}


SelectionOutline::SelectionOutline(GraphicsDevice& device, const Format colorFormat, const uint32_t width, const uint32_t height)
: m_Device(device)
, m_Pipeline(CreatePipeline(device, colorFormat))
, m_Mask(CreateMask(device, width, height))
, m_MaskSet(device, m_Pipeline, s_MaskSetIndex) {
   m_MaskSet.SetTexture(s_MaskRange, m_Mask);
}


void SelectionOutline::Resize(const uint32_t width, const uint32_t height) {
   m_Mask = CreateMask(m_Device, width, height);
   m_MaskSet.SetTexture(s_MaskRange, m_Mask);
   m_IsMaskNew = true;
}


void SelectionOutline::Render(SceneRenderer& sceneRenderer, const Scene& scene, const SceneView& view, const std::span<const Entity> entities, CommandList& commandList, const RenderTarget& colorTarget, const RenderTarget& depthTarget, const Color& color, const float outlineWidth, const uint32_t inFlightIndex) {
   commandList.TransitionTexture(m_Mask, m_IsMaskNew ? TextureState::Undefined : TextureState::ShaderResource, TextureState::ColorAttachment);
   m_IsMaskNew = false;
   sceneRenderer.RenderEntityMask(scene, view, commandList, m_Mask.GetRenderTarget(), depthTarget, entities, inFlightIndex);
   commandList.TransitionTexture(m_Mask, TextureState::ColorAttachment, TextureState::ShaderResource);

   const OutlineConstants constants = {.color = {color.r, color.g, color.b, color.a}, .width = outlineWidth};
   commandList.BeginRendering({.colorTarget = &colorTarget});
   commandList.BindPipeline(m_Pipeline);
   commandList.BindDescriptorSet(s_MaskSetIndex, m_MaskSet);
   commandList.PushConstants(constants);
   commandList.Draw(3);
   commandList.EndRendering();
}

}
