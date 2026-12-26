#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Graph/NodeRegistry.h"
#include "PikzelAssetPipeline/ModelSplitter.h"
#include "PikzelAssetPipeline/TextureCompression.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

// The source side of the asset pipeline: a project's source files, their .meta files, and
// compiling them into the assets the runtime loads.
//
// A project is a directory with two folders:
//
//    Assets/    source files (glTF and FBX models, images, HDR panoramas), each with a .meta file beside
//               it. Kept in version control.
//    Library/   everything generated from them: compiled assets (Library/Assets, see
//               AssetFile.h) and a record of each source's last import (Library/Imports).
//               Not kept in version control: it can be deleted and rebuilt at any time.
//
// The .meta file
// --------------
// Every source file has a .meta file next to it, named after it ("Robot.glb.meta"),
// created the first time the database sees the source. It holds the source's AssetId and
// its import settings:
//
//    {
//       "format": "Pikzel Meta",
//       "version": 1,
//       "id": "3fa2c0ffee0123456789abcdef0123e1",
//       "importer": "gltf",
//       "settings": {"scale": 1.0, "importLights": true, "cookCollision": true}
//    }
//
// The id lives here, rather than being derived from the source's path, so that renaming or
// moving the source keeps it, and with it every reference to the source's assets. The
// .meta must move with its source; a .meta whose source has gone is reported as orphaned.
// A .meta copied along with its source would give two sources the same id; the database
// notices, and gives the copy a new one.
//
// Sub-asset ids are derived from the source's id (see ModelSplitter.h), so the .meta holds
// no list of them and importing never rewrites it.
//
// Importers
// ---------
// The file's extension decides which importer compiles it, and the .meta names that
// importer, so that a .meta copied to a different kind of file is noticed rather than
// misread:
//
//    gltf   .gltf, .glb   a ModelAsset, with the meshes, materials, textures and skeletons it uses
//    fbx    .fbx          the same as gltf: both importers produce ModelData, split the same way
//    texture .png, .jpg, .jpeg, .tga, .dds
//                         a TextureAsset: the image, in the color space its settings give, with mip levels
//    hdr    .hdr          an EnvironmentAsset: the panorama, scaled down if it is very wide
//    graph  .pkgraph      an AnimationGraphAsset: the graph, compiled (see Animation/AnimationGraph.h)
//    mask   .pkmask       a BoneMaskAsset: the mask, checked (see BoneMaskFile.h)
//    material .pkmat      a MaterialAsset: the material, checked (see MaterialFile.h)
//    ragdoll .pkragdoll   a RagdollAsset: the ragdoll, checked (see RagdollFile.h)
//    scene  .pkscene      a SceneAsset: the scene file's text, and the assets it refers to
//    prefab .pkprefab     a PrefabAsset: the same, for a scene file with exactly one root entity
//    audio  .wav, .flac, .mp3
//                         an AudioClipAsset: the sound, decoded at the mixer's rate
//    font   .ttf, .otf    a FontAsset: the glyphs as a signed distance field atlas (see FontImport.h)
//
// Model and texture sources have import settings; an HDR, graph, mask, material, ragdoll, scene,
// prefab, audio or font source's .meta holds only its id.
//
// A texture source is an image file, compiled into a texture that materials authored in the
// editor use. An image file does not say whether its values are colors or data, so its .meta
// does (see TextureImportSettings). A model file's images in the Assets folder are texture
// sources too, and the model's materials share their textures rather than the model compiling
// copies, so that models using one image share one texture. A model needs each image in a color
// space, though, which the image's settings may not give (the guess from its name can be
// wrong), and then the model compiles a copy of its own, which is always right for it. Images
// embedded in the model file, or outside the Assets folder, are always the model's own.
//
// A graph file fails to compile if it has errors, or is not an animation graph: the only kind
// of graph the engine runs so far. Its errors are those the graph editor shows on its nodes.
//
// A scene file is compiled by reading it, to list the assets its components refer to (its
// dependencies), and fails to compile if it cannot be read. Which fields of a component name
// assets is known only to the program, which registers the game's components; the asset layer
// sits below the scene layer and knows none of them. So the program gives the database a
// SceneDependencyReader (SceneDependencies.h makes one from a ComponentRegistry), and a
// database without one fails to compile scenes. Dependencies are kept with the source
// (AssetSource::dependencies, FindDependents), so that tools can ask what uses an asset without
// reading every scene. A scene is not recompiled when an asset it uses changes: it lists ids,
// which stay the same. A prefab is compiled as a scene is, with the same reader, and also fails to
// compile unless it has exactly one root entity, which the database checks itself.
//
// Staleness
// ---------
// After compiling a source, the database writes an import record to
// Library/Imports/<source id>.json: the size and modification time of the source and of
// every file it reads (a .gltf's .bin and image files, an .fbx's external textures, and the .meta
// files of the image files it could share), a hash of the .meta's contents, the
// importer's and compiled format's versions, and the assets produced. A source is stale,
// and needs compiling, if any of those differ from what is on disk now, or a produced
// asset's file is missing. Sizes and times are cheap to check, so checking a large project
// is fast; the cost is a needless recompile when a file is touched without changing.
//
// A failed import is recorded too, with its error, so that a broken source is not retried
// (and its error repeated) every time the project is checked, only when it changes.
//
// Compiling in parallel
// ---------------------
// CompileStale and CompileAll import their sources in parallel, on a job pool given to them
// (see Core/JobPool.h), as each import reads its own files and writes compiled files named by
// ids no other source produces. Importing a source is split from recording the outcome:
// ImportSource does the work without touching the database, and CommitSource then applies
// what it produced (the source's state, the import record, the result's counts), one source
// at a time, in the database's order. The messages an import logs are held back and logged
// as it is committed, so the result, the records and the log come out the same however many
// threads did the work.
//
// Compiling in the background
// ---------------------------
// The editor cannot stop drawing for the seconds a large compile takes, so a compile can also
// be started and collected later: StartCompile and friends take a copy of each source and queue
// its import, and return at once. FinishCompile, called between frames, returns nothing until
// every import is done, and then commits them, as the blocking compile does, which is built on
// the same two calls (CompileStale is StartCompileStale followed by WaitForCompile). Only the
// commit changes the database, on the thread that calls FinishCompile, so the database is still
// used from one thread; the imports touch only their copies.
//
// While a compile runs, the sources in it are being read, and their compiled files written, by
// other threads. So the database refuses what would change them: SetImportSettings throws for a
// source in the compile, and Refresh, Compile and starting another compile are not allowed at
// all (Refresh rebuilds the list of sources the compile commits into). Files the editor writes
// itself, such as a saved mask or material, are its own to hold back: IsCompiling(id) says which
// sources to leave alone. Sources not in the compile can still be edited, and compiled next.
//
// Destroying the database stops a compile: imports not yet started are skipped, and the
// destructor waits for those running, which cannot be interrupted part way. Nothing is
// committed, so the database on disk is left as the last commit wrote it, and the sources
// whose imports did run are compiled again next time, as their import records were not updated.
//
// The database needs no GPU, so the editor and the command-line asset compiler share it.
// Apart from the imports it runs itself, it is not thread-safe: use it from one thread.
namespace Pikzel {

class JobPool;

// What compiles a source, chosen by its file's extension.
enum class AssetImporter : uint8_t {
   Gltf,
   Fbx,
   Hdr,
   Graph,
   Mask,
   Material,
   Ragdoll,
   Texture,
   Scene,
   Prefab,
   Audio,
   Font,
};

// Reads the text of a scene file and lists the assets it refers to, sorted and without duplicates.
// Throws std::runtime_error if the text is not a valid scene file. Called by imports running in
// parallel, so it must be safe to call from several threads at once.
using SceneDependencyReader = std::function<std::vector<AssetId>(std::string_view sceneText)>;

// Whether the importer produces a model (with ModelImportSettings), rather than a single
// asset.
constexpr bool
IsModelImporter(const AssetImporter importer) {
   return importer == AssetImporter::Gltf || importer == AssetImporter::Fbx;
}

// How a texture source is imported, from its .meta file:
//
//    "settings": {"colorSpace": "srgb", "mipmaps": true, "compression": "automatic"}
//
// A new .meta's color space is guessed from the file's name: an image named as data (a normal,
// roughness, metallic, occlusion, height or opacity map, such as "Brick_Normal.png" or
// "BrickRoughness.png") is linear, and any other is sRGB, as color images are. The guess is only
// a starting point, written to the .meta, and changed there or in the editor.
struct TextureImportSettings {
   // Whether the values are colors (sRGB) or data (linear). Decides which material slots the
   // texture can fill, and how its mip levels are averaged (see GenerateMipChain).
   ColorSpace colorSpace = ColorSpace::Srgb;
   // Whether mip levels are made for an image that has none. A DDS file's own mip levels are
   // kept either way, and a block-compressed image cannot be given any (see Image.h).
   bool isMipmapped = true;
   // How the texture is block-compressed: "automatic", "none", "standard" (BC7) or "normalMap"
   // (BC5). A DDS file's own compression is kept whatever this says, and an image whose size is
   // not a multiple of 4 each way is left uncompressed.
   TextureCompression compression = TextureCompression::Automatic;

