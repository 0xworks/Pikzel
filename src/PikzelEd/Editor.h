#pragma once

#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/ProjectSettings.h"
#include "Pikzel/Audio/AudioDevice.h"
#include "Pikzel/Audio/Mixer.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Graph/NodeRegistry.h"
#include "Pikzel/Platform/Window.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/SceneRenderer.h"
#include "Pikzel/Renderer/SwapChain.h"
#include "Pikzel/Renderer/UiRenderer.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/EntitySnapshot.h"
#include "Pikzel/Scripting/ScriptHost.h"
#include "PikzelAssetPipeline/AssetDatabase.h"
#include "PikzelEd/Autosave.h"
#include "PikzelEd/CodeEditor.h"
#include "PikzelEd/CustomTitleBar.h"
#include "PikzelEd/EditorDocument.h"
#include "PikzelEd/EntityClipboard.h"
#include "PikzelEd/FileDialogs.h"
#include "PikzelEd/PackageJob.h"
#include "PikzelEd/Panels/Panel.h"
#include "PikzelEd/Panels/ViewportPanel.h"
#include "PikzelEd/ProjectThumbnail.h"
#include "PikzelEd/ScriptProject.h"
#include "PikzelEd/Toasts.h"
#include "PikzelEd/UndoHistory.h"
#include "PikzelImGui/ImGuiLayer.h"

#include <imgui.h>

#include <chrono>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace Pikzel {

class AssetBrowserPanel;
class AssetEditorPanel;
class AssetViewerPanel;
class BoneMaskEditorPanel;
class ClipViewerPanel;
class GraphPanel;
class MaterialEditorPanel;
class PrefabEditorPanel;
class RagdollEditorPanel;
class ScriptSystem;
class ScriptsPanel;

// How the editor was left: quitting ends the program, closing the project goes back to the
// launcher to choose another.
enum class EditorExit {
   Quit,
   CloseProject
};

struct EditorSettings {
   GraphicsApi api = GraphicsApi::Vulkan;
   // The project to work on: a directory with an Assets folder (see AssetDatabase.h).
   std::filesystem::path projectPath;
   // A scene file to open, which must be in the project's Assets folder. Without one, the
   // editor opens the project's startup scene, or starts with a new scene if it has none.
   std::filesystem::path scenePath;
};

