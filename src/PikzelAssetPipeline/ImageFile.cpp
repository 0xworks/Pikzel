#include "PikzelAssetPipeline/ImageFile.h"
#include "Pikzel/Renderer/Texture.h"

// stb_image is a single-header library: exactly one source file defines
// STB_IMAGE_IMPLEMENTATION before including it, which compiles the implementation there.
// Only the decoders the engine needs are built (PNG and JPEG for glTF, TGA as well for FBX,
// Radiance HDR for environment maps), and only decoding from memory.
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_TGA
#define STBI_ONLY_HDR
#define STBI_NO_STDIO
#include <stb_image.h>

// stb_image_write, its encoding counterpart, likewise compiled here once. Only PNG is used, for
// pictures the editor saves (see EncodePng), written to memory rather than to a file so that
// files are written the engine's way (Filesystem::WriteFile), with its handling of paths.
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include <stb_image_write.h>

// Likewise dds-ktx, compiled here once. It asserts when a file is shorter than its header
// says, before reporting the missing data as a null pointer. A malformed file is bad input
// rather than a programming error, so the assertion is disabled and DecodeDds checks every
// level itself.
#define DDSKTX_IMPLEMENT
#define ddsktx_assert(condition) ((void)0)
#include <dds-ktx.h>

#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstring>
#include <format>
#include <memory>
#include <stdexcept>
#include <utility>

namespace Pikzel {

namespace {

// Of the RGBA8 images that files are decoded to.
constexpr uint32_t s_Channels = 4;


bool
IsDds(const std::span<const std::byte> fileData) {
   return fileData.size() >= 4 && std::memcmp(fileData.data(), "DDS ", 4) == 0;
}


// Reads a DDS file's mip levels as they are stored. The texel data is copied, not decoded:
// the GPU decodes block-compressed formats itself (see ImageFormat).
ImageData
DecodeDds(const std::span<const std::byte> fileData, const ColorSpace colorSpace) {
   const int fileSize = static_cast<int>(fileData.size());
   ddsktx_texture_info info = {};
   ddsktx_error error = {};
   if (!ddsktx_parse(&info, fileData.data(), fileSize, &error)) {
      throw std::runtime_error(std::format("Failed to read DDS file: {}", error.msg));
   }
   if ((info.flags & DDSKTX_TEXTURE_FLAG_CUBEMAP) || (info.flags & DDSKTX_TEXTURE_FLAG_VOLUME) || info.num_layers > 1) {
      throw std::runtime_error("Only 2D DDS images are supported, not cube maps, arrays or volumes");
   }

   ImageData image;
   image.colorSpace = colorSpace;
   bool isBgra = false;
   switch (info.format) {
      case DDSKTX_FORMAT_BC1:
         image.format = ImageFormat::BC1;
         break;
      case DDSKTX_FORMAT_BC3:
         image.format = ImageFormat::BC3;
         break;
      case DDSKTX_FORMAT_BC4:
         image.format = ImageFormat::BC4;
         break;
      case DDSKTX_FORMAT_BC5:
         image.format = ImageFormat::BC5;
         break;
      case DDSKTX_FORMAT_BC7:
         image.format = ImageFormat::BC7;
         break;
      case DDSKTX_FORMAT_RGBA8:
         image.format = ImageFormat::RGBA8;
         break;
      case DDSKTX_FORMAT_BGRA8:
         image.format = ImageFormat::RGBA8;
         isBgra = true;
         break;
      default:
         throw std::runtime_error(std::format("DDS format {} is not supported", ddsktx_format_str(info.format)));
   }
   image.width = static_cast<uint32_t>(info.width);
   image.height = static_cast<uint32_t>(info.height);
   image.mipCount = std::min(static_cast<uint32_t>(info.num_mips), GetFullMipCount(image.width, image.height));

   if (IsBlockCompressed(image.format) && (image.width % 4 != 0 || image.height % 4 != 0)) {
      // D3D12 requires the full-size level of a block-compressed texture to be whole blocks.
      // An image of at most 4x4 texels with no smaller levels is a single block either way,
      // so it can simply be treated as 4x4: such images are placeholders (a flat normal map,
      // a constant color), and sampling the block's padding instead of stretching its used
      // texels makes no difference to them. Anything larger cannot be fixed without
      // decompressing it.
      if (image.width > 4 || image.height > 4 || image.mipCount > 1) {
         throw std::runtime_error(std::format("A {}x{} block-compressed DDS image is not a multiple of 4 texels in size, which GPUs do not all support", image.width, image.height));
      }
      image.width = 4;
      image.height = 4;
   }

   // Every level is checked to lie within the file: the header's claims cannot be trusted
   // more than the file's actual size.
   image.texels.reserve(GetImageSize(image.format, image.width, image.height, image.mipCount));
   for (uint32_t mip = 0; mip < image.mipCount; ++mip) {
      ddsktx_sub_data sub = {};
      ddsktx_get_sub(&info, &sub, fileData.data(), fileSize, 0, 0, static_cast<int>(mip));
      const std::size_t expectedSize = GetImageSize(image.format, GetMipDimension(image.width, mip), GetMipDimension(image.height, mip), 1);
      // Compared as addresses, since a pointer outside the file cannot be compared with one
      // inside it.
      const auto fileBegin = reinterpret_cast<std::uintptr_t>(fileData.data());
      const auto levelBegin = reinterpret_cast<std::uintptr_t>(sub.buff);
      if (static_cast<std::size_t>(sub.size_bytes) != expectedSize || levelBegin < fileBegin || levelBegin - fileBegin > fileData.size() || fileData.size() - (levelBegin - fileBegin) < expectedSize) {
         throw std::runtime_error(std::format("DDS mip level {} is missing or truncated", mip));
      }
      const auto level = fileData.subspan(levelBegin - fileBegin, expectedSize);
      image.texels.insert(image.texels.end(), level.begin(), level.end());
   }

   if (isBgra) {
      for (std::size_t i = 0; i < image.texels.size(); i += s_Channels) {
         std::swap(image.texels[i], image.texels[i + 2]);
      }
   }
   return image;
}

}


ImageData
DecodeImage(const std::span<const std::byte> fileData, const ColorSpace colorSpace) {
   if (fileData.size() > INT_MAX) {
      throw std::runtime_error(std::format("Image file is too large to decode ({} bytes)", fileData.size()));
   }
   if (IsDds(fileData)) {
      return DecodeDds(fileData, colorSpace);
   }

   int width = 0;
   int height = 0;
   int fileChannels = 0;
   // Asking for 4 channels makes stb_image expand grey and RGB images to RGBA (with alpha
   // 255), and reduce 16-bit PNGs to 8 bits.
   stbi_uc* pixels = stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(fileData.data()), static_cast<int>(fileData.size()), &width, &height, &fileChannels, static_cast<int>(s_Channels));
   if (!pixels) {
      throw std::runtime_error(std::format("Failed to decode image: {}", stbi_failure_reason()));
   }
   const std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> owner(pixels, &stbi_image_free);

