#include <phi/rhi/Types.hpp>

namespace phi::rhi {

bool isDepthFormat(Format format) {
    return format == Format::D32Float || format == Format::D24UnormS8Uint;
}

bool hasStencil(Format format) {
    return format == Format::D24UnormS8Uint;
}

u32 bytesPerPixel(Format format) {
    switch (format) {
        case Format::R8Unorm: return 1;
        case Format::R32Float:
        case Format::RG16Float:
        case Format::RGBA8Unorm:
        case Format::RGBA8Srgb:
        case Format::BGRA8Unorm:
        case Format::BGRA8Srgb:
        case Format::D32Float:
        case Format::D24UnormS8Uint: return 4;
        case Format::RGBA16Float: return 8;
        case Format::Undefined: break;
    }
    return 0;
}

u32 fullMipChainLength(u32 width, u32 height) {
    u32 levels = 1;
    for (u32 size = width > height ? width : height; size > 1; size /= 2) {
        ++levels;
    }
    return levels;
}

std::string_view formatName(Format format) {
    switch (format) {
        case Format::Undefined: return "Undefined";
        case Format::R8Unorm: return "R8Unorm";
        case Format::R32Float: return "R32Float";
        case Format::RG16Float: return "RG16Float";
        case Format::RGBA8Unorm: return "RGBA8Unorm";
        case Format::RGBA8Srgb: return "RGBA8Srgb";
        case Format::BGRA8Unorm: return "BGRA8Unorm";
        case Format::BGRA8Srgb: return "BGRA8Srgb";
        case Format::RGBA16Float: return "RGBA16Float";
        case Format::D32Float: return "D32Float";
        case Format::D24UnormS8Uint: return "D24UnormS8Uint";
    }
    return "?";
}

}  // namespace phi::rhi