// PikzelEd, the Pikzel editor.
//
// The editor is a client of the engine, like any game: it creates a window, a graphics device
// and a scene renderer through the engine's public interfaces, and the engine knows nothing
// about it. What it adds is the user interface, built with Dear ImGui: a main menu, and
// dockable panels (see Panel) that view and edit the scene.
//
// It works on one project (see PikzelAssetPipeline/AssetDatabase.h), and edits one scene at a time (and a
// prefab beside it, see "Documents" below), which it can save to and open from scene files (see
// Scene/SceneSerializer.h). Scenes refer to the
// project's assets by id, so only scenes in the project's Assets folder can be opened or
// saved. The project opens with its startup scene (see Asset/ProjectSettings.h). The editor compiles the project's changed sources when it starts
// and whenever its window regains focus, so a model re-exported from a modelling tool shows
// up as soon as the user switches back, and the renderer reloads the assets that changed.
// The asset browser panel adds models to the scene, and compiles sources on request.
//
// Compiling assets
// ----------------
// Compiling a large model takes seconds, so the editor compiles in the background (see
// "Compiling in the background" in PikzelAssetPipeline/AssetDatabase.h) and goes on drawing. Between frames
// it asks the database whether the imports are done, and if so commits them and reloads the
// assets that changed, as it does a script build. Compiles asked for while one runs (the window
// regaining focus, a saved graph or material, a reimport) are queued, and merged into one that
// starts once the running one is committed. While a source is being compiled, the panels do not
// let it be edited: their Apply and Save buttons wait, as its files are being read. The one
// compile that blocks is the first, when the project opens: the scene about to be opened needs
// its assets, which is what a user waits for at that point anyway. That one can be long (every
// source, the first time, after Library is deleted, or after an importer's version changes), so
// the editor goes on drawing frames while it waits, showing the compile's progress in place of
// the panels, and runs it on the frame pool as well, which has nothing else to do yet.
//
// Looking for changed sources, or starting a compile, can fail as a whole, such as when a new
// source's .meta file cannot be written. That is shown in a toast, and the editor goes on with the
// sources and compiled assets it had, trying again the next time it is asked to. Only when the
// project opens, with nothing to go on with, does failing to find its sources stop the editor.
//
// Each frame it
//  1. builds the UI: the menu bar, the dock space that fills the window, and every panel,
//     which edit the scene and record their edits in the undo history (see UndoHistory.h);
//  2. runs the scene's world for a frame (see Scene/World.h): previewing it while it is edited,
//     so that clips play but nothing moves, and simulating it while it plays;
//  3. begins a frame, renders the scene into the viewport's image, then draws the UI, viewport
//     image and all, into the window.
//
// Play mode
// ---------
// Play (Ctrl+P) runs the scene as the game would, in place: the world simulates it rather than
// previewing it, so gameplay, root motion, physics and C# scripts run, and later AI will too. The frame is the world's, the same one a game runs, so a scene behaves the same
// in the editor as out of it. Stop puts the scene back exactly as it was when Play was pressed.
// Pause freezes it, to look around or inspect it, and Step (Ctrl+Alt+P) advances it one frame.
//
// The scene is captured whole when play starts (CaptureScene) and restored in place when it
// stops (RestoreScene), rather than played on a copy: the panels, the renderer and the context
// all refer to one Scene, and restoring in place keeps the handles of entities that survived,
// so the selection stays put. Edits made while playing are allowed, to try things out, and go
// into a history of their own, which is thrown away on Stop; the editing history is set aside
// meanwhile, and comes back matching the restored scene. Saving is disabled while playing, so
// a played scene is never saved by mistake.
//
// A game may change scene while it plays (Scene.Load, see "Changing scene" in Scene/World.h), such
// as from a level's Next button. The editor then plays the other scene's file as last saved, in
// the same world, so the game goes on as it would out of the editor, while the document stays the
// scene being edited (see LoadRequestedPlayScene). Stop puts that back: the world is given a scene
// rebuilt from what was captured, rather than having the played one restored in place, since
// nothing of the played scene is left worth keeping, and the world then loads the edited scene's
// assets again, as for any scene it is given.
//
// While playing, clicking in the viewport gives the game the mouse and keyboard: the cursor is
// captured (hidden, and free to turn a camera all the way round), the editor's UI ignores the
// mouse, and keys go to the game rather than to the editor's shortcuts, except Ctrl+P and
// Ctrl+Shift+P. Alt+M gives them back, as do pausing, stopping and switching to another
// window. Until then the game sees nothing pressed (see RouteGameInput). A game whose UI asks for
// the cursor (a menu) gets it shown rather than captured, and then a click outside the viewport
// gives the input back too (see UpdateGameCursor).
//
// Scripts
// -------
// The editor hosts .NET (see Scripting/ScriptHost.h) and runs the project's C# scripts while
// playing, through a ScriptSystem in the world. It watches the project's Scripts folder (see
// ScriptProject.h and Scripting/ScriptBuilder.h), and when a file there is saved, from any
// program, builds the scripts in the background and loads the result between frames, whose
// script classes the properties panel offers for Script components. While playing, that is hot
// reload: the running scripts are replaced by the rebuilt ones, keeping their fields (see "Hot
// reload" in docs/Scripting.md). A build that fails changes nothing, and its errors are in the
// console; play does not start while the latest build has failed. If .NET cannot be started,
// the editor works without scripts.
//
// The editor shows the scripts but does not edit them: it opens them in the user's code editor
// (see CodeEditor.h), chosen in Scripts > Code Editor and saved with the editor's settings. The
// scripts panel lists them and makes new ones, the Script component's Edit Script opens its
// class, and a compiler error in the console opens its file at the error.
//
// Packaging
// ---------
// File > Package Game writes the project as a game that runs without the editor, as
// PikzelPackager does (see PikzelAssetPipeline/GamePackage.h and "Packaging" in docs/Player.md). It asks for a
// folder, and writes the package into a folder named after the game inside it, or into the folder
// itself if that holds an earlier package, so that packaging again replaces it. The package is
// made from what the editor compiles and builds anyway, once that has caught up: the request
// waits (UpdatePackaging) until the assets have been refreshed and compiled and no script build
// is running. The Release build of the scripts and the copying then run in the background
// (PackageJob). A card over the bottom of the editor shows each step as it happens, and a toast
// says where the package is once it is done. The folder is not opened: that would take the user
// out of the editor, which they can carry on using all the while. The editor starts no script
// builds while it runs, and play waits for it.
//
// Documents
// ---------
// What is being edited is a document (see EditorDocument.h): a scene with its world, undo history,
// selection and file. The scene document is always open; the prefab editor has a second, for the
// prefab open in it (see "Prefabs" below). The hierarchy, properties and viewport panels edit
// whichever document's context they are given, so the prefab editor reuses them for its own.
// Only the scene document plays. Each shortcut that edits (undo, redo, cut, copy, paste, delete,
// duplicate, save) goes to the document whose panels have the focus: the prefab editor claims them
// for its window, and the editor's global shortcuts get the rest, for the scene. The documents share
// one clipboard (see EntityClipboard.h), so entities can be copied from one to the other.
//
// Prefabs
// -------
// A prefab (see Scene/Prefab.h) is made from an entity's menu in the hierarchy, which writes it to
// Assets/Prefabs and makes the entity an instance of it, and is edited by opening it, from an
// instance, the asset browser or File > Open: it opens in the prefab editor, a panel that can be
// docked beside the viewport, so the scene stays open while the prefab is edited. Saving the
// prefab compiles it, and when a compile changes a prefab the scene's instances follow it, keeping
// what each changed. Apply makes an instance the prefab, and updates the other instances at once;
// the prefab editor, if it has that prefab open, loads it again.
//
// What an instance changed is found against the prefab as the instance last followed it, which
// the scene document's PrefabLibrary keeps: by the time a new version is compiled, the asset
// manager has only that one. So each update records the instances' overrides against the old
// version first, then loads the new one, and saving the scene records them against the version
// followed.
//
// Auto-save
// ---------
// Every couple of minutes, each document with unsaved changes (the scene, the prefab editor's
// prefab, and open graphs) is copied to a recovery file in the project's Library (see
// Autosave.h), never to its own file. A clean exit, saving, and discarding the changes all remove
// the copy, so one that is left means the editor stopped without closing normally. Opening a
// document that has a recovery file newer than its own file recovers it, as an undoable step on
// top of the file's contents, so Ctrl+Z (or, for the scene, File > Revert Scene) goes back to what
// was saved, and redoing brings the recovered changes back. When the project opens, the documents
// with recovery files open with it: with nothing asked for, the scene whose copy is newest, as
// that is what was being worked on, the prefab whose copy is newest, and every graph with one. A
// toast over the viewport (see Toasts.h) says what was recovered.
//
// Ownership follows declaration order: members are destroyed in reverse, so panels (which own
// GPU textures) go before the renderers, the renderers before the device, and the device
// before the window.
class Editor {
public:
   explicit Editor(const EditorSettings& settings);
   ~Editor();

