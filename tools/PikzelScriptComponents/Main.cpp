// PikzelScriptComponents: writes Pikzel.Managed's C# component wrappers from the engine's
// ComponentRegistry (see "Component access" in docs/Scripting.md).
//
//    PikzelScriptComponents <output .cs file> [<stamp file>]
//
// It registers the engine's components as the editor and PikzelRun do, and writes the C# that
// GenerateScriptComponents makes from them. The build runs it before building Pikzel.Managed, so
// the wrappers follow the components: change a component's registration, build, and the C# API
// scripts see changes with it.
//
// The output is checked in, so it is only written when it differs (line endings aside, which Git
// may have changed on checkout): an unchanged file keeps its time, and Pikzel.Managed is not
// rebuilt for nothing. The stamp file, if given, is touched every run, for the build to see that
// the generator has run.

#include "Pikzel/AI/AiSystems.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Gameplay/GameplaySystems.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/SceneComponents.h"
#include "Pikzel/Scripting/ScriptComponents.h"
#include "Pikzel/Scripting/ScriptSystem.h"

#include <algorithm>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace pk = Pikzel;

namespace {

std::string
ReadWithoutCarriageReturns(const std::filesystem::path& path) {
   std::ifstream file(path, std::ios::binary);
   std::string text{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
   std::erase(text, '\r');
   return text;
}


void
Write(const std::filesystem::path& path, const std::string& text) {
   std::ofstream file(path, std::ios::binary | std::ios::trunc);
   file << text;
   if (!file) {
      throw std::runtime_error("Could not write " + pk::Filesystem::ToUtf8(path));
   }
}

}


int
main(const int argc, char* argv[]) {
   if (argc < 2 || argc > 3) {
      std::cerr << "Usage: PikzelScriptComponents <output .cs file> [<stamp file>]\n";
      return 2;
   }
   try {
      // The same components, in the same order, as the editor and PikzelRun register.
      pk::ComponentRegistry components;
      pk::RegisterSceneComponents(components);
      pk::RegisterPhysicsComponents(components);
      pk::RegisterGameplayComponents(components);
      pk::RegisterAiComponents(components);
      pk::RegisterScriptComponents(components);

      const std::filesystem::path output = argv[1];
      const std::string text = pk::GenerateScriptComponents(components);
      if (!std::filesystem::exists(output) || ReadWithoutCarriageReturns(output) != text) {
         std::filesystem::create_directories(output.parent_path());
         Write(output, text);
         std::cout << "Wrote " << pk::Filesystem::ToUtf8(output) << "\n";
      }
      if (argc == 3) {
         Write(argv[2], {});
      }
      return 0;
   } catch (const std::exception& e) {
      std::cerr << "PikzelScriptComponents: " << e.what() << "\n";
      return 1;
   }
}
