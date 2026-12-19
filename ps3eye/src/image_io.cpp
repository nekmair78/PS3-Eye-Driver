#include "image_io.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace ps3eye {

namespace {

std::string lowercaseExtension(const std::string &path)
{
    const size_t dot = path.find_last_of('.');
    if (dot == std::string::npos)
        return {};
    std::string ext = path.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext;
}

void jpegWriteCallback(void *context, void *data, int size)
{
    auto *out = static_cast<std::vector<uint8_t> *>(context);
    const auto *bytes = static_cast<const uint8_t *>(data);
    out->insert(out->end(), bytes, bytes + size);
}

// Produces tightly packed RGB (3 bytes per pixel) from any supported colour
// format. For Format::Bayer, returns an empty vector.
std::vector<uint8_t> toRgb(const uint8_t *pixels, int width, int height,
                           Format sourceFormat, int &components)
{
    const size_t count = static_cast<size_t>(width) * height;
    std::vector<uint8_t> rgb;
    rgb.reserve(count * 3);
    switch (sourceFormat) {
    case Format::RGB:
        rgb.assign(pixels, pixels + count * 3);
        break;
    case Format::BGR:
        for (size_t i = 0; i < count; i++) {
            rgb.push_back(pixels[i * 3 + 2]);
            rgb.push_back(pixels[i * 3 + 1]);
            rgb.push_back(pixels[i * 3 + 0]);
        }
        break;
    case Format::RGBA:
        for (size_t i = 0; i < count; i++) {
            rgb.push_back(pixels[i * 4 + 0]);
            rgb.push_back(pixels[i * 4 + 1]);
            rgb.push_back(pixels[i * 4 + 2]);
        }
        break;
    case Format::BGRA:
        for (size_t i = 0; i < count; i++) {
            rgb.push_back(pixels[i * 4 + 2]);
            rgb.push_back(pixels[i * 4 + 1]);
            rgb.push_back(pixels[i * 4 + 0]);
        }
        break;
    case Format::Gray:
        return {};
    case Format::Bayer:
        return {};
    }
    components = 3;
    return rgb;
}

} // namespace

bool saveImage(const std::string &path, const uint8_t *pixels, int width, int height,
               Format sourceFormat, int quality)
{
    if (!pixels || width <= 0 || height <= 0)
        return false;
    if (quality < 1)
        quality = 1;
    if (quality > 100)
        quality = 100;

    const std::string ext = lowercaseExtension(path);
    int components = 0;
    if (sourceFormat == Format::Gray) {
        components = 1;
        if (ext == ".png")
            return stbi_write_png(path.c_str(), width, height, 1, pixels, width) != 0;
        if (ext == ".bmp")
            return stbi_write_bmp(path.c_str(), width, height, 1, pixels) != 0;
        if (ext == ".jpg" || ext == ".jpeg")
            return stbi_write_jpg(path.c_str(), width, height, 1, pixels, quality) != 0;
        return false;
    }

    std::vector<uint8_t> rgb = toRgb(pixels, width, height, sourceFormat, components);
    if (rgb.empty())
        return false;
    if (ext == ".png")
        return stbi_write_png(path.c_str(), width, height, 3, rgb.data(), width * 3) != 0;
    if (ext == ".bmp")
        return stbi_write_bmp(path.c_str(), width, height, 3, rgb.data()) != 0;
    if (ext == ".jpg" || ext == ".jpeg")
        return stbi_write_jpg(path.c_str(), width, height, 3, rgb.data(), quality) != 0;
    return false;
}

bool encodeJpeg(const uint8_t *rgb, int width, int height, int quality,
                std::vector<uint8_t> &out)
{
    out.clear();
    if (!rgb || width <= 0 || height <= 0)
        return false;
    if (quality < 1)
        quality = 1;
    if (quality > 100)
        quality = 100;
    out.reserve(static_cast<size_t>(width) * height / 2);
    return stbi_write_jpg_to_func(jpegWriteCallback, &out, width, height, 3, rgb,
                                  quality) != 0 &&
           !out.empty();
}

} // namespace ps3eye