   Editor(const Editor&) = delete;
   Editor& operator=(const Editor&) = delete;
   Editor(Editor&&) = delete;
   Editor& operator=(Editor&&) = delete;

   // Runs until the window is closed (Quit), or File > Exit or File > Close Project is chosen.
   EditorExit Run();

private:
   // A file dialog a menu item asked for (see RunFileAction).
   enum class FileAction {
      None,
      Open,
      SaveAs,
      Package,
   };

   // Something that would replace the scene or close the editor, held while the user says what
   // to do with the scene's unsaved changes (see RequestLeaveScene).
   struct LeaveSceneRequest {
      enum class Kind {
         NewScene,
         OpenScene,
         CloseProject,
         Quit,
      };
      enum class Answer {
         Waiting,
         Save,
         Discard,
      };
      Kind kind = Kind::NewScene;
      // For OpenScene, the scene to open.
      std::filesystem::path path;
      Answer answer = Answer::Waiting;
   };

   // A scene with a sun and a sky in it: what File > New gives.
   void NewScene();

   // Runs action, showing any exception in a toast rather than letting it end the program: a file
   // that fails to open or save is something to tell the user about, not a fatal error.
   template<typename Action>
   void TryFileAction(Action&& action);

   // These throw std::runtime_error on failure, including for a path outside the project's
   // Assets folder, leaving the current scene as it was. The menu shows failures in a
   // toast. Opening a prefab opens it in the prefab editor, leaving the scene open.
   void OpenScene(const std::filesystem::path& path);
   void SaveScene(const std::filesystem::path& path);
   // Saves the scene to the file it was opened from or last saved to, which it must have. If that was
   // changed outside the editor, asks what to do first (see DrawSceneFileQuestion).
   void SaveOpenScene();
   // Asks where to save the scene and saves it there. Does nothing if the dialog is cancelled.
   void SaveSceneAs();