   bool operator==(const TextureImportSettings&) const = default;
};

// The color space an image file is guessed to be in, from its name (see TextureImportSettings).
ColorSpace GuessTextureColorSpace(const std::filesystem::path& path);

enum class AssetSourceState {
   // Compiled, and nothing has changed since.
   Compiled,
   // Never compiled, or changed since it was.
   Stale,
   // The last compile failed, and nothing has changed since.
   Failed,
};

// One asset produced by compiling a source.
struct AssetInfo {
   AssetId id;
   AssetType type = AssetType::Model;
   // For people: the asset's own name, or its key if it has none.
   std::string name;
   // The source it comes from.
   AssetId sourceId;
};

// A source file in the project's Assets folder.
struct AssetSource {
   AssetId id;
   // Relative to the Assets folder.
   std::filesystem::path path;
   AssetImporter importer = AssetImporter::Gltf;
   // Only used by the model importers (see IsModelImporter).
   ModelImportSettings settings;
   // Only used by the texture importer.
   TextureImportSettings textureSettings;
   AssetSourceState state = AssetSourceState::Stale;
   // Why the last compile failed, when state is Failed.
   std::string error;
   // What the last compile produced, main asset first. Empty if it never succeeded.
   std::vector<AssetInfo> assets;
   // The assets, of any source, that this source's assets refer to, as of its last successful
   // compile: sorted, without duplicates. Recorded for scenes only, so far.
   std::vector<AssetId> dependencies;
};

// A source file left out of the database, as its .meta file, which gives it its id, could not be
// written.
struct SourceWithoutId {
   // Relative to the Assets folder.
   std::filesystem::path path;
   // Why the .meta file could not be written.
   std::string error;

