#include "Pikzel/Renderer/Shader.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/PackFile.h"
#include "Pikzel/Renderer/GraphicsDevice.h"

#include <format>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>

namespace Pikzel {

namespace {

std::string_view
GetBytecodeExtension(const GraphicsApi api) {
   switch (api) {
      case GraphicsApi::D3D12:
         return "dxil";
      case GraphicsApi::Vulkan:
      default:
         return "spv";
   }
}


// The pack of shaders beside the executable, or null if there is none.
//
// Shaders are created in many places, by every part of the renderer that makes a pipeline, so
// the pack is opened once, the first time a shader is loaded, and kept until the program ends
// rather than passed to each of them. It is never written after it is opened, so this is not
// shared mutable state: a function-local static is initialised once even if two threads get
// here together, and any number of threads may then read the pack.
const PackFile*
FindShaderPack() {
   static const std::optional<PackFile> pack = []() -> std::optional<PackFile> {
      const std::filesystem::path path = Filesystem::GetExecutableDirectory() / ShaderPackFileName;
      if (!std::filesystem::exists(path)) {
         return std::nullopt;
      }
      return PackFile(path);
   }();
   return pack ? &*pack : nullptr;
}

}


Shader::Shader(const GraphicsDevice& device, const std::string_view name, const std::string_view entryPoint)
: m_EntryPoint(entryPoint) {
   const std::string fileName = std::format("{}.{}.{}", name, entryPoint, GetBytecodeExtension(device.GetApi()));
   if (const PackFile* pack = FindShaderPack()) {
      m_Path = pack->GetPath() / fileName;
      const std::optional<std::span<const std::byte>> bytecode = pack->Find(fileName);
      if (!bytecode) {
         throw std::runtime_error(std::format("The shader '{}' is not in '{}'", fileName, Filesystem::ToUtf8(pack->GetPath())));
      }
      m_Bytecode.assign(bytecode->begin(), bytecode->end());
   } else {
      m_Path = Filesystem::GetExecutableDirectory() / "Shaders" / fileName;
      m_Bytecode = Filesystem::ReadBinaryFile(m_Path);
   }
}


std::span<const std::byte>
Shader::GetBytecode() const {
   return m_Bytecode;
}


const std::string&
Shader::GetEntryPoint() const {
   return m_EntryPoint;
}


const std::filesystem::path&
Shader::GetPath() const {
   return m_Path;
}

}