   // Whether the scene has changed since it was opened or saved: whether its undo history is
   // at another step than the one it was saved at, or its file is gone. While playing, the edits made before play
   // started are the ones that count, as Stop undoes the rest.
   bool IsSceneModified() const;
   // The names of the documents with unsaved changes that leaving as kind says would lose: the
   // scene, and when the editor closes, the prefab editor's prefab, open graphs and
   // assets with edits not applied too.
   std::vector<std::string> GetUnsavedDocuments(LeaveSceneRequest::Kind kind) const;
   // Replaces the scene or closes the editor, as kind says, once nothing would be lost: at once
   // if nothing it would lose has unsaved changes, otherwise once the user has said to save or
   // discard them (see DrawUnsavedChangesPopup). The request runs with the file actions (see
   // RunLeaveSceneRequest). Ignored while the user is being asked about another one.
   void RequestLeaveScene(LeaveSceneRequest::Kind kind, std::filesystem::path path = {});
   void DrawUnsavedChangesPopup();
   // Runs the leave request, if the user has answered. If they said to save and something was
   // not saved (a dialog was cancelled, or saving failed), everything stays as it is.
   void RunLeaveSceneRequest();

   // Auto-save (see "Auto-save" above).
   // Called once a frame, between frames: every s_AutosaveInterval, has each document with unsaved
   // changes write its recovery file, and each without remove it. Waits while an edit is under way.
   void UpdateAutosave();
   // The scene's part of that, which waits while playing.
   void AutosaveScene();
   // Removes the scene's recovery file, if it wrote or recovered one: once it is saved, or its
   // changes are discarded, or the editor closes normally.
   void RemoveAutosave();
   // Recovers the scene being edited from its recovery file, if it has one newer than its file,
   // as an undoable step, and says so in a toast. Failures are reported, leaving the scene as it
   // was and its recovery file where it is.
   void RecoverAutosave();
   // When the project opens: opens the prefab and graphs that have recovery files, which recovers
   // them (see PrefabEditorPanel and GraphPanel).
   void RecoverOtherDocuments();
   // Makes the scene match contents as one undoable step (see EditorDocument::ReplaceContents),
   // and loads the assets it uses.
   void ReplaceSceneContents(const Scene& contents, std::string description);
   // Loads the scene's file again, as an undoable step (see ReplaceSceneContents), and counts it
   // as saved. Throws std::runtime_error if the file cannot be read.
   void RevertScene();
   // Makes the scene match loaded, read from its file, as an undoable step, and counts it as saved.
   void ReplaceSceneFromFile(Scene loaded, std::string description);
   // Looks for changes made to the scene's file outside the editor (see DocumentFile), and loads it
   // again if there are some and the scene has no unsaved edits. Not while playing, as the scene is
   // then not the one being edited.
   FileChange CheckSceneFile();
   // Asks what to do about the scene's file while SaveOpenScene waits for an answer.
   void DrawSceneFileQuestion();
   // The base directory paths in the scene are written relative to: its file's, or for a scene
   // never saved, the Assets folder.
   std::filesystem::path GetSceneBaseDirectory() const;

   // Makes the scene source with id sceneId the one the project opens with, or leaves the
   // project with none if sceneId is null, and saves the project's settings. Throws
   // std::runtime_error if they cannot be saved, leaving them as they were.
   void SetStartupScene(AssetId sceneId);
   // Turns the startup scene of a project saved before scenes had ids, a path, into the id of
   // the scene there, and saves the settings with it (see ProjectSettings::formerStartupScene).
   void ConvertFormerStartupScene();
   // Whether the scene being edited is the project's startup scene.
   bool IsStartupScene() const;