   bool operator==(const SourceWithoutId&) const = default;
};

// What a compile did.
struct CompileResult {
   uint32_t compiledCount = 0;
   uint32_t failedCount = 0;
   // Assets whose compiled files were written or removed. Anything holding a loaded copy
   // of one should reload it (AssetManager::Invalidate, SceneRenderer::InvalidateAsset).
   std::vector<AssetId> changedAssets;
};

// How far a compile started in the background has got.
struct CompileProgress {
   uint32_t importedCount = 0;
   uint32_t sourceCount = 0;
};

class AssetDatabase {
public:
   // The project at projectDirectory, which must contain an Assets folder. Call Refresh to
   // scan it. readSceneDependencies is how scene sources are compiled (see "Importers"); without
   // it, they fail to compile. Whatever it refers to (a ComponentRegistry) must outlive the
   // database, whose destructor waits for imports still running.
   explicit AssetDatabase(const std::filesystem::path& projectDirectory, SceneDependencyReader readSceneDependencies = {});
   // Stops a compile running in the background, and waits for its running imports (see
   // "Compiling in the background").
   ~AssetDatabase();

   // A compile running in the background refers to the database's node registry.
   AssetDatabase(const AssetDatabase&) = delete;
   AssetDatabase& operator=(const AssetDatabase&) = delete;
   AssetDatabase(AssetDatabase&&) = delete;
   AssetDatabase& operator=(AssetDatabase&&) = delete;

   const std::filesystem::path& GetProjectDirectory() const;
   const std::filesystem::path& GetAssetsDirectory() const;
   // Where compiled assets are written: what an AssetManager loads from.
   const std::filesystem::path& GetCompiledDirectory() const;

