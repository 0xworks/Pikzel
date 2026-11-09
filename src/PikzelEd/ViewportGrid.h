#pragma once

#include "Pikzel/Renderer/Color.h"
#include "Pikzel/Renderer/Format.h"
#include "Pikzel/Renderer/Pipeline.h"

#include <cstdint>

namespace Pikzel {

class CommandList;
class GraphicsDevice;
class RenderTarget;
struct SceneView;

// Draws an infinite grid on the ground plane (y = 0) in the viewport, with the world's X and Z
// axes in their colors, so the scene's scale and orientation are clear at a glance.
//
// A single fullscreen pass over the viewport's image (ViewportGrid.slang) works out where each
// pixel's ray meets the plane and draws anti-aliased lines there, using Ben Golus's "pristine
// grid" technique, which keeps lines free of aliasing and moire at any distance. The pass
// writes the plane's depth for the depth test, so the scene's geometry hides the grid where it
// is in front, but does not write it to the depth buffer.
class ViewportGrid {
public:
   struct Colors {
      Color minor;
      Color major;
      Color axisX;
      Color axisZ;
   };

   // colorFormat and depthFormat are the formats of the image the grid is drawn over and its
   // depth buffer.
   ViewportGrid(GraphicsDevice& device, Format colorFormat, Format depthFormat);

   // Records drawing the grid over colorTarget, which must be in the ColorAttachment state,
   // tested against depthTarget, which must be in the DepthAttachment state and hold the
   // scene's depth. Both are left in their states.
   void Render(const SceneView& view, CommandList& commandList, const RenderTarget& colorTarget, const RenderTarget& depthTarget, const Colors& colors);

private:
   Pipeline m_Pipeline;
};

}
