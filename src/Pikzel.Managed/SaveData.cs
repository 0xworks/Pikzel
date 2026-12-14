using System;
using System.Diagnostics.CodeAnalysis;
using System.IO;
using System.Runtime.InteropServices;
using System.Text.Json;

using Pikzel.Interop;

namespace Pikzel {

// What a game keeps from one run to the next: best times, unlocked levels, settings. Each save is a
// value of the game's own type, kept under a name, as a JSON file of that name in the game's save
// directory:
//
//    public record Settings(float Volume, bool IsFullscreen);
//
//    SaveData.Save("Settings", new Settings(0.8f, true));
//    if (SaveData.TryLoad<Settings>("Settings", out var settings)) { ... }
//
// The value is written with System.Text.Json: its public properties, and its public fields (which
// System.Text.Json leaves out unless asked), so a plain class of fields saves as written. A record,
// a class, a struct, a list or a dictionary of them all work. The files are indented, so they can
// be read, and edited, by hand while a game is being made.
//
// Where the directory is depends on what runs the game (see "Saving data" in docs/Scripting.md):
// a packaged game's saves are in the player's own data folder (%LOCALAPPDATA%\<Game>\Saves on
// Windows), beside its log, and a project's, played in the editor or PikzelRun, are in its
// Library/Saves, so that trying a game while making it does not touch a player's saves.
//
// Saves are not stored with the scene or reset when play stops: they are files, and outlive the
// game. Delete them to start again.
//
// The calls read and write the file at once, on the calling thread. A save of a few kilobytes
// takes well under a millisecond, which is fine at a checkpoint or from a menu. They do not use
// the engine, so they work anywhere, a static constructor included, but they are not made safe to
// call for the same name from two threads at once.
public static class SaveData {
   // The longest name a save may have, which keeps its file name well inside every platform's
   // limits.
   public const int MaxNameLength = 64;

   private const string FileExtension = ".json";

   private static string? s_directory;

   // The directory the saves are in, or null if the program running the game gave none (as in a
   // test), in which case Save is refused. It is made when the first save is written.
   public static string? Directory => s_directory;

   // Writes value as the save called name, replacing any save of that name. Returns whether it was
   // written; if not (a full disk, a folder that cannot be written to), the reason is logged and
   // the save of that name, if there was one, is left as it was.
   //
   // name may hold letters, digits, '-' and '_' (see MaxNameLength): it becomes a file name, so
   // anything that could reach outside the directory, or mean something to a file system, is
   // refused with an ArgumentException, as a mistake in the script. So is a value
   // System.Text.Json cannot write, such as one that refers to itself.
   public static bool Save<T>(string name, T value) {
      string path = GetPath(name);
      // Serialised first, so that a value that cannot be written throws before anything is touched.
      byte[] json = JsonSerializer.SerializeToUtf8Bytes(value, MakeOptions());
      if (s_directory == null) {
         Log.Error($"Save '{name}' was not written: there is no save directory, as the program running the game did not set one.");
         return false;
      }

      // Written to a temporary file beside the save, which then replaces it in one rename, so that a
      // crash or a full disk part way through leaves the last save whole rather than half written
      // (the engine's Filesystem::WriteFile does the same). Flushing to the disk before the rename
      // means a power cut just after it cannot leave the new name on a file whose contents never
      // reached the disk.
      string temporary = path + ".tmp";
      try {
         System.IO.Directory.CreateDirectory(s_directory);
         using (var file = new FileStream(temporary, FileMode.Create, FileAccess.Write, FileShare.None)) {
            file.Write(json);
            file.Flush(flushToDisk: true);
         }
         File.Move(temporary, path, overwrite: true);
         return true;
      } catch (Exception exception) when (exception is IOException or UnauthorizedAccessException) {
         Log.Error($"Save '{name}' could not be written to '{path}': {exception.Message}");
         TryDelete(temporary);
         return false;
      }
   }


