#pragma once

#include "Pikzel/Renderer/Color.h"
#include "Pikzel/Renderer/DescriptorSet.h"
#include "Pikzel/Renderer/Format.h"
#include "Pikzel/Renderer/Pipeline.h"
#include "Pikzel/Renderer/Texture.h"
#include "Pikzel/Scene/Entity.h"

#include <cstdint>
#include <span>

namespace Pikzel {

class CommandList;
class GraphicsDevice;
class Scene;
class SceneRenderer;
struct SceneView;

// Outlines the selected entities in the viewport, so it is clear what is selected and where
// its edges are, even where it is hidden behind something else.
//
// Two passes:
//  1. The scene renderer draws the selected entities' meshes into a mask
//     (SceneRenderer::RenderEntityMask), with nothing else in the way.
//  2. A fullscreen pass over the viewport's image (SelectionOutline.slang) colors the pixels
//     just outside the mask.
//
// The usual alternative uses the stencil buffer: draw the selection marking its pixels in
// stencil, then draw it again, slightly enlarged, only where the stencil is unmarked. That
// needs no extra texture, but enlarging meshes along their normals gives uneven outlines on
// hard edges and thin parts, and the renderer has no stencil support. The mask gives an
// outline of even width in screen space, whatever the mesh.
class SelectionOutline {
public:
   // colorFormat is the format of the image the outline is drawn over; width and height its
   // size.
   SelectionOutline(GraphicsDevice& device, Format colorFormat, uint32_t width, uint32_t height);

   // Recreates the mask at a new size. The old mask must not be in use by the GPU.
   void Resize(uint32_t width, uint32_t height);

   // Records outlining entities over colorTarget, which must be in the ColorAttachment state,
   // and is left in it. depthTarget must be in the DepthAttachment state; it is cleared and
   // drawn into, and is left in that state. outlineWidth is in pixels of the target.
   void Render(SceneRenderer& sceneRenderer, const Scene& scene, const SceneView& view, std::span<const Entity> entities, CommandList& commandList, const RenderTarget& colorTarget, const RenderTarget& depthTarget, const Color& color, float outlineWidth, uint32_t inFlightIndex);

private:
   GraphicsDevice& m_Device;
   Pipeline m_Pipeline;
   Texture m_Mask;
   // Holds the mask. Rewritten only when the mask is recreated, which happens with the GPU
   // idle, so one set serves every frame in flight.
   DescriptorSet m_MaskSet;
   // The mask has not been used since it was created, so its first transition comes from the
   // Undefined state. Otherwise it was left in ShaderResource.
   bool m_IsMaskNew = true;
};

}
