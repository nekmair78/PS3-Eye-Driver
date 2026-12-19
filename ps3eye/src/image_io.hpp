#pragma once

#include "ps3eye/ps3eye.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace ps3eye {

// Writes a single image. The source must be Format::RGB, BGR, Gray, or
// BGRA/RGBA (alpha is ignored). Format is selected by file extension:
// .png, .jpg/.jpeg, .bmp.
bool saveImage(const std::string &path, const uint8_t *pixels, int width, int height,
               Format sourceFormat, int quality = 90);

// Encodes RGB pixels as JPEG into memory.
bool encodeJpeg(const uint8_t *rgb, int width, int height, int quality,
                std::vector<uint8_t> &out);

} // namespace ps3eye