   ImageData image;
   image.width = static_cast<uint32_t>(width);
   image.height = static_cast<uint32_t>(height);
   image.mipCount = 1;
   image.colorSpace = colorSpace;
   const auto* bytes = reinterpret_cast<const std::byte*>(pixels);
   image.texels.assign(bytes, bytes + static_cast<std::size_t>(width) * height * s_Channels);
   return image;
}


std::vector<std::byte>
EncodePng(const ImageData& image) {
   if (image.format != ImageFormat::RGBA8 || image.width == 0 || image.height == 0 || image.width > INT_MAX / s_Channels || image.height > INT_MAX) {
      throw std::runtime_error("Only RGBA8 images can be saved as PNG");
   }
   const std::size_t levelSize = static_cast<std::size_t>(image.width) * image.height * s_Channels;
   if (image.texels.size() < levelSize) {
      throw std::runtime_error("The image has fewer texels than its size says");
   }

   // stb_image_write hands the encoded file over in pieces, to a callback.
   std::vector<std::byte> file;
   const auto append = [](void* context, void* data, const int size) {
      auto& output = *static_cast<std::vector<std::byte>*>(context);
      const auto* bytes = static_cast<const std::byte*>(data);
      output.insert(output.end(), bytes, bytes + size);
   };
   const int width = static_cast<int>(image.width);
   const int height = static_cast<int>(image.height);
   const int rowPitch = width * static_cast<int>(s_Channels);
   if (stbi_write_png_to_func(append, &file, width, height, static_cast<int>(s_Channels), image.texels.data(), rowPitch) == 0) {
      throw std::runtime_error("Failed to encode PNG image");
   }
   return file;
}


HdrImageData
DecodeHdrImage(const std::span<const std::byte> fileData) {
   if (fileData.size() > INT_MAX) {
      throw std::runtime_error(std::format("Image file is too large to decode ({} bytes)", fileData.size()));
   }
   const auto* data = reinterpret_cast<const stbi_uc*>(fileData.data());
   const auto size = static_cast<int>(fileData.size());

   // stb_image would also convert an ordinary image to floats, by undoing an assumed gamma,
   // but an 8-bit image cannot hold the range of light an environment map needs.
   if (!stbi_is_hdr_from_memory(data, size)) {
      throw std::runtime_error("Not a Radiance HDR image");
   }

   int width = 0;
   int height = 0;
   int fileChannels = 0;
   float* pixels = stbi_loadf_from_memory(data, size, &width, &height, &fileChannels, static_cast<int>(s_Channels));
   if (!pixels) {
      throw std::runtime_error(std::format("Failed to decode HDR image: {}", stbi_failure_reason()));
   }
   const std::unique_ptr<float, decltype(&stbi_image_free)> owner(pixels, &stbi_image_free);

   HdrImageData image;
   image.width = static_cast<uint32_t>(width);
   image.height = static_cast<uint32_t>(height);
   image.texels.assign(pixels, pixels + static_cast<std::size_t>(width) * height * s_Channels);
   return image;
}

}
