#pragma once

#include "Pikzel/Renderer/Color.h"
#include "Pikzel/Renderer/Format.h"
#include "Pikzel/Renderer/Pipeline.h"

#include <rtm/matrix3x4f.h>
#include <rtm/types.h>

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

   // The editor's grid colors, from its theme: a neutral grey made visible by opacity rather
   // than by contrast with one background, since the grid is drawn over a tone mapped scene of
   // any brightness. Every panel with a grid uses these, so the grids look the same.
   static Colors GetThemeColors();

   // colorFormat and depthFormat are the formats of the image the grid is drawn over and its
   // depth buffer.
   ViewportGrid(GraphicsDevice& device, Format colorFormat, Format depthFormat);

   // Records drawing the grid over colorTarget, which must be in the ColorAttachment state,
   // tested against depthTarget, which must be in the DepthAttachment state and hold the
   // scene's depth. Both are left in their states.
   //
   // placement is where the grid lies: the transform from the grid's own space, in which its
   // lines are drawn on the plane y = 0, to the world's. Identity lays it on the world's ground,
   // as the viewport does. The clip viewer moves it to show root motion with the character kept
   // still (see ClipViewerPanel).
   void Render(const SceneView& view, CommandList& commandList, const RenderTarget& colorTarget, const RenderTarget& depthTarget, const Colors& colors, const rtm::matrix3x4f& placement = rtm::matrix_identity());

private:
   Pipeline m_Pipeline;
};

}
