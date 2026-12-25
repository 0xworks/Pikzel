#include "PikzelEd/EntityCommands.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Scene/EntityReferences.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelEd/EditorContext.h"
#include "PikzelEd/EntityClipboard.h"
#include "PikzelEd/EntityEdits.h"

#include <algorithm>
#include <cstddef>
#include <format>
#include <span>
#include <vector>

namespace Pikzel {

namespace {

// Something to tell the user if entities just pasted, or their descendants, refer to entities that
// are not in the scene, as they do when what they referred to was left behind in another scene, or
// has been deleted. Each such reference is logged, to be found and set again.
std::string
DescribeMissingReferences(const EditorContext& context, const std::span<const Entity> pasted) {
   const Scene& scene = context.scene;
   std::size_t count = 0;
   for (const UnresolvedEntityReference& reference : FindUnresolvedEntityReferences(scene, context.components)) {
      const bool isPasted = std::ranges::any_of(pasted, [&](const Entity root) {
         return root == reference.entity || scene.IsAncestorOf(root, reference.entity);
      });
      if (isPasted) {
         PKZL_LOG_WARN("{} of pasted entity {} refers to entity {}, which is not in this scene", reference.component, GetEntityLabel(scene, reference.entity), reference.target);
         ++count;
      }
   }
   if (count == 0) {
      return {};
   }
   return count == 1 ? "What was pasted refers to an entity that is not here (see the log)" : std::format("What was pasted has {} references to entities that are not here (see the log)", count);
}

}


bool
HasEntityCommandTarget(const EditorContext& context, const EntityCommand command) {
   switch (command) {
      case EntityCommand::None:
         return false;
      case EntityCommand::Paste:
         return !context.clipboard.subtrees.empty();
      case EntityCommand::Cut:
      case EntityCommand::Copy:
      case EntityCommand::Duplicate:
      case EntityCommand::Delete:
         return !context.selection.IsEmpty();
   }
   return false;
}


std::string_view
GetEntityCommandRefusal(const EditorContext& context, const EntityCommand command) {
   if (!HasEntityCommandTarget(context, command)) {
      return {};
   }
   switch (command) {
      case EntityCommand::None:
      case EntityCommand::Copy:
         return {};
      case EntityCommand::Paste:
         return GetPasteRefusal(context);
      case EntityCommand::Cut:
      case EntityCommand::Duplicate:
      case EntityCommand::Delete:
         return GetRootRefusal(context, context.selection.GetEntities());
   }
   return {};
}


std::string
RunEntityCommand(EditorContext& context, const EntityCommand command) {
   if (!HasEntityCommandTarget(context, command)) {
      return {};
   }
   if (const std::string_view refusal = GetEntityCommandRefusal(context, command); !refusal.empty()) {
      return std::string(refusal);
   }
   switch (command) {
      case EntityCommand::None:
         break;
      case EntityCommand::Cut:
         CutEntities(context, context.selection.GetEntities());
         break;
      case EntityCommand::Copy:
         CopyEntities(context, context.selection.GetEntities());
         break;
      case EntityCommand::Paste:
         return DescribeMissingReferences(context, PasteEntities(context));
      case EntityCommand::Duplicate:
         DuplicateEntities(context, context.selection.GetEntities());
         break;
      case EntityCommand::Delete:
         DeleteEntities(context, context.selection.GetEntities());
         break;
   }
   return {};
}

}
