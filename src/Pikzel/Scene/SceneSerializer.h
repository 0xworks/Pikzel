#pragma once

#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Scene/Scene.h"

#include <filesystem>
#include <string>
#include <string_view>

// Saving scenes to, and loading them from, scene files.
//
// A scene file is JSON, in a format the engine defines, not a dump of the ECS's storage:
//
//    {
//       "format": "Pikzel Scene",
//       "version": 1,
//       "entities": [
//          {
//             "id": "5c3e0f6a9b2d4e71",
//             "parent": "0d9a4f2b6c1e8a35",
//             "components": {
//                "Name": {"value": "Lamp"},
//                "Transform": {"translation": [0, 2, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1]},
//                "Light": {"type": "Point", "color": [1, 0.9, 0.8], "intensity": 800}
//             }
//          }
//       ]
//    }
//
// Entities are a flat list, each naming its parent by Id, rather than nested inside their
// parents: reparenting an entity then changes one line of the file, not the indentation of a
// whole subtree, and components refer to other entities by the same Ids (see
// EntityReferences.h). Parents are written before their children, and children in sibling order, which
// loading preserves. Root entities are written in order of Id, so saving the same scene twice
// gives the same file. See docs/SceneSerialization.md for the design.
//
// What is saved: every entity's Id and parent, and every component whose type is in the
// ComponentRegistry passed in, with the fields its description marks as saved (see
// ComponentRegistry.h and SceneComponents.cpp). The serializer itself knows no component
// types: it writes each field according to its FieldType. Components of unregistered types
// are not saved. WorldTransform is derived, and recomputed after loading. A MeshInstance's
// Source is saved and its Mesh handle is not: it means nothing outside the run that uploaded
// the mesh.
namespace Pikzel {

class ComponentRegistry;

// The extension scene files are saved with, SceneFileExtension, is declared with SceneAsset (see
// Asset/AssetTypes.h), since it is also what makes a file a scene source to the asset database.
// Loading does not require it.

// Writes scene as the text of a scene file.
//
// Path fields, such as mesh source paths, are written relative to baseDirectory (normally
// the directory the scene file is saved in), so a project's scenes and models can be moved
// together. A path that cannot be made relative, such as one on another drive, is written as
// it is. Paths are written with forward slashes on every platform.
std::string SerializeScene(const Scene& scene, const ComponentRegistry& registry, const std::filesystem::path& baseDirectory);

// Creates a scene from the text of a scene file, with world transforms already computed.
// Relative paths are taken to be relative to baseDirectory. Mesh handles are left null, for
// the application to resolve (see MeshInstance).
//
// Throws std::runtime_error if the text is not a valid scene file: not JSON, the wrong
// format or a newer version, a missing or malformed Id, an Id used twice, a parent that does
// not exist or that would make the hierarchy a cycle, a component with a value of the wrong
// type, or a component missing a required field. Unknown components and fields are skipped with a warning, so files written by
// newer versions of the engine still load as far as possible.
Scene DeserializeScene(std::string_view text, const ComponentRegistry& registry, const std::filesystem::path& baseDirectory);

// Saves scene to the file at path, replacing any file there. Throws std::runtime_error if
// the file cannot be written; an existing file is then left unchanged.
void SaveScene(const Scene& scene, const ComponentRegistry& registry, const std::filesystem::path& path);

// Loads the scene file at path. Throws std::runtime_error, naming the file, if it cannot be
// read or is not a valid scene file.
Scene LoadScene(const std::filesystem::path& path, const ComponentRegistry& registry);

}
