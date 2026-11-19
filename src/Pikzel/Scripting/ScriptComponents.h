#pragma once

#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The components C# scripts can reach, through typed wrappers generated from the
// ComponentRegistry (see "Component access" in docs/Scripting.md).
//
// The wrappers are C# source, written by GenerateScriptComponents and compiled into
// Pikzel.Managed. Each property passes two numbers to the engine: the component's index and the
// field's, in the order the wrappers were generated in. The engine must not take those numbers on
// trust: the registry the program runs with may have changed since the wrappers were generated,
// or be a different one (a test's, a game's). So the generated code also carries a table of the
// names behind each index (ScriptComponentName), which the managed side hands over when the host
// starts, and the script system resolves those names against its own registry, once, before any
// script runs (ResolveScriptComponents). Every access then indexes the resolved table, with no
// names looked up.
//
// This is the same idea as the layout check in ScriptInterop.h: two things that must agree, kept
// in two places that cannot read each other, checked against each other at startup rather than
// trusted.
namespace Pikzel {

class ComponentRegistry;
struct ComponentDescription;
struct FieldDescription;

// A component of the generated table, by name: what the C# wrappers were generated from.
struct ScriptComponentName {
   struct Field {
      std::string name;
      // As GetScriptFieldTypeName writes it.
      std::string type;
      bool isEditable = true;
   };

   std::string name;
   std::vector<Field> fields;
};

// A component of the generated table, resolved against a registry: the description of each
// component and field, at the same indices as in the table.
struct ScriptComponentBinding {
   std::string name;
   // Null if the registry has no component of that name: the program does not use it (a test may
   // register only what it needs). No entity can have it, so scripts find it on none, and every
   // access fails, with an error.
   const ComponentDescription* component = nullptr;
   std::vector<const FieldDescription*> fields;
};

// The table the managed side sends: a JSON array of components, each {"name", "fields"}, each
// field {"name", "type", "isEditable"}. Nothing if the text is not such a table.
std::optional<std::vector<ScriptComponentName>> ParseScriptComponentTable(std::string_view json);

// The table, as JSON, for the generated code to carry: ParseScriptComponentTable reads it back.
std::string WriteScriptComponentTable(std::span<const ScriptComponentName> table);

// Resolves each component and field of the table against registry. A component the registry
// lacks is left unbound (see ScriptComponentBinding). Anything else that differs is a mismatch,
// and fails, with every difference listed: a field the component does not have, or has with
// another type, other enum values, or another editability. The C# wrappers were generated from
// a different registry, and indices into this one would reach the wrong fields.
std::expected<std::vector<ScriptComponentBinding>, std::string> ResolveScriptComponents(const ComponentRegistry& registry, std::span<const ScriptComponentName> table);

// The type of a field as scripts see it, as the table records it: the FieldType's name, with the
// hint for a Guid or an Id, which only scripts that know the hint can see ("Guid(Asset)",
// "Id(Entity)"), and the values for an enum ("Enum(Directional=0,Point=1,Spot=2)"), which the
// generated C# enum copies. Empty for a field scripts do not see: one marked not isScriptVisible,
// or of a type they cannot hold (strings, paths, maps, lists).
std::string GetScriptFieldTypeName(const FieldDescription& field);

// The table for a registry: every component with at least one field scripts see, with those
// fields, in registration order.
std::vector<ScriptComponentName> MakeScriptComponentTable(const ComponentRegistry& registry);

// The C# source of Pikzel.Managed's component wrappers for registry (Generated/Components.g.cs):
// for each component in MakeScriptComponentTable, a struct holding an Entity, with a property per
// field; an enum for each enum field; and the table itself. The same registry always gives the
// same text, byte for byte, with '\n' line endings.
std::string GenerateScriptComponents(const ComponentRegistry& registry);

}