   // Makes scene the scene document's contents: clears the selection and the undo history,
   // loads its assets and frames it in the viewport.
   void SetScene(Scene scene, std::filesystem::path path);

   // Asks for the project to be looked at again for changed sources, and for them to be
   // compiled, in the background (see "Compiling assets" above).
   void CompileChangedAssets();
   // Asks for the sources with the given ids to be compiled in the background, changed or not.
   void CompileAssets(std::span<const AssetId> sourceIds);
   // Called once a frame, between frames: commits a compile whose imports are done, and reloads
   // what it changed, then starts the compile asked for meanwhile, if any.
   void UpdateAssetCompile();
   // Called once a frame, between frames: once the window has regained the focus, looks for changes
   // made outside the editor to the files of the scene and of what is open in the panels. Waits for
   // the refresh and compile asked for at the same time, and for any edit under way.
   void UpdateOpenFiles();
   // Shows why the assets could not be refreshed or compiled, unless it is what lastProblem, which
   // it updates, already says and only the window regaining the focus asked. Gives up on a package
   // waiting for them.
   void ReportAssetProblem(std::string& lastProblem, std::string problem, bool isOutsideChange);
   // Reports the sources the last refresh left out, as ReportAssetProblem does, or if there are none
   // forgets the last refresh's problem.
   void ReportSourcesWithoutId(bool isOutsideChange);
   // The compile when the project opens, which the editor waits for, drawing its progress
   // meanwhile (see "Compiling assets" above). Returns false if the window was closed first.
   // Throws std::runtime_error if the project's Assets folder cannot be read.
   bool CompileAssetsAtStartup();
   void DrawStartupCompile(std::chrono::steady_clock::duration elapsed);
   // Starts building the project's scripts in the background, if there are scripts, .NET is
   // available, and no build is running already.
   void StartScriptBuild();
   // Called once a frame, between frames: starts a build when the scripts have changed, and loads
   // the result of one that has finished (see "Scripts" above).
   void UpdateScripts();
   // Logs a finished build, and if it succeeded, loads its assembly in place of the one running.
   void FinishScriptBuild(const ScriptBuildResult& result);
   // Makes sure the scripts are built and loaded, for play to start: waits for a build under way,
   // and builds, waiting for it, if the scripts changed since. Returns false if the latest build
   // or load failed, which has been reported. True, with nothing done, for a project without
   // scripts or if .NET is unavailable.
   bool EnsureScriptsBuilt();
   // File > Package Game (see "Packaging" above). AskToPackage asks where, and queues the
   // request; UpdatePackaging, between frames, starts it once the assets and scripts have caught
   // up, and reports the outcome; FinishPackaging reports one.
   void AskToPackage();
   void UpdatePackaging();
   void FinishPackaging(const PackageOutcome& outcome);
   bool IsPackaging() const;
   // The card showing packaging's progress, drawn over the editor while it runs.
   void DrawPackagingProgress();
   // Open a file, a script class's source, or the scripts' whole C# project, in the code editor.
   // Failures, such as a code editor that cannot be found, are shown in a toast.
   void OpenInCodeEditor(const SourceLocation& location);
   void OpenScriptClass(const std::string& className);
   void OpenScriptProject();
   // Reads the project's settings, and gives them to the game: as the project opens, and again when
   // the editor comes back from the background, as they may have been edited by hand meanwhile.
   // Settings that cannot be read are reported, once for as long as the problem stays the same, and
   // the ones already loaded kept, or the defaults if there are none. SaveProjectSettings then
   // refuses to replace the file.
   void ReloadProjectSettings();
   // Saves the project's collision layers, and has the world use them.
   void SetCollisionLayers(const CollisionLayers& layers);
   // Has the world use the project's audio mix, and saves it unless it is still being changed.
   void SetAudioMix(const AudioMix& mix, bool isFinished);
   // Follows a file or folder in the Assets folder that the asset browser renamed: the scene
   // being edited, and the project's startup scene, are kept by path.
   void OnAssetFileRenamed(const std::filesystem::path& from, const std::filesystem::path& to);
   // Has whatever holds a loaded copy of an asset the compile changed reload it.
   void ReloadCompiledAssets(const CompileResult& result);

