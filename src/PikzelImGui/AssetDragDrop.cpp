#include "PikzelImGui/AssetDragDrop.h"
#include "Pikzel/Asset/AssetDatabase.h"

#include <imgui.h>

#include <cstring>

namespace Pikzel {

// A drop the target cannot take, an asset of another type or one that no longer exists, is
// claimed without highlighting and shows a "not allowed" cursor, as an entity dropped
// somewhere it cannot go does in the hierarchy.
std::optional<AssetId>
AcceptAssetDrop(const AssetDatabase& database, const std::optional<AssetType> type) {
   const ImGuiPayload* peek = ImGui::AcceptDragDropPayload(AssetPayloadType, ImGuiDragDropFlags_AcceptPeekOnly);
   if (peek == nullptr) {
      return {};
   }
   AssetId id;
   std::memcpy(&id, peek->Data, sizeof(id));
   const AssetInfo* asset = database.FindAsset(id);
   if (asset == nullptr || (type && asset->type != *type)) {
      ImGui::AcceptDragDropPayload(AssetPayloadType, ImGuiDragDropFlags_AcceptNoDrawDefaultRect);
      ImGui::SetMouseCursor(ImGuiMouseCursor_NotAllowed);
      return {};
   }
   const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(AssetPayloadType);
   if (payload != nullptr && payload->IsDelivery()) {
      return id;
   }
   return {};
}

}
