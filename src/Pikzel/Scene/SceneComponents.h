#pragma once

namespace Pikzel {

class ComponentRegistry;

// Registers the scene's own components, with descriptions of their fields: Name, Transform,
// Light, Camera, MeshInstance and Environment. The descriptions decide what scene files contain, so changing a
// field's name here changes the file format (see docs/SceneSerialization.md).
void RegisterSceneComponents(ComponentRegistry& registry);

}
