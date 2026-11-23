#include "PikzelEd/ViewportGrid.h"
#include "Pikzel/Renderer/Camera.h"
#include "Pikzel/Renderer/CommandList.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/SceneRenderer.h"
#include "Pikzel/Renderer/Shader.h"
#include "Pikzel/Renderer/ShaderTypes.h"
#include "Pikzel/Renderer/Texture.h"
#include "PikzelImGui/Theme.h"

#include <rtm/matrix4x4f.h>

#include <array>
#include <cstddef>

namespace Pikzel {

namespace {

// Matches GridConstants in ViewportGrid.slang.
struct GridConstants {
   Float4x4 inverseViewProjection;
   std::array<float, 4> minorColor;
   std::array<float, 4> majorColor;
   std::array<float, 4> axisXColor;
   std::array<float, 4> axisZColor;
};
static_assert(offsetof(GridConstants, minorColor) == 64);
static_assert(sizeof(GridConstants) == 128, "GridConstants must match the shader's layout, within the 128 bytes of push constants every GPU supports");


std::array<float, 4>
ToFloat4(const Color& color) {
   return {color.r, color.g, color.b, color.a};
}


Pipeline
CreatePipeline(GraphicsDevice& device, const Format colorFormat, const Format depthFormat) {
   const Shader vertexShader(device, "ViewportGrid", "VertexMain");
   const Shader fragmentShader(device, "ViewportGrid", "FragmentMain");
   return Pipeline(
      device,
      {
         .vertexShader = &vertexShader,
         .fragmentShader = &fragmentShader,
         .pushConstantsSize = sizeof(GridConstants),
         .cullMode = CullMode::None,
         .blendMode = BlendMode::Alpha,
         .colorFormat = colorFormat,
         .depthFormat = depthFormat,
         // Tested against the scene's depth, so geometry in front hides the grid, but not
         // written: the grid is an overlay, and later passes should not see it as a surface.
         .isDepthWriteEnabled = false,
      }
   );
}

}


ViewportGrid::Colors
ViewportGrid::GetThemeColors() {
   const auto color = [](const ImVec4& themeColor, const float alpha) {
      return Color::FromSrgb(themeColor.x, themeColor.y, themeColor.z, alpha);
   };
   return {
      .minor = color(Theme::GridLine, 0.25f),
      .major = color(Theme::GridLine, 0.5f),
      .axisX = color(Theme::AxisX, 0.9f),
      .axisZ = color(Theme::AxisZ, 0.9f),
   };
}


ViewportGrid::ViewportGrid(GraphicsDevice& device, const Format colorFormat, const Format depthFormat)
: m_Pipeline(CreatePipeline(device, colorFormat, depthFormat)) {
}


void
ViewportGrid::Render(const SceneView& view, CommandList& commandList, const RenderTarget& colorTarget, const RenderTarget& depthTarget, const Colors& colors, const rtm::matrix3x4f& placement) {
   // The same projection the scene renderer uses, so the grid's depths agree with the scene's.
   const float aspectRatio = static_cast<float>(colorTarget.GetWidth()) / static_cast<float>(colorTarget.GetHeight());
   const rtm::matrix4x4f projection = CreatePerspectiveMatrix(view.verticalFov, aspectRatio, view.nearDistance);
   const rtm::matrix4x4f viewProjection = rtm::matrix_mul(view.viewMatrix, projection);
   // The shader takes clip space back to the grid's own space, where the plane is y = 0: to the
   // world, then from the world into the grid. Moving the grid this way changes nothing else in
   // the shader. A pixel's depth is still where its ray meets the plane, whichever space the
   // plane is found in, as the depth is the clip-space coordinate both spaces start from.
   const rtm::matrix4x4f worldToGrid = rtm::matrix_cast(rtm::matrix_inverse(placement));

   const GridConstants constants = {
      .inverseViewProjection = ToFloat4x4(rtm::matrix_mul(rtm::matrix_inverse(viewProjection), worldToGrid)),
      .minorColor = ToFloat4(colors.minor),
      .majorColor = ToFloat4(colors.major),
      .axisXColor = ToFloat4(colors.axisX),
      .axisZColor = ToFloat4(colors.axisZ),
   };
   commandList.BeginRendering({.colorTarget = &colorTarget, .depthTarget = &depthTarget});
   commandList.BindPipeline(m_Pipeline);
   commandList.PushConstants(constants);
   commandList.Draw(3);
   commandList.EndRendering();
}

}
