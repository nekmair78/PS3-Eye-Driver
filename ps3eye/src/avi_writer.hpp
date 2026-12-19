#pragma once

#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

namespace ps3eye {

// Minimal Motion-JPEG AVI writer (one video stream, one keyframe per frame).
class AviWriter {
public:
    AviWriter() = default;
    ~AviWriter();

    AviWriter(const AviWriter &) = delete;
    AviWriter &operator=(const AviWriter &) = delete;

    bool open(const std::string &path, int width, int height, int fps, int jpegQuality = 90);
    bool addFrame(const uint8_t *rgb, int width, int height);
    bool close();
    bool isOpen() const { return open_; }
    uint32_t frameCount() const { return static_cast<uint32_t>(index_.size()); }
    const std::string &lastError() const { return error_; }

private:
    struct IndexEntry {
        uint32_t offset;
        uint32_t size;
    };

    void writeU16(uint16_t v);
    void writeU32(uint32_t v);
    void writeFourCC(const char *tag);
    void writeBytes(const void *data, size_t size);
    void patchU32(uint64_t offset, uint32_t value);

    std::fstream file_;
    std::string path_;
    std::string error_;
    bool open_ = false;
    int width_ = 0;
    int height_ = 0;
    int fps_ = 30;
    int quality_ = 90;
    uint64_t pos_ = 0;
    uint64_t riffSizePos_ = 0;
    uint64_t avihFramesPos_ = 0;
    uint64_t strhLengthPos_ = 0;
    uint64_t moviSizePos_ = 0;
    uint64_t moviFourCCPos_ = 0;
    std::vector<IndexEntry> index_;
};

} // namespace ps3eye
