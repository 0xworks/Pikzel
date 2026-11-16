#pragma once

#include "PikzelEd/Panels/Panel.h"
#include "Pikzel/Physics/CollisionLayers.h"

#include <functional>

namespace Pikzel {

// Edits the project's collision layers (see Physics/CollisionLayers.h): their names, and a
// matrix of checkboxes saying which pairs collide, laid out as a triangle since the matrix is
// symmetric.
//
// Layers are project settings, not part of the scene, so edits are not recorded for undo: each
// one is handed to the editor (the onChange given to the constructor), which saves the project's
// settings and gives the physics world the new layers. A name is handed over when its text box is
// left, rather than on every keystroke.
class CollisionLayersPanel final : public Panel {
public:
   using ChangeFunction = std::function<void(const CollisionLayers& layers)>;

   explicit CollisionLayersPanel(ChangeFunction onChange);

protected:
   void OnImGui(EditorContext& context) override;

private:
   // Draws the names. Returns whether one was committed.
   bool DrawNames(CollisionLayers& layers);
   // Draws the matrix. Returns whether a box was changed.
   static bool DrawMatrix(CollisionLayers& layers);

   ChangeFunction m_OnChange;
   // The layers as being edited, so that a name being typed is kept between frames until it is
   // committed. Taken from the project whenever nothing is being typed.
   CollisionLayers m_Editing;
   bool m_IsTyping = false;
};

}
