#pragma once

#include "PikzelImGui/Widgets.h"

#include "Pikzel/Core/EulerAngles.h"
#include "Pikzel/Core/Guid.h"

#include <rtm/quatf.h>

#include <array>
#include <optional>
#include <string>
#include <string_view>

// Widgets for described fields (see Pikzel/Core/Reflection.h): one property row for a field of
// any struct, chosen by the field's FieldType and hints.
//
// This is what lets a tool edit structs it has never heard of. The editor's properties panel
// draws components with it, and the graph editor draws node properties and inline pin values
// with it, so a Float edits the same way wherever it appears.
namespace Pikzel {

class AssetDatabase;
struct FieldDescription;

// The ImGui format string for a float value: three decimals, then the unit if it has one, as
// float fields are shown.
std::string MakeFloatFormat(std::string_view unit);
// The same for any printf format of a number: MakeNumberFormat("%d", "m") is "%d m".
std::string MakeNumberFormat(std::string_view number, std::string_view unit);

// Edits a rotation as three Euler angles, in degrees.
//
// The angles shown are kept between frames rather than worked out from the quaternion every
// frame. Because several sets of angles describe the same rotation, converting the edited
// angles to a quaternion and back can give a different set: drag Y past 90 degrees and X and
// Z would jump by 180. So the angles are only worked out afresh when the rotation was changed
// by something other than this editor, staying close to those shown before, or when a different
// rotation is shown.
//
// One RotationEditor can serve any number of rotations, as only one is edited at a time: it
// remembers the last one it edited. Keep it alive for as long as the user interface that uses
// it, typically as a member of a panel.
class RotationEditor {
public:
   EditResult Edit(const char* label, rtm::quatf& rotation);
   // The angles alone, for a row the caller started (see Widgets::Row).
   EditResult EditValue(rtm::quatf& rotation);

   // The last edit made, for making it to other rotations too. Nothing if there has been none.
   const std::optional<EulerAngleEdit>& GetLastEdit() const {
      return m_LastEdit;
   }

private:
   // Which quaternion was last edited (by address, and by the ImGui id of its row, as copies being
   // edited can share an address), its value (x, y, z, w) when last shown, and its angles. The value
   // is kept as plain floats: it is only compared, and rtm::quatf's SIMD alignment would pad the
   // editor for nothing.
   const rtm::quatf* m_Source = nullptr;
   unsigned int m_Row = 0;
   std::array<float, 4> m_Rotation = {0.0f, 0.0f, 0.0f, 1.0f};
   std::array<float, 3> m_Degrees = {};
   std::optional<EulerAngleEdit> m_LastEdit;
};

// Draws one property row, inside a PropertyTable, for the field of object (an instance of the
// struct the field belongs to), and edits the field in place. Fields that are not editable are
// drawn disabled, or as plain text where there is no widget to disable.
//
// rotations edits Quaternion fields. assets names the assets that Guid fields with
// FieldHint::Asset refer to; with none, they are shown by id. With assets, an editable asset
// field takes an asset dragged onto it (see AssetDragDrop.h), and is cleared from its context
// menu.
EditResult DrawField(const FieldDescription& field, void* object, RotationEditor& rotations, const AssetDatabase* assets = nullptr);

// The value of an asset reference, for a row the caller started (see Widgets::Row), as DrawField
// draws a field that names the type of asset it wants: a combo box of the project's assets of
// assetType (as GetAssetTypeName names it), by name, which also takes one of them dropped on it.
// For asset references that are not fields of a component, such as a script's Prefab fields.
// Its width is the caller's (ImGui::SetNextItemWidth), so that a row can leave room for a
// button after it.
EditResult AssetComboValue(Guid& id, std::string_view assetType, const AssetDatabase& assets);

}
