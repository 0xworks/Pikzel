#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

// Checking files for mistakes that loading lets pass.
//
// A game must go on running whatever its files hold, so the engine's loaders skip what they do not
// know, and keep references to things that are missing, with no more than a warning in the log. A
// misspelt field then leaves its default in place, and a wrong id a mesh that is not there: a
// mistake that shows only as something odd in the game. These functions report such things as the
// errors they are to whoever wrote the file, and find every one rather than stopping at the first.
namespace Pikzel {

class ComponentRegistry;
class NodeRegistry;
struct ContentLookup;

struct ContentProblem {
   // Warnings are likely mistakes, but the file does what it says.
   bool isError = true;
   // The part of the file, such as "'Lamp' (5c3e0f6a9b2d4e71)", or empty for all of it.
   std::string where;
   std::string message;
};

// What loading the text of a scene or prefab file would leave out, or refuse: unknown entity keys,
// components and fields, and values of the wrong type. A file with none loads and saves without
// losing anything.
std::vector<ContentProblem> FindSceneLosses(std::string_view text, const ComponentRegistry& components, const std::filesystem::path& baseDirectory);

// Those, and references to entities, assets, script classes and script fields that do not exist or
// are of the wrong type. Scripts are not checked if lookup has no script classes.
std::vector<ContentProblem> ValidateScene(std::string_view text, bool isPrefab, const ComponentRegistry& components, const ContentLookup& lookup, const std::filesystem::path& baseDirectory);

// The problems the graph editor shows, what loading the file would skip, and references to assets
// that do not exist or are of the wrong type.
std::vector<ContentProblem> ValidateGraphText(std::string_view text, const NodeRegistry& nodes, const ContentLookup& lookup, const std::filesystem::path& baseDirectory);

// Unknown fields, every value that a material cannot have, and textures that do not exist.
std::vector<ContentProblem> ValidateMaterialText(std::string_view text, const ContentLookup& lookup);

}