   // Prefabs (see "Prefabs" above).
   // Brings the prefab instances of a scene just read from text, and not yet the scene document's,
   // up to date with their prefabs as compiled now, which may have changed since it was written.
   void UpdateLoadedPrefabInstances(Scene& scene);
   // Brings the scene's instances of the given prefabs, which were compiled again, up to date as
   // one undoable step, keeping their overrides.
   void UpdateChangedPrefabs(std::span<const AssetId> prefabs);
   // Has every instance in the scene record its overrides, before the scene is saved. Returns how
   // many failed to, which are logged.
   std::size_t RecordAllPrefabOverrides();
   // Carries out what a panel asked for in the scene document's prefabRequest, after the panels
   // are drawn.
   void RunPrefabRequest();
   void CreatePrefab(Entity entity);
   void ApplyPrefab(Entity instanceRoot);
   void OpenPrefab(Entity instanceRoot);

   // Start and stop play mode (see above). Stopping restores the scene captured when play
   // started; Discard instead forgets it, for when the scene is being replaced anyway.
   void Play();
   void Stop();
   void DiscardPlay();
   bool IsPlaying() const;
   // Plays the scene the game asked for (World::GetRequestedScene) in place of the one playing,
   // read from its file. A scene that cannot be found or read is reported, and play goes on.
   void LoadRequestedPlayScene();
   // Pauses a playing scene, if it is not paused already, and advances it by one frame.
   void StepFrame();
   // The input the game is given this frame: the window's while it has captured the input, and
   // an idle frame otherwise.
   InputFrame RouteGameInput(InputFrame windowInput) const;
   // Runs the world for a frame, deltaTime seconds after the last, and the clip viewer's preview.
   void UpdateScene(InputFrame gameInput, float deltaTime);

   // Give the game the mouse and keyboard, and take them back (see "Play mode" above).
   void CaptureInput();
   void ReleaseInput();
   // Releases the input when it should go back to the editor, and captures it when the viewport
   // asked. Called after the UI is built. releasePressed is whether Alt+M went down this frame.
   void UpdateInputCapture(bool releasePressed, const InputFrame& windowInput);
   // Captures the cursor, or shows it, as the game's UI asks while the game has the input.
   void UpdateGameCursor();
   // Whether a cursor position is over the viewport's image.
   bool IsInViewport(CursorPosition position) const;

   void UpdateTitle();
   void DrawUi();
   void DockNewPanel(const Panel& panel);
   void AddPanelSettingsHandler();
   void AddCodeEditorSettingsHandler();
   void AddViewportSettingsHandler();
   void SavePanelStates();
   void SaveViewportExposure();
   void DrawMenuBar();
   void DrawScriptsMenu();
   // What runs in the background, at the right of the menu bar: a compile and its progress, a
   // script build, or that the latest build failed.
   // Drawn against rightX, but never left of leftX. Returns where it was drawn, empty if there
   // was nothing to show.
   TitleBarRect DrawStatus(float leftX, float rightX);
   // The buttons set the flags, which DrawMenuBar acts on along with the shortcuts. Returns
   // where they were drawn.
   TitleBarRect DrawPlayControls(bool& isPlayToggleRequested, bool& isPauseToggleRequested, bool& isStepRequested);
   void RunFileAction();
   void DrawDockSpace();

