#pragma once

#include "PikzelEd/Panels/Panel.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Pikzel {

class AnimationGraphInstance;
class AnimationSystem;
class AssetDatabase;
class Autosave;
class FileDialogs;
class Graph;
class NodeRegistry;
class Toasts;
enum class FileChange : uint8_t;
struct AssetSource;
struct Diagnostic;
struct GraphEditResult;
struct Node;
struct NodeDebugState;

// A kind of graph the panel can create from nothing, for its New menu. Graph kinds that only
// appear nested in other graphs (a state machine's states) are not listed.
struct NewGraphKind {
   const char* label = "";
   std::string_view kind;
};

// Edits graph files (.pkgraph), each in a tab of its own, with PikzelImGui's graph editor.
//
// The panel is the graph editor's host in the editor, as the NodeGraph example is outside it:
// it owns the open documents, each with its graph, its file, its undo history and its own
// GraphEditor, validates each graph as it changes and shows the problems on its nodes, and saves
// and opens files. Graphs are opened from the asset browser, by double-clicking one.
//
// Each document has its own undo history, separate from the scene's: Ctrl+Z while the panel has
// the focus undoes the last change to the graph shown, rather than to the scene. Graph files are
// asset sources: saving one reports it to onSaved, and the editor compiles it, so that
// characters playing it pick up the change.
//
// Unsaved changes to a graph that has a file are auto-saved to a recovery file (see Autosave.h)
// when the editor asks (UpdateAutosave); an untitled graph has no source id to name one by, so it
// has none until it is saved. Opening a graph with a recovery file newer than its file recovers it,
// as an undoable step on top of the file's contents, and a toast says so. Saving, and closing a tab
// without saving, remove the recovery file.
//
// A graph's file may be changed outside the editor while the graph is open here (see
// DocumentFile). With no unsaved changes the graph is loaded again, as an undo step, which keeps the
// view of it. Otherwise its tab is marked, and saving it asks which to keep.
//
// An animation graph is also shown as it plays on a character in the scene (see
// DrawDebugTarget): which nodes are in use and how much each shows, clips' times, blends'
// weights and the graph inputs' values, read from the character's graph instance each frame.
class GraphPanel final : public Panel {
public:
   // autosave keeps recovery files, and toasts show what is recovered; both must outlive the panel.
   GraphPanel(const NodeRegistry& registry, std::span<const NewGraphKind> newKinds, const AssetDatabase& database, AnimationSystem& animation, const FileDialogs& fileDialogs, const Autosave& autosave, Toasts& toasts, std::function<void()> onSaved);
   ~GraphPanel() override;

   // Opens the graph file at path in a tab, or shows its tab if it is open already. Reports
   // failures in the console.
   void Open(const std::filesystem::path& path);

   // Follows a file, or a folder of files, renamed (or moved) from from to to, so that open
   // graphs are saved where their files now are.
   void RenameFile(const std::filesystem::path& from, const std::filesystem::path& to);

   // The names of the open graphs with unsaved changes, for asking about them before the editor
   // closes.
   std::vector<std::string> GetUnsavedNames() const;
   // Saves every graph with unsaved changes, asking where for any that has no file yet. Returns
   // whether all of them were saved. If any files were changed outside the editor, it asks about
   // the first, and leaves the rest unsaved.
   bool SaveAll();

   // Looks for changes made to the open graphs' files outside the editor, for when it regains the
   // focus. Not while an edit is under way, as it may replace the graphs.
   void CheckFiles();

   // Writes the recovery file of each open graph with unsaved changes it does not have yet, and
   // removes those of graphs with none any more. Failures are shown in a toast.
   void UpdateAutosave();
   // Removes every open graph's recovery file, for when the editor closes normally.
   void RemoveAutosaves();

protected:
   void OnImGui(EditorContext& context) override;

private:
   // An open graph and everything kept for it. Defined with the panel's implementation.
   struct Document;

   void DrawToolbar();
   void DrawDocument(Document& document, EditorContext& context);
   // Chooses the character whose graph instance the document shows, with a combo listing those
   // playing the document's graph, and returns its instance, or null for none.
   const AnimationGraphInstance* DrawDebugTarget(Document& document, const EditorContext& context);
   // What instance is doing, as the graph editor shows it on the document's nodes.
   std::vector<NodeDebugState> MakeDebugStates(const Document& document, const AnimationGraphInstance& instance) const;
   // Below a selected node's properties: for a blend space, a button placing its samples at
   // their clips' speeds, and a warning if the graph input driving it cannot reach them all.
   GraphEditResult DrawNodeActions(Graph& root, Graph& graph, Node& node) const;
   // Places each sample of a blend space fed by a Play Clip node at that clip's speed, as played
   // on the graph's skeleton. Reports samples it cannot place in the console.
   GraphEditResult PlaceBlendSpaceSamples(const Graph& root, const Graph& graph, Node& node) const;
   void Validate(Document& document) const;
   // Checks document's file for changes made outside the editor, and loads it again if there are
   // some and document has no unsaved changes.
   FileChange CheckFile(Document& document);
   // Makes graph, loaded from document's file, the document's contents, as an undo step that counts
   // as saved.
   void ReplaceGraph(Document& document, Graph graph, std::vector<Diagnostic> warnings) const;
   // Brings document's tab to the front to ask whether to write over its file, unless another is
   // being asked about.
   void AskAboutFile(Document& document);
   void DrawFileQuestion();
   // The same for one document, if it has a source id to name its recovery file by.
   void UpdateAutosave(Document& document);
   // Recovers document from its recovery file, if it has one newer than its file.
   void RecoverAutosave(Document& document);
   // Removes document's recovery file, and closes its tab.
   void Close(Document& document);
   // Reads the joints of the skeleton the document's animation graph is authored against, if it
   // has changed, and gives them to its editor.
   void UpdateJoints(Document& document) const;
   // Reads the source id of document's file, once it has been opened or saved.
   void UpdateSourceId(Document& document) const;
   // The project's source for the document's file, or null if it has none yet.
   const AssetSource* FindSource(const Document& document) const;
   // Saves document to its file, or asks where if it has none. Returns whether it was saved: not
   // while its file is being compiled, nor if it was changed outside the editor, which is asked
   // about instead (see AskAboutFile).
   bool Save(Document& document);
   // The part of saving that writes the file, whatever is in it now.
   bool WriteFile(Document& document);
   bool SaveAs(Document& document);
   void Undo(Document& document);
   void Redo(Document& document);
   void DrawCloseConfirmation();

   const NodeRegistry& m_Registry;
   std::span<const NewGraphKind> m_NewKinds;
   const AssetDatabase& m_Database;
   AnimationSystem& m_Animation;
   const FileDialogs& m_FileDialogs;
   const Autosave& m_Autosave;
   Toasts& m_Toasts;
   std::function<void()> m_OnSaved;

   std::vector<std::unique_ptr<Document>> m_Documents;
   // The document whose tab is shown, if any.
   Document* m_Active = nullptr;
   // A document whose tab should be brought to the front next frame.
   Document* m_SelectRequest = nullptr;
   // A document with unsaved changes whose tab was closed, awaiting the user's answer.
   Document* m_CloseRequest = nullptr;
   // A document that was not saved because its file was changed outside the editor, awaiting the
   // user's answer, and whether the popup asking is still to be opened.
   Document* m_FileQuestion = nullptr;
   bool m_IsFileQuestionRequested = false;
   // Gives each document's tab an ID that survives renaming it by saving under another name.
   uint32_t m_NextDocumentId = 1;
};

}
