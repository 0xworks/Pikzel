#pragma once

#include "Pikzel/Scene/Entity.h"

#include <imgui.h>

#include <string>
#include <vector>

namespace Pikzel {

class AssetDatabase;
class AssetManager;
class ComponentRegistry;
class PrefabLibrary;
class Scene;
class ScriptSystem;
class UndoHistory;
struct CollisionLayers;
struct ScriptClassDescription;

// What the editor's panels share: the scene being edited (or played), the current selection, the
// registry describing the component types that can be shown and edited, the undo history
// that edits are recorded in, and the project's assets: the database, to show what an asset
// id refers to, and the asset manager, to load an asset that is dropped into the scene.
//
// Panels never talk to each other directly. The hierarchy sets the selection and the
// properties panel shows it, without either knowing the other exists, so a panel can be added,
// removed or studied on its own.
// A prefab action that writes files or compiles (see Editor), which a panel asks for and the
// editor carries out between frames: making a prefab from an entity, applying an instance to its
// prefab, or opening an instance's prefab for editing.
struct PrefabRequest {
   enum class Kind {
      None,
      Create,
      Apply,
      Open,
   };
   Kind kind = Kind::None;
   // The entity to make a prefab from, or the root of the instance to apply or open.
   Entity entity;
};

struct EditorContext {
   Scene& scene;
   const ComponentRegistry& components;
   UndoHistory& history;
   const AssetDatabase& assetDatabase;
   AssetManager& assetManager;
   // The prefabs the scene's instances were last updated from (see PrefabLibrary.h).
   PrefabLibrary& prefabs;
   // The project's collision layers (see Physics/CollisionLayers.h), for showing a layer by name.
   const CollisionLayers& collisionLayers;
   // The full names of the script classes in the project's scripts, sorted, for choosing a Script
   // component's class (see Scripting/ScriptSystem.h). Empty if they have not been built.
   const std::vector<std::string>& scriptClasses;
   // The same classes, with the fields each exposes for editing (see Scripting/ScriptFields.h).
   const std::vector<ScriptClassDescription>& scriptClassDescriptions;
   // The system running the scripts, for their live values while playing; null if .NET could not
   // be started.
   ScriptSystem* scriptSystem = nullptr;
   // Null when nothing is selected. Whoever destroys an entity clears the selection if it was
   // the one selected.
   Entity selection;
   // Whether the scene is being played rather than edited (see Editor). Panels may still edit
   // it, but what they change is thrown away when play stops.
   bool isPlaying = false;
   // Whether the scene is a prefab open in the prefab editor (see PrefabEditorPanel) rather than
   // the scene being edited. A prefab cannot hold prefab instances yet (see Scene/Prefab.h), so
   // panels do not offer to make or add them.
   bool isPrefab = false;
   // Whether the game has the mouse and keyboard (see "Play mode" in Editor.h). Panels leave keys
   // alone while it does, so that W moves the character rather than switching the gizmo.
   bool isInputCaptured = false;
   // Set by a panel, carried out and cleared by the editor.
   PrefabRequest prefabRequest;
};

// The type of the drag and drop payload for an entity dragged from the hierarchy, which other
// panels may accept. The payload is the entity's Id, which, unlike its handle, cannot come to
// mean another entity while the drag is in progress.
inline constexpr const char* EntityPayloadType = "PKZL_ENTITY";

// What the panels show in place of the name of an entity with no name.
inline constexpr const char* UnnamedEntityLabel = "<unnamed entity>";

// The entity's name, or UnnamedEntityLabel, for showing in the UI.
std::string GetEntityLabel(const Scene& scene, Entity entity);

// A dockable editor window.
//
// Each panel is an ImGui window that it draws every frame, with a name, an icon (see Icons.h)
// and an open/closed state that the View menu toggles. Draw() does the parts every panel shares,
// and calls OnImGui for the contents.
//
// The window's title, shown on its tab and in the View menu, is the icon and the name. ImGui
// identifies a window by its title, unless the title holds "###", when only what follows is
// used, so the title ends in "###" and the name: the window keeps the same ID, and the same
// saved position, whatever the icon. Code that finds a panel's window by its title, such as
// ImGui::SetWindowFocus or ImGui::DockBuilderDockWindow, may use either the full title or
// "###" and the name.
class Panel {
public:
   // isPadded false removes the space between the window's edges and its contents, for
   // panels that fill themselves edge to edge, such as a viewport.
   Panel(std::string name, const char* icon, ImGuiWindowFlags windowFlags = ImGuiWindowFlags_None, bool isPadded = true);
   virtual ~Panel() = default;

   Panel(const Panel&) = delete;
   Panel& operator=(const Panel&) = delete;

   // Draws the panel's window, if it is open.
   void Draw(EditorContext& context);
   // Draws the panel's contents alone, into whatever window or child window the caller has begun,
   // for a panel embedded in another's window: the prefab editor shows its prefab with a
   // hierarchy, properties and viewport of its own (see PrefabEditorPanel). The panel's own
   // window, name and open state play no part.
   void DrawContents(EditorContext& context);

   const std::string& GetName() const;
   // The icon, the name and the window's ID (see above).
   const std::string& GetTitle() const;
   bool IsOpen() const;
   void SetOpen(bool isOpen);
   // Whether the panel is open in the default layout: when the editor first runs, and after
   // View > Reset Layout. Panels are, unless they call SetOpenByDefault(false).
   bool IsOpenByDefault() const;

protected:
   // For a panel's constructor: sets whether it is open by default, and opens or closes it
   // to match. The editor's saved settings may then reopen or close it.
   void SetOpenByDefault(bool isOpen);

   // Draws the window's contents. Called between ImGui::Begin and ImGui::End, only while the
   // window is visible.
   virtual void OnImGui(EditorContext& context) = 0;

private:
   std::string m_Name;
   std::string m_Title;
   ImGuiWindowFlags m_WindowFlags = ImGuiWindowFlags_None;
   bool m_IsPadded = true;
   bool m_IsOpen = true;
   bool m_IsOpenByDefault = true;
};

}