   Window m_Window;
   // The window's title bar is the menu bar, where the platform allows it. Before m_ImGui, whose
   // platform backend subclasses the window after it (see CustomTitleBar.h).
   CustomTitleBar m_TitleBar;
   GraphicsDevice m_Device;
   SwapChain m_SwapChain;
   // Whether each panel is open, by name, as saved in the editor's settings file (see
   // AddPanelSettingsHandler). Before m_ImGui, which saves the file once more when it is
   // destroyed, after the panels have gone.
   std::map<std::string, bool, std::less<>> m_SavedPanelStates;
   // The viewport's exposure, as saved in the same file (see AddViewportSettingsHandler), and
   // before m_ImGui for the same reason.
   ViewportExposure m_SavedViewportExposure;
   // Which program opens source files, as saved in the same file (see
   // AddCodeEditorSettingsHandler), and before m_ImGui for the same reason.
   CodeEditorSettings m_CodeEditor;
   ImGuiLayer m_ImGui;
   // The worker threads for the frame's work, such as stepping physics, and for background
   // work, such as loading and compiling assets. Before the world, the asset manager and
   // anything else that runs jobs on them, so that they are destroyed after them.
   JobPool m_FrameJobs;
   JobPool m_BackgroundJobs;
   // Sound: the mixer, and the device that renders it, which is destroyed first, as it must be
   // (see Audio/AudioDevice.h). Before the world, which plays through the mixer. The device is
   // null on a machine with no audio output, and the editor carries on silent.
   Mixer m_Mixer;
   std::unique_ptr<AudioDevice> m_AudioDevice;
   // The component types the editor can save, show and add. Declared before the scene document,
   // whose context refers to them, and before the asset database, which reads scenes with them as
   // it compiles them, and must not outlive them.
   ComponentRegistry m_Components;
   // What was last cut or copied, for every document. After the component types, which its
   // snapshots refer to.
   EntityClipboard m_Clipboard;
   // The project's sources, and the loader of their compiled assets. Before the scene
   // renderer, which holds handles to assets the manager loaded.
   AssetDatabase m_AssetDatabase;
   ProjectSettings m_ProjectSettings;
   AssetManager m_AssetManager;
   SceneRenderer m_SceneRenderer;
   // Draws the playing game's UI over the viewport.
   UiRenderer m_UiRenderer;
   // Captures the project's thumbnail from the viewport, when File > Capture Project Thumbnail
   // asks for one.
   ProjectThumbnailCapture m_ThumbnailCapture;
   // Null if .NET could not be started. Before the world, whose script system uses it.
   std::unique_ptr<ScriptHost> m_ScriptHost;
   ScriptProject m_ScriptProject;
   // The script classes of the loaded scripts, for the properties panel. Before the documents,
   // whose contexts refer to them.
   std::vector<std::string> m_ScriptClasses;
   std::vector<ScriptClassDescription> m_ScriptClassDescriptions;
   bool m_AreScriptsLoaded = false;
   // Whether the latest build, or the load of what it built, failed.
   bool m_HasScriptBuildFailed = false;
   // A package asked for, by the directory to write it to, waiting for the assets and scripts to
   // catch up (see "Packaging" above).
   std::optional<std::filesystem::path> m_PackageRequest;
   // The directory the last package was asked for in, where the next one's dialog starts.
   std::filesystem::path m_LastPackageParent;
   // Where the package under way is being written, and when it was asked for, for its progress.
   std::filesystem::path m_PackageDirectory;
   std::chrono::steady_clock::time_point m_PackageStartTime;
   // After the script project, as it uses its builder.
   PackageJob m_PackageJob;
   // Owned by the world. Null if .NET could not be started.
   ScriptSystem* m_ScriptSystem = nullptr;
   // What every document's context shares (see EditorDocument.h). Before the documents.
   EditorServices m_Services;
   // The scene being edited or played (see "Documents" above): its world, which runs it with the
   // runtime systems that update it (animation, cameras, the game's input), its undo history, the
   // prefabs its instances follow, and its file, whose source id is what the project's startup
   // scene names. After the asset manager, whose assets its world holds, and before the panels,
   // which refer to its scene and systems.
   EditorDocument m_SceneDocument;

   // The node types graphs can be made of, for the graph panel. Before the panels, which refer
   // to it.
   NodeRegistry m_GraphNodes;
   // Messages over the scene's viewport. Before the panels, as the viewport refers to them.
   Toasts m_Toasts;

   // The recovery files (see "Auto-save" above), and the scene's. The prefab editor and the graph
   // panel keep track of their documents' own.
   Autosave m_Autosave;
   AutosaveCopy m_SceneAutosave;
   std::chrono::steady_clock::time_point m_LastAutosave = std::chrono::steady_clock::now();
   // A couple of minutes, as Blender does by default: little enough work to lose, and writing a
   // scene that often costs nothing noticeable.
   static constexpr std::chrono::seconds s_AutosaveInterval{120};
   // How often a minimised editor looks at what is going on in the background.
   static constexpr std::chrono::milliseconds s_MinimizedUpdateInterval{100};

