using System;
using System.IO;
using System.Reflection;
using System.Runtime.Loader;

namespace Pikzel.Interop {

// The AssemblyLoadContext a game's script assembly is loaded into.
//
// It is collectible: once nothing refers to anything loaded into it (no script instances, no
// Types kept in tables, no delegates), Unload lets the garbage collector free the whole context,
// assemblies and all. That is what hot reload is built on (see ScriptRuntime.LoadGameAssembly). This assembly,
// Pikzel.Managed, is never loaded into it: a game's reference to Pikzel.Managed resolves to the
// copy the engine already loaded, so the game's scripts derive from the same Script class the
// engine creates them through, and the engine's side outlives every game context.
//
// The game's other dependencies (NuGet packages, other projects) are found the way .NET finds an
// application's: from the deps.json written beside the game assembly, by an
// AssemblyDependencyResolver. Framework assemblies (System.*) are left to the default context,
// which already has them.
internal sealed class GameLoadContext : AssemblyLoadContext {
   private static readonly AssemblyName s_engineAssembly = typeof(Script).Assembly.GetName();

   private readonly AssemblyDependencyResolver _resolver;

   public GameLoadContext(string assemblyPath)
   : base($"Game scripts ({Path.GetFileName(assemblyPath)})", isCollectible: true) {
      _resolver = new AssemblyDependencyResolver(assemblyPath);
   }


   // Loads the game assembly itself from memory rather than from its file, so the file is not
   // locked, and can be rebuilt while the engine runs. Its symbols are loaded too, if they are
   // there, for file names and line numbers in exception stack traces.
   public Assembly LoadGameAssembly(string assemblyPath) {
      using var assembly = new MemoryStream(File.ReadAllBytes(assemblyPath));
      string symbolsPath = Path.ChangeExtension(assemblyPath, ".pdb");
      if (!File.Exists(symbolsPath)) {
         return LoadFromStream(assembly);
      }
      using var symbols = new MemoryStream(File.ReadAllBytes(symbolsPath));
      return LoadFromStream(assembly, symbols);
   }


   protected override Assembly? Load(AssemblyName name) {
      if (AssemblyName.ReferenceMatchesDefinition(name, s_engineAssembly)) {
         return typeof(Script).Assembly;
      }
      // Null falls back to the default context: the framework's assemblies.
      string? path = _resolver.ResolveAssemblyToPath(name);
      return path != null ? LoadFromAssemblyPath(path) : null;
   }


   protected override IntPtr LoadUnmanagedDll(string name) {
      string? path = _resolver.ResolveUnmanagedDllToPath(name);
      return path != null ? LoadUnmanagedDllFromPath(path) : IntPtr.Zero;
   }
}

}