   // Scans the Assets folder for source files, creates missing .meta files, reads the rest,
   // and works out each source's state. Sources whose .meta cannot be read are skipped,
   // with an error logged, rather than having their .meta replaced. Removes the import
   // records and compiled assets of sources that no longer exist. Not while compiling.
   //
   // A source whose .meta cannot be written, such as when its folder is read-only, is skipped too,
   // and listed by GetSourcesWithoutId. Its error is logged once, not by every Refresh it lasts for.
   //
   // Throws if the folder cannot be scanned. The sources found by the last successful Refresh then
   // stay as they were, and can still be used and compiled.
   void Refresh();

   // Compiles every stale source, importing them in parallel on jobs (see "Compiling in
   // parallel"), and returns once all are done. Imports block on file I/O, so jobs should be
   // a pool for background work. Errors are logged, and recorded in the source; one source
   // failing does not stop the others.
   CompileResult CompileStale(JobPool& jobs);

   // Compiles every source, stale or not, as CompileStale does.
   CompileResult CompileAll(JobPool& jobs);

   // Compiles the source with id sourceId, stale or not, on the calling thread. Not while
   // compiling in the background.
   CompileResult Compile(AssetId sourceId);

   // Starts compiling, in the background, every stale source, every source, or the sources
   // with the given ids (in the database's order, whatever order they are given in; unknown
   // ids are ignored). Returns at once; FinishCompile or WaitForCompile collects the result.
   // A pool with no workers imports straight away, on the calling thread. Not while a compile
   // is already running: the caller queues what it wants compiled next.
   void StartCompileStale(JobPool& jobs);
   void StartCompileAll(JobPool& jobs);
   void StartCompile(std::span<const AssetId> sourceIds, JobPool& jobs);

   // Whether a compile started in the background has not been collected yet, and whether the
   // source with id sourceId is in it.
   bool IsCompiling() const;
   bool IsCompiling(AssetId sourceId) const;
   // How many of the compile's sources are imported. Nothing is committed until all are.
   CompileProgress GetCompileProgress() const;

   // If every import of the compile running in the background is done, commits them, in the
   // database's order, logs their messages, and returns what the compile did. Otherwise, or if
   // no compile is running, returns nothing at once. Rethrows an exception an import let out.
   std::optional<CompileResult> FinishCompile();
   // Waits for the compile running in the background (helping with its imports), and commits
   // it. An empty result if none is running.
   CompileResult WaitForCompile();

   // Every source found by the last Refresh, ordered by path.
   const std::vector<AssetSource>& GetSources() const;

   // The source with id sourceId, or null.
   const AssetSource* FindSource(AssetId sourceId) const;
   // The source at path, relative to the Assets folder, or null. Only sources found by the last
   // Refresh: a file saved since has none yet (see ReadOrCreateSourceId).
   const AssetSource* FindSource(const std::filesystem::path& path) const;

   // The full path of the file of the source with id sourceId as it is now, or nothing if it is not
   // in the project. Normally that is where the last Refresh found it. If it has been moved with
   // its .meta since, it is looked for by that .meta, which means reading the .meta files of every
   // source of its kind. For saving an open document while a compile puts off the next Refresh.
   std::optional<std::filesystem::path> FindSourceFile(AssetId sourceId) const;

   // The id of the source file at path (absolute, or relative to the Assets folder), read from its
   // .meta file, which is created first if it has none, as Refresh would. For a file saved since
   // the last Refresh, whose id is wanted now, such as a scene just saved for the first time
   // becoming the startup scene; Refresh then finds the source with this id. Allowed while
   // compiling, as it touches no source the compile knows of. Throws std::runtime_error if path is
   // not a source in the Assets folder, or its .meta cannot be read or written.
   AssetId ReadOrCreateSourceId(const std::filesystem::path& path) const;

   // The sources whose assets refer to the asset with id assetId (see AssetSource::dependencies),
   // in the database's order.
   std::vector<const AssetSource*> FindDependents(AssetId assetId) const;

   // A compiled asset, from any source, or null if no successful compile produced it.
   const AssetInfo* FindAsset(AssetId id) const;

