#include "avi_writer.hpp"

#include "image_io.hpp"

#include <cstring>

namespace ps3eye {

AviWriter::~AviWriter()
{
    if (open_)
        close();
}

void AviWriter::writeU16(uint16_t v)
{
    const unsigned char bytes[2] = {static_cast<unsigned char>(v & 0xff),
                                    static_cast<unsigned char>((v >> 8) & 0xff)};
    file_.write(reinterpret_cast<const char *>(bytes), 2);
    pos_ += 2;
}

void AviWriter::writeU32(uint32_t v)
{
    const unsigned char bytes[4] = {static_cast<unsigned char>(v & 0xff),
                                    static_cast<unsigned char>((v >> 8) & 0xff),
                                    static_cast<unsigned char>((v >> 16) & 0xff),
                                    static_cast<unsigned char>((v >> 24) & 0xff)};
    file_.write(reinterpret_cast<const char *>(bytes), 4);
    pos_ += 4;
}

void AviWriter::writeFourCC(const char *tag)
{
    file_.write(tag, 4);
    pos_ += 4;
}

void AviWriter::writeBytes(const void *data, size_t size)
{
    file_.write(static_cast<const char *>(data), static_cast<std::streamsize>(size));
    pos_ += size;
}

void AviWriter::patchU32(uint64_t offset, uint32_t value)
{
    const unsigned char bytes[4] = {static_cast<unsigned char>(value & 0xff),
                                    static_cast<unsigned char>((value >> 8) & 0xff),
                                    static_cast<unsigned char>((value >> 16) & 0xff),
                                    static_cast<unsigned char>((value >> 24) & 0xff)};
    file_.seekp(static_cast<std::streamoff>(offset), std::ios::beg);
    file_.write(reinterpret_cast<const char *>(bytes), 4);
}

bool AviWriter::open(const std::string &path, int width, int height, int fps, int jpegQuality)
{
    if (open_)
        close();
    if (width <= 0 || height <= 0 || fps <= 0) {
        error_ = "invalid AVI dimensions or frame rate";
        return false;
    }
    width_ = width;
    height_ = height;
    fps_ = fps;
    quality_ = jpegQuality < 1 ? 1 : (jpegQuality > 100 ? 100 : jpegQuality);
    index_.clear();
    pos_ = 0;

    file_.open(path, std::ios::binary | std::ios::in | std::ios::out | std::ios::trunc);
    if (!file_) {
        error_ = "cannot create " + path;
        return false;
    }
    path_ = path;

    writeFourCC("RIFF");
    riffSizePos_ = pos_;
    writeU32(0);
    writeFourCC("AVI ");

    // LIST hdrl
    writeFourCC("LIST");
    const uint64_t hdrlSizePos = pos_;
    writeU32(0);
    writeFourCC("hdrl");

    // Main AVI header (avih)
    writeFourCC("avih");
    writeU32(56);
    writeU32(static_cast<uint32_t>(1000000 / fps));
    writeU32(static_cast<uint32_t>(width) * height * 3u * static_cast<uint32_t>(fps));
    writeU32(0);    // dwPaddingGranularity
    writeU32(0x910); // AVIF_HASINDEX | AVIF_ISINTERLEAVED | AVIF_TRUSTCKTYPE
    avihFramesPos_ = pos_;
    writeU32(0);    // dwTotalFrames (patched in close)
    writeU32(0);    // dwInitialFrames
    writeU32(1);    // dwStreams
    writeU32(static_cast<uint32_t>(width) * height * 3u);
    writeU32(static_cast<uint32_t>(width));
    writeU32(static_cast<uint32_t>(height));
    for (int i = 0; i < 4; i++)
        writeU32(0);

    // LIST strl
    writeFourCC("LIST");
    const uint64_t strlSizePos = pos_;
    writeU32(0);
    writeFourCC("strl");

    // Stream header (strh)
    writeFourCC("strh");
    writeU32(56);
    writeFourCC("vids");
    writeFourCC("MJPG");
    writeU32(0); // dwFlags
    writeU16(0); // wPriority
    writeU16(0); // wLanguage
    writeU32(0); // dwInitialFrames
    writeU32(1); // dwScale
    writeU32(static_cast<uint32_t>(fps)); // dwRate
    writeU32(0); // dwStart
    strhLengthPos_ = pos_;
    writeU32(0); // dwLength (patched in close)
    writeU32(0); // dwSuggestedBufferSize
    writeU32(0); // dwQuality
    writeU32(0); // dwSampleSize
    writeU16(0); // rcFrame.left
    writeU16(0); // rcFrame.top
    writeU16(static_cast<uint16_t>(width));  // rcFrame.right
    writeU16(static_cast<uint16_t>(height)); // rcFrame.bottom

    // Stream format (strf, BITMAPINFOHEADER)
    writeFourCC("strf");
    writeU32(40);
    writeU32(40); // biSize
    writeU32(static_cast<uint32_t>(width));
    writeU32(static_cast<uint32_t>(height));
    writeU16(1); // biPlanes
    writeU16(24); // biBitCount
    writeFourCC("MJPG");
    writeU32(static_cast<uint32_t>(width) * height * 3u); // biSizeImage
    writeU32(0); // biXPelsPerMeter
    writeU32(0); // biYPelsPerMeter
    writeU32(0); // biClrUsed
    writeU32(0); // biClrImportant

    // Patch strl size: contents start after the size field.
    patchU32(strlSizePos, static_cast<uint32_t>(pos_ - (strlSizePos + 4)));
    // Patch hdrl size.
    patchU32(hdrlSizePos, static_cast<uint32_t>(pos_ - (hdrlSizePos + 4)));

    // LIST movi
    file_.seekp(0, std::ios::end);
    writeFourCC("LIST");
    moviSizePos_ = pos_;
    writeU32(0);
    writeFourCC("movi");
    moviFourCCPos_ = pos_ - 4;

    open_ = true;
    error_.clear();
    return true;
}

bool AviWriter::addFrame(const uint8_t *rgb, int width, int height)
{
    if (!open_ || !rgb || width != width_ || height != height_) {
        error_ = "AVI frame size mismatch or file is closed";
        return false;
    }
    std::vector<uint8_t> jpeg;
    if (!encodeJpeg(rgb, width, height, quality_, jpeg)) {
        error_ = "JPEG encoding failed";
        return false;
    }
    const uint64_t chunkPos = pos_;
    writeFourCC("00dc");
    writeU32(static_cast<uint32_t>(jpeg.size()));
    writeBytes(jpeg.data(), jpeg.size());
    if (jpeg.size() & 1u)
        writeU16(0);
    index_.push_back({static_cast<uint32_t>(chunkPos - moviFourCCPos_),
                      static_cast<uint32_t>(jpeg.size())});
    if (!file_)
        error_ = "write error in AVI file";
    return static_cast<bool>(file_);
}

bool AviWriter::close()
{
    if (!open_)
        return true;
    open_ = false;

    const uint64_t idx1Start = pos_;
    writeFourCC("idx1");
    writeU32(static_cast<uint32_t>(index_.size() * 16));
    for (const IndexEntry &e : index_) {
        writeFourCC("00dc");
        writeU32(0x10); // AVIIF_KEYFRAME
        writeU32(e.offset);
        writeU32(e.size);
    }
    const uint64_t end = pos_;

    patchU32(moviSizePos_, static_cast<uint32_t>(idx1Start - (moviSizePos_ + 4)));
    patchU32(avihFramesPos_, static_cast<uint32_t>(index_.size()));
    patchU32(strhLengthPos_, static_cast<uint32_t>(index_.size()));
    patchU32(riffSizePos_, static_cast<uint32_t>(end - 8));

    file_.flush();
    const bool ok = static_cast<bool>(file_) && error_.empty();
    file_.close();
    return ok;
}

} // namespace ps3eye