   // Reads the save called name into value. Returns false, with value left default, if there is no
   // such save, or if it cannot be read as a T. A save that exists but cannot be read is logged,
   // and left where it is, so a game can start afresh without losing the file: it may have been
   // written by a later version of the game, or edited by hand.
   public static bool TryLoad<T>(string name, [MaybeNullWhen(false)] out T value) {
      value = default;
      string path = GetPath(name);
      if (s_directory == null || !File.Exists(path)) {
         return false;
      }
      try {
         T? loaded = JsonSerializer.Deserialize<T>(File.ReadAllBytes(path), MakeOptions());
         if (loaded == null) {
            Log.Warn($"Save '{name}' in '{path}' holds null, not a {typeof(T).Name}.");
            return false;
         }
         value = loaded;
         return true;
      } catch (Exception exception) when (exception is IOException or UnauthorizedAccessException or JsonException or NotSupportedException) {
         Log.Warn($"Save '{name}' in '{path}' could not be read as a {typeof(T).Name}, so it is ignored: {exception.Message}");
         return false;
      }
   }


   // Whether there is a save called name.
   public static bool Exists(string name) {
      string path = GetPath(name);
      return s_directory != null && File.Exists(path);
   }


   // Deletes the save called name, if there is one. Returns false, with the reason logged, only if
   // it is there and cannot be deleted.
   public static bool Delete(string name) {
      string path = GetPath(name);
      if (s_directory == null) {
         return true;
      }
      try {
         File.Delete(path);
         return true;
      } catch (Exception exception) when (exception is IOException or UnauthorizedAccessException) {
         Log.Error($"Save '{name}' could not be deleted from '{path}': {exception.Message}");
         return false;
      }
   }


   // The file the save called name is kept in. Checks the name first, whether or not there is a
   // directory, so that a bad name is found in a test as it would be in the game.
   private static string GetPath(string name) {
      ArgumentNullException.ThrowIfNull(name);
      if (name.Length == 0 || name.Length > MaxNameLength) {
         throw new ArgumentException($"A save's name must have 1 to {MaxNameLength} characters, not {name.Length}.", nameof(name));
      }
      foreach (char c in name) {
         if (!char.IsAsciiLetterOrDigit(c) && c != '-' && c != '_') {
            throw new ArgumentException($"A save's name may hold only letters, digits, '-' and '_', so '{name}' cannot be one.", nameof(name));
         }
      }
      return Path.Combine(s_directory ?? "", name + FileExtension);
   }


   // New options for each call, rather than one shared instance, because System.Text.Json keeps
   // what it learns about each type (its properties, and the code made to read and write them) in
   // the options it was used with. Shared options kept in this assembly would hold on to the
   // game's types, and so keep the game's assembly loaded after a hot reload (see "What keeps a
   // context alive" in docs/Scripting.md). Working a type out again costs a fraction of a
   // millisecond, which a save can afford.
   private static JsonSerializerOptions MakeOptions() {
      return new JsonSerializerOptions {
         IncludeFields = true,
         WriteIndented = true,
      };
   }


   private static void TryDelete(string path) {
      try {
         File.Delete(path);
      } catch (Exception exception) when (exception is IOException or UnauthorizedAccessException) {
         // Only a leftover temporary file; the next save replaces it.
      }
   }


   // Forgets the directory as the engine shuts the managed side down, so that a host made later
   // starts with none, as the first did: the runtime, and these static fields, outlive a host.
   internal static void Release() {
      s_directory = null;
   }


   [UnmanagedCallersOnly]
   internal static unsafe ScriptResult SetDirectory(byte* path, int length) {
      try {
         string directory = Bootstrap.StringFromNative(path, length);
         s_directory = directory.Length > 0 ? directory : null;
         return ScriptResult.Success;
      } catch (Exception exception) {
         return Bootstrap.ReportException(nameof(SetDirectory), exception);
      }
   }
}

}