   // While playing: the scene as it was when play started, which Stop restores, and the
   // editing history, set aside while the scene document's history records edits made during
   // play.
   std::vector<EntitySnapshot> m_EditSnapshot;
   UndoHistory m_EditHistory;
   // Whether the game has changed scene since play started (see "Play mode" above), so that Stop
   // gives the world the edited scene again rather than restoring the played one in place.
   bool m_IsPlaySceneChanged = false;
   // Prefabs compiled again while playing, whose instances are updated once play stops: updating
   // them in the scene being played would be undone by Stop.
   std::vector<AssetId> m_PendingPrefabUpdates;

   std::vector<std::unique_ptr<Panel>> m_Panels;
   // Also in m_Panels. Those that show the scene and what is selected in it: the viewport, the
   // hierarchy and the properties. The shortcuts that act on the selected entities work only while
   // one of them has the focus.
   std::vector<const Panel*> m_ScenePanels;
   // Also in m_Panels. The editor renders its scene each frame.
   ViewportPanel* m_Viewport = nullptr;
   // Also in m_Panels. Asked about import settings not applied before the editor closes.
   AssetBrowserPanel* m_AssetBrowser = nullptr;
   // Also in m_Panels. Updated each frame, as its preview is a scene of its own.
   ClipViewerPanel* m_ClipViewer = nullptr;
   // Also in m_Panels. The editor opens the chosen asset in it, as in the three below.
   MaterialEditorPanel* m_MaterialEditor = nullptr;
   // Also in m_Panels. Its edited ragdoll is drawn in the viewport each frame.
   RagdollEditorPanel* m_RagdollEditor = nullptr;
   BoneMaskEditorPanel* m_BoneMaskEditor = nullptr;
   AssetViewerPanel* m_AssetViewer = nullptr;
   // The four of the panels above that edit an asset's source, for what is common to them: whether
   // they have edits not applied, and applying them.
   std::vector<AssetEditorPanel*> m_AssetEditors;
   // Also in m_Panels. Refreshed whenever the scripts are built.
   ScriptsPanel* m_ScriptsPanel = nullptr;
   // Also in m_Panels. Updated each frame, as its prefab is a document of its own.
   PrefabEditorPanel* m_PrefabEditor = nullptr;
   // Also in m_Panels. Asked about its unsaved graphs before the editor closes.
   GraphPanel* m_GraphPanel = nullptr;

   FileDialogs m_FileDialogs;
   FileAction m_FileAction = FileAction::None;
   // A scene the asset browser asked to open, opened with the file actions (see RunFileAction).
   std::optional<std::filesystem::path> m_SceneOpenRequest;
   std::optional<LeaveSceneRequest> m_LeaveSceneRequest;
   // The window's title as last set, so that it is set again only when it changes.
   std::string m_Title;

   // When the last frame's world was updated, to advance it by the time since.
   std::chrono::steady_clock::time_point m_LastFrameTime = std::chrono::steady_clock::now();
   // Whether the window had the focus last frame, to notice when it regains it.
   bool m_WasFocused = true;
   // Compiles asked for since the last one started (see "Compiling assets" above): whether to
   // look for changed sources first, and sources to compile whether or not they changed.
   bool m_IsAssetRefreshQueued = false;
   std::vector<AssetId> m_QueuedAssetCompiles;
   // Whether the window regaining the focus asked for the next compile, and so whether the running
   // one compiles changes made outside the editor, which a toast reports (see Toasts.h).
   bool m_IsOutsideChangeQueued = false;
   bool m_IsCompilingOutsideChanges = false;
   // Whether open files are to be checked for changes made outside the editor (see UpdateOpenFiles).
   bool m_IsFileCheckQueued = false;
   // Whether the user is being asked about the scene's file, and whether the popup is still to be
   // opened.
   bool m_IsAskingAboutSceneFile = false;
   bool m_IsSceneFileQuestionRequested = false;
   // Why the last refresh, and the last compile, failed, or what the refresh left out. Empty once
   // one succeeds.
   std::string m_RefreshProblem;
   std::string m_CompileProblem;
   // Why the project's settings could not be read. Empty once they can.
   std::string m_SettingsProblem;
   bool m_IsDemoWindowOpen = false;
   // Set by the File menu to leave the editor at the end of the frame.
   std::optional<EditorExit> m_ExitRequest;
   bool m_IsLayoutResetRequested = false;
   // Set when the default layout is built, to bring the viewport's tab to the front once its
   // window exists.
   bool m_IsViewportFocusRequested = false;
};

}
