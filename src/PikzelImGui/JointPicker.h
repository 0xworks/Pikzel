#pragma once

#include "PikzelImGui/Widgets.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Choosing a joint of a skeleton by name: for IK nodes and bone masks in the graph editor, and for
// the joint a Socket attaches an entity to in the editor's properties panel.
namespace Pikzel {

class Skeleton;

// A joint as a joint list shows it.
struct JointListEntry {
   std::string name;
   // How many joints are above it. Parents come before their children, so a list of joints
   // indented by depth reads as the skeleton's tree.
   uint32_t depth = 0;
};

// The skeleton's joints, parents first, for a joint list.
std::vector<JointListEntry> MakeJointList(const Skeleton& skeleton);

// The joints, for one to be chosen, in the current window or popup: as the skeleton's tree, each
// indented by its depth, or, while something is typed into the search box, the joints whose names
// contain it. "None" comes first, for fields that may be left empty. Enter chooses the first joint
// listed. search holds what is typed, and is cleared when the window appears. Returns the name
// chosen, empty for None.
std::optional<std::string> DrawJointList(std::span<const JointListEntry> joints, std::string& search, const std::string& current);

// A combo box, in the current row's value cell (see Widgets::Row), choosing joint from joints. A
// name not among them is shown as a warning, with unknownTooltip (if not empty) when hovered.
EditResult JointCombo(std::string& joint, std::span<const JointListEntry> joints, std::string& search, std::string_view unknownTooltip);

}
