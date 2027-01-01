#pragma once

#include <optional>
#include <string>
#include <string_view>

// Describing what files can hold: components, graph node types and graph kinds, from the registries
// the engine reads files with, materials, and the project's script classes. It is the tool's own reference,
// which cannot be out of date.
namespace Pikzel {

class ComponentRegistry;
class NodeRegistry;
struct ContentLookup;

// The names of everything there is to describe, by kind. Script classes only if lookup is not null.
std::string ListDescribed(const ComponentRegistry& components, const NodeRegistry& nodes, const ContentLookup* lookup);

// The component, node type, graph kind or script class called name, or "material", as a line of JSON: its fields,
// with their types, defaults and limits, and a node's pins. Nothing if there is none.
std::optional<std::string> Describe(std::string_view name, const ComponentRegistry& components, const NodeRegistry& nodes, const ContentLookup* lookup);

}