   // .meta files found by the last Refresh whose source file does not exist.
   const std::vector<std::filesystem::path>& GetOrphanedMetaFiles() const;

   // Sources the last Refresh skipped because their .meta files could not be written, ordered by
   // path. The next Refresh tries them again.
   const std::vector<SourceWithoutId>& GetSourcesWithoutId() const;

   // Saves new import settings for a model source to its .meta file. The source is then
   // stale, and the next CompileStale compiles it with them. Throws std::runtime_error for a
   // source of another kind, which has no settings, or one being compiled in the background.
   void SetImportSettings(AssetId sourceId, const ModelImportSettings& settings);
   // The same, for a texture source.
   void SetImportSettings(AssetId sourceId, const TextureImportSettings& settings);

   // path relative to the Assets folder, if it is inside it. Nothing if it is not, or is the
   // folder itself. Symbolic links and, on Windows, differences of case are resolved first, so
   // "x:\game\assets\a.pkscene" is found in "X:\Game\Assets".
   std::optional<std::filesystem::path> GetAssetsRelativePath(const std::filesystem::path& path) const;

   // Whether path names a file the database can import (by its extension).
   static bool IsSourceFile(const std::filesystem::path& path);

   // Whether directory is a project: whether it has an Assets folder.
   static bool IsProjectDirectory(const std::filesystem::path& directory);

   // Makes directory a new, empty project, creating it, its Assets folder, its settings
   // file (see ProjectSettings.h) and a guide to working on it (see ProjectGuide.h). The directory must not exist yet, or be empty, so that an
   // existing folder's files are never mixed into a project by accident. Throws
   // std::runtime_error otherwise, or if it cannot be created. Library is left for the
   // database to create when the project is first opened.
   static void CreateProject(const std::filesystem::path& directory);

private:
   struct ImportOutcome;
   struct PendingCompile;

   AssetSource* FindSourceForEdit(AssetId sourceId);
   // The source whose settings are about to be set: one of the importer's kind, not being
   // compiled. Throws std::runtime_error otherwise.
   AssetSource& FindSourceForSettings(AssetId sourceId, bool isModelWanted);
   // What an import needs besides its source and the directories: shared by every import, and
   // only read while they run.
   struct ImportContext {
      const NodeRegistry& graphNodes;
      const SceneDependencyReader& readSceneDependencies;
   };

   // Reads source and the files it uses, and writes its compiled assets. Touches nothing of
   // the database, so that sources can be imported in parallel: static, taking what it needs
   // by value (and the registries, which nothing changes while it runs, by reference),
   // with its messages held back for CommitSource to log.
   static ImportOutcome ImportSource(AssetSource source, std::filesystem::path assetsDirectory, std::filesystem::path compiledDirectory, ImportContext context);
   // Applies what importing source produced: its state, error, settings and assets, the
   // result's counts and changed assets, and its import record. Logs the import's messages.
   void CommitSource(AssetSource& source, ImportOutcome outcome, CompileResult& result);
   // Queues the imports of the sources at sourceIndices, in that order, on jobs.
   void StartCompileSources(std::vector<std::size_t> sourceIndices, JobPool& jobs);
   // Commits the finished imports of m_Compile, in order, and ends it.
   CompileResult CommitCompile();
   void UpdateState(AssetSource& source);
   void RebuildAssetIndex();

   std::filesystem::path m_ProjectDirectory;
   std::filesystem::path m_AssetsDirectory;
   std::filesystem::path m_CompiledDirectory;
   std::filesystem::path m_ImportsDirectory;

   std::vector<AssetSource> m_Sources;
   std::vector<std::filesystem::path> m_OrphanedMetaFiles;
   std::vector<SourceWithoutId> m_SourcesWithoutId;
   // Every compiled asset, by id: an index into m_Sources and into its assets.
   std::unordered_map<AssetId, std::pair<std::size_t, std::size_t>> m_AssetIndex;
   // The node types graph sources are compiled with.
   NodeRegistry m_GraphNodes;
   // How scene sources are compiled. Empty if the program gave none.
   SceneDependencyReader m_ReadSceneDependencies;
   // The compile running in the background, if any. Last, so that it is destroyed (stopping
   // and waiting for its imports) before anything they use.
   std::unique_ptr<PendingCompile> m_Compile;
};

}
