// PS3 Eye (PlayStation Eye) userspace driver for Windows.
//
// Initialization tables, capture protocol handling and the debayer algorithm
// are derived from PS3EYEDriver (https://github.com/opentrack/PS3EYEDriver)
// and the Linux gspca_ov534 driver:
//   Copyright (C) 2008 Antonio Ospite
//   Copyright (C) 2008 Jim Paris
//   Copyright (C) 2009 Jean-Francois Moine
//   PS3 Eye enhancements by Richard Kaswy and Max Thrun
// Those parts are licensed under GPL-2.0-or-later. This project as a whole is
// distributed under GPL-3.0-or-later (see LICENSE and THIRD_PARTY_NOTICES.md).

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "ps3eye/ps3eye.hpp"

#include <windows.h>
#include <setupapi.h>
#include <winusb.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace ps3eye {

namespace {

const GUID kDeviceInterfaceGuid = {
    0x6e3a21d4, 0x3f5b, 0x4c2e, {0x9d, 0x8a, 0x2b, 0x7c, 0x1e, 0x4f, 0x5a, 0x6d}};

constexpr uint8_t kRegAddress = 0xf1;
constexpr uint8_t kRegSubaddr = 0xf2;
constexpr uint8_t kRegWrite = 0xf3;
constexpr uint8_t kRegRead = 0xf4;
constexpr uint8_t kRegOperation = 0xf5;
constexpr uint8_t kRegStatus = 0xf6;

constexpr uint8_t kOpWrite3 = 0x37;
constexpr uint8_t kOpWrite2 = 0x33;
constexpr uint8_t kOpRead2 = 0xf9;

constexpr size_t kTransferSize = 65536;
constexpr int kPayloadSize = 2048;
constexpr size_t kMaxQueuedFrames = 4;
constexpr int kDefaultTimeoutMs = 1000;
constexpr ULONG kPipeTimeoutMs = 500;

constexpr uint8_t kUvcStreamErr = 1 << 6;
constexpr uint8_t kUvcStreamPts = 1 << 2;
constexpr uint8_t kUvcStreamEof = 1 << 1;
constexpr uint8_t kUvcStreamFid = 1 << 0;

struct Rate {
    int fps;
    uint8_t r11;
    uint8_t r0d;
    uint8_t re5;
};

// VGA (640x480) rates. Values match PS3EYEDriver / Linux gspca_ov534.
constexpr Rate kRatesVga[] = {
    {83, 0x01, 0xc1, 0x02}, // 83 fps: video is partly corrupt on some cameras
    {75, 0x01, 0x81, 0x02},
    {60, 0x00, 0x41, 0x04},
    {50, 0x01, 0x41, 0x02},
    {40, 0x02, 0xc1, 0x04},
    {30, 0x04, 0x81, 0x02},
    {15, 0x03, 0x41, 0x04},
};

// QVGA (320x240) rates.
constexpr Rate kRatesQvga[] = {
    {290, 0x00, 0xc1, 0x04}, // highest rates are partly corrupt on some cameras
    {205, 0x01, 0xc1, 0x02},
    {187, 0x01, 0x81, 0x02},
    {150, 0x00, 0x41, 0x04},
    {137, 0x02, 0xc1, 0x02},
    {125, 0x01, 0x41, 0x02},
    {100, 0x02, 0xc1, 0x04},
    {90, 0x03, 0x81, 0x02},
    {75, 0x04, 0x81, 0x02},
    {60, 0x04, 0xc1, 0x04},
    {50, 0x04, 0x41, 0x02},
    {40, 0x06, 0x81, 0x03},
    {37, 0x03, 0x41, 0x04},
    {30, 0x04, 0x41, 0x04},
};

constexpr uint8_t kOv534Init[][2] = {
    {0xe7, 0x3a},
    {kRegAddress, 0x42}, // select OV772x sensor
    {0x92, 0x01},
    {0x93, 0x18},
    {0x94, 0x10},
    {0x95, 0x10},
    {0xe2, 0x00},
    {0xe7, 0x3e},
    {0x96, 0x00},
    {0x97, 0x20},
    {0x97, 0x20},
    {0x97, 0x20},
    {0x97, 0x0a},
    {0x97, 0x3f},
    {0x97, 0x4a},
    {0x97, 0x20},
    {0x97, 0x15},
    {0x97, 0x0b},
    {0x8e, 0x40},
    {0x1f, 0x81},
    {0xc0, 0x50},
    {0xc1, 0x3c},
    {0xc2, 0x01},
    {0xc3, 0x01},
    {0x50, 0x89},
    {0x88, 0x08},
    {0x8d, 0x00},
    {0x8e, 0x00},
    {0x1c, 0x00}, // video data start (V_FMT)
    {0x1d, 0x00}, // RAW8 mode
    {0x1d, 0x02}, // payload size 0x0200 * 4 = 2048 bytes
    {0x1d, 0x00},
    {0x1d, 0x01}, // frame size = 0x012c00 * 4 = 307200 bytes (640x480x1)
    {0x1d, 0x2c},
    {0x1d, 0x00},
    {0x1c, 0x0a}, // video data start (V_CNTL0)
    {0x1d, 0x08}, // turn on UVC header
    {0x1d, 0x0e},
    {0x34, 0x05},
    {0xe3, 0x04},
    {0x89, 0x00},
    {0x76, 0x00},
    {0xe7, 0x2e},
    {0x31, 0xf9},
    {0x25, 0x42},
    {0x21, 0xf0},
    {0xe5, 0x04},
};

constexpr uint8_t kOv772xInit[][2] = {
    {0x12, 0x80}, // reset
    {0x3d, 0x00},
    {0x12, 0x01},
    {0x11, 0x01}, // processed Bayer RAW (8 bit)
    {0x14, 0x40},
    {0x15, 0x00},
    {0x63, 0xaa},
    {0x64, 0x87},
    {0x66, 0x00},
    {0x67, 0x02},
    {0x17, 0x26},
    {0x18, 0xa0},
    {0x19, 0x07},
    {0x1a, 0xf0},
    {0x29, 0xa0},
    {0x2a, 0x00},
    {0x2c, 0xf0},
    {0x20, 0x10},
    {0x4e, 0x0f},
    {0x3e, 0xf3},
    {0x0d, 0x41},
    {0x32, 0x00},
    {0x13, 0xf0},
    {0x22, 0x7f},
    {0x23, 0x03},
    {0x24, 0x40},
    {0x25, 0x30},
    {0x26, 0xa1},
    {0x2a, 0x00},
    {0x2b, 0x00},
    {0x13, 0xf7},
    {0x0c, 0xc0},
    {0x11, 0x00},
    {0x0d, 0x41},
    {0x8e, 0x00},
};

constexpr uint8_t kBridgeStartVga[][2] = {
    {0x1c, 0x00},
    {0x1d, 0x00},
    {0x1d, 0x02},
    {0x1d, 0x00},
    {0x1d, 0x01},
    {0x1d, 0x2c},
    {0x1d, 0x00},
    {0xc0, 0x50},
    {0xc1, 0x3c},
};

constexpr uint8_t kSensorStartVga[][2] = {
    {0x12, 0x01},
    {0x17, 0x26},
    {0x18, 0xa0},
    {0x19, 0x07},
    {0x1a, 0xf0},
    {0x29, 0xa0},
    {0x2c, 0xf0},
    {0x65, 0x20},
};

constexpr uint8_t kBridgeStartQvga[][2] = {
    {0x1c, 0x00},
    {0x1d, 0x00},
    {0x1d, 0x02},
    {0x1d, 0x00},
    {0x1d, 0x00},
    {0x1d, 0x4b},
    {0x1d, 0x00},
    {0xc0, 0x28},
    {0xc1, 0x1e},
};

constexpr uint8_t kSensorStartQvga[][2] = {
    {0x12, 0x41},
    {0x17, 0x3f},
    {0x18, 0x50},
    {0x19, 0x03},
    {0x1a, 0x78},
    {0x29, 0x50},
    {0x2c, 0x78},
    {0x65, 0x2f},
};

size_t formatChannels(Format fmt)
{
    switch (fmt) {
    case Format::Bayer:
    case Format::Gray:
        return 1;
    case Format::BGR:
    case Format::RGB:
        return 3;
    case Format::BGRA:
    case Format::RGBA:
        return 4;
    }
    return 0;
}

template <int C>
inline void setAlpha(uint8_t *destGreen)
{
    if constexpr (C == 4)
        destGreen[2] = 255;
}

// Bayer (GRBG, shifted one pixel) to RGB/BGR conversion. Ported from
// PS3EYEDriver (GPLv2-or-later, derived from the Linux gspca_ov534 driver).
template <int C, bool InBGR>
void debayerRgb(int W, int H, const uint8_t *input, uint8_t *buf, bool flipV)
{
    const int swap_br = InBGR ? 1 : -1;
    const int source_stride = W;
    const int dest_stride = W * C;
    const uint8_t *source_row = input;
    uint8_t *dest_row = buf + dest_stride + C + 1;

    for (int y = 0; y < H - 2; source_row += source_stride, dest_row += dest_stride, ++y) {
        const uint8_t *source = source_row;
        const uint8_t *source_end = source + (source_stride - 2);
        uint8_t *dest = dest_row;

        if (y % 2 == static_cast<int>(flipV)) {
            // Row starting with green.
            dest[-1 * swap_br] = (source[source_stride] + source[source_stride + 2] + 1) >> 1;
            dest[0] = source[source_stride + 1];
            dest[1 * swap_br] = (source[1] + source[source_stride * 2 + 1] + 1) >> 1;
            setAlpha<C>(dest);

            source++;
            dest += C;

            for (; source <= source_end - 2; source += 2, dest += C * 2) {
                uint8_t *cur_pixel = dest;
                cur_pixel[-1 * swap_br] = source[source_stride + 1];
                cur_pixel[0] = (source[1] + source[source_stride] + source[source_stride + 2] +
                                source[source_stride * 2 + 1] + 2) >> 2;
                cur_pixel[1 * swap_br] = (source[0] + source[2] + source[source_stride * 2] +
                                          source[source_stride * 2 + 2] + 2) >> 2;
                setAlpha<C>(cur_pixel);

                uint8_t *next_pixel = cur_pixel + C;
                next_pixel[-1 * swap_br] =
                    (source[source_stride + 1] + source[source_stride + 3] + 1) >> 1;
                next_pixel[0] = source[source_stride + 2];
                next_pixel[1 * swap_br] =
                    (source[2] + source[source_stride * 2 + 2] + 1) >> 1;
                setAlpha<C>(next_pixel);
            }
        } else {
            // Row starting with red/blue.
            for (; source <= source_end - 2; source += 2, dest += C * 2) {
                uint8_t *cur_pixel = dest;
                cur_pixel[-1 * swap_br] = (source[0] + source[2] + source[source_stride * 2] +
                                           source[source_stride * 2 + 2] + 2) >> 2;
                cur_pixel[0] = (source[1] + source[source_stride] + source[source_stride + 2] +
                                source[source_stride * 2 + 1] + 2) >> 2;
                cur_pixel[1 * swap_br] = source[source_stride + 1];
                setAlpha<C>(cur_pixel);

                uint8_t *next_pixel = cur_pixel + C;
                next_pixel[-1 * swap_br] =
                    (source[2] + source[source_stride * 2 + 2] + 1) >> 1;
                next_pixel[0] = source[source_stride + 2];
                next_pixel[1 * swap_br] =
                    (source[source_stride + 1] + source[source_stride + 3] + 1) >> 1;
                setAlpha<C>(next_pixel);
            }
        }

        if (source < source_end) {
            dest[-1 * swap_br] = source[source_stride + 1];
            dest[0] = (source[1] + source[source_stride] + source[source_stride + 2] +
                       source[source_stride * 2 + 1] + 2) >> 2;
            dest[1 * swap_br] = (source[0] + source[2] + source[source_stride * 2] +
                                 source[source_stride * 2 + 2] + 2) >> 2;
            setAlpha<C>(dest);
        }

        // Fill the first and last pixels of the row by copying their neighbours.
        uint8_t *first_pixel = dest_row - C;
        first_pixel[-1 * swap_br] = dest_row[-1 * swap_br];
        first_pixel[0] = dest_row[0];
        first_pixel[1 * swap_br] = dest_row[1 * swap_br];
        setAlpha<C>(first_pixel);

        uint8_t *last_pixel = dest_row + (W - 2) * C;
        uint8_t *second_to_last_pixel = last_pixel - C;
        last_pixel[-1 * swap_br] = second_to_last_pixel[-1 * swap_br];
        last_pixel[0] = second_to_last_pixel[0];
        last_pixel[1 * swap_br] = second_to_last_pixel[1 * swap_br];
        setAlpha<C>(last_pixel);
    }

    for (int i = 0; i < dest_stride; i++) {
        buf[i] = buf[i + dest_stride];
        buf[i + (H - 1) * dest_stride] = buf[i + (H - 2) * dest_stride];
    }
}

void debayerGray(int W, int H, const uint8_t *input, uint8_t *buf)
{
    const int source_stride = W;
    const int dest_stride = W;
    const uint8_t *source_row = input;
    uint8_t *dest_row = buf + dest_stride + 1;

    for (int y = 0; y < H - 2; source_row += source_stride, dest_row += dest_stride, ++y) {
        const uint8_t *source = source_row;
        const uint8_t *source_end = source + (source_stride - 2);
        uint8_t *dest = dest_row;
        uint32_t R, G, B;

        if (y % 2 == 0) {
            B = (source[source_stride] + source[source_stride + 2] + 1) >> 1;
            G = source[source_stride + 1];
            R = (source[1] + source[source_stride * 2 + 1] + 1) >> 1;
            *dest = static_cast<uint8_t>((R * 77 + G * 151 + B * 28) >> 8);

            source++;
            dest++;

            for (; source <= source_end - 2; source += 2, dest += 2) {
                B = source[source_stride + 1];
                G = (source[1] + source[source_stride] + source[source_stride + 2] +
                     source[source_stride * 2 + 1] + 2) >> 2;
                R = (source[0] + source[2] + source[source_stride * 2] +
                     source[source_stride * 2 + 2] + 2) >> 2;
                dest[0] = static_cast<uint8_t>((R * 77 + G * 151 + B * 28) >> 8);

                B = (source[source_stride + 1] + source[source_stride + 3] + 1) >> 1;
                G = source[source_stride + 2];
                R = (source[2] + source[source_stride * 2 + 2] + 1) >> 1;
                dest[1] = static_cast<uint8_t>((R * 77 + G * 151 + B * 28) >> 8);
            }
        } else {
            for (; source <= source_end - 2; source += 2, dest += 2) {
                B = (source[0] + source[2] + source[source_stride * 2] +
                     source[source_stride * 2 + 2] + 2) >> 2;
                G = (source[1] + source[source_stride] + source[source_stride + 2] +
                     source[source_stride * 2 + 1] + 2) >> 2;
                R = source[source_stride + 1];
                dest[0] = static_cast<uint8_t>((R * 77 + G * 151 + B * 28) >> 8);

                B = (source[2] + source[source_stride * 2 + 2] + 1) >> 1;
                G = source[source_stride + 2];
                R = (source[source_stride + 1] + source[source_stride + 3] + 1) >> 1;
                dest[1] = static_cast<uint8_t>((R * 77 + G * 151 + B * 28) >> 8);
            }
        }

        if (source < source_end) {
            B = source[source_stride + 1];
            G = (source[1] + source[source_stride] + source[source_stride + 2] +
                 source[source_stride * 2 + 1] + 2) >> 2;
            R = (source[0] + source[2] + source[source_stride * 2] +
                 source[source_stride * 2 + 2] + 2) >> 2;
            dest[0] = static_cast<uint8_t>((R * 77 + G * 151 + B * 28) >> 8);
        }

        uint8_t *first_pixel = dest_row - 1;
        first_pixel[0] = dest_row[0];

        uint8_t *last_pixel = dest_row + (W - 2);
        uint8_t *second_to_last_pixel = last_pixel - 1;
        last_pixel[0] = second_to_last_pixel[0];
    }

    for (int i = 0; i < dest_stride; i++) {
        buf[i] = buf[i + dest_stride];
        buf[i + (H - 1) * dest_stride] = buf[i + (H - 2) * dest_stride];
    }
}

const Rate *ratesFor(Resolution res, size_t *count)
{
    if (res == Resolution::VGA) {
        *count = sizeof(kRatesVga) / sizeof(kRatesVga[0]);
        return kRatesVga;
    }
    *count = sizeof(kRatesQvga) / sizeof(kRatesQvga[0]);
    return kRatesQvga;
}

const Rate &selectRate(int requestedFps, Resolution res, size_t *countOut = nullptr)
{
    size_t count = 0;
    const Rate *rates = ratesFor(res, &count);
    if (countOut)
        *countOut = count;
    for (size_t i = 0; i < count; i++) {
        if (requestedFps >= rates[i].fps)
            return rates[i];
    }
    return rates[count - 1];
}

std::string win32Message(DWORD error)
{
    if (error == 0)
        return {};
    LPSTR buffer = nullptr;
    DWORD n = FormatMessageA(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
            FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, error, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), (LPSTR)&buffer, 0, nullptr);
    std::string message;
    if (n && buffer) {
        message.assign(buffer, n);
        while (!message.empty() && (message.back() == '\r' || message.back() == '\n' ||
                                    message.back() == ' '))
            message.pop_back();
    } else {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "Win32 error %lu", static_cast<unsigned long>(error));
        message = buf;
    }
    if (buffer)
        LocalFree(buffer);
    return message;
}

constexpr int kWidthVga = 640;
constexpr int kHeightVga = 480;
constexpr int kWidthQvga = 320;
constexpr int kHeightQvga = 240;

} // namespace

struct Camera::Impl {
    HANDLE device = INVALID_HANDLE_VALUE;
    WINUSB_INTERFACE_HANDLE winusb = nullptr;
    HANDLE controlEvent = nullptr;
    UCHAR bulkInPipe = 0;
    bool bulkInPipeFound = false;
    std::wstring path;

    Resolution resolution = Resolution::VGA;
    int requestedFps = 60;
    int activeFps = 60;
    int width = kWidthVga;
    int height = kHeightVga;
    uint16_t sensorId = 0;

    bool initialized = false;
    bool streaming = false;

    // Controls. Defaults match PS3EYEDriver.
    uint8_t gain = 20;
    uint8_t exposure = 255;
    uint8_t hue = 64;
    uint8_t brightness = 20;
    uint8_t contrast = 0;
    uint8_t blueBalance = 128;
    uint8_t redBalance = 128;
    uint8_t greenBalance = 128;
    uint8_t saturation = 0;
    uint8_t sharpness = 0;
    bool autoGain = false;
    bool awb = true;
    bool flipH = false;
    bool flipV = false;
    bool testPattern = false;

    // Capture.
    std::thread thread;
    std::atomic<bool> stopRequested{false};
    std::atomic<bool> captureFailed{false};
    std::mutex queueMutex;
    std::condition_variable queueCv;
    struct QueuedFrame {
        std::vector<uint8_t> bayer;
        uint32_t sequence = 0;
    };
    std::deque<QueuedFrame> queue;
    std::vector<uint8_t> currentFrame;
    size_t currentFrameLen = 0;
    uint32_t lastPts = 0;
    uint16_t lastFid = 0;
    enum class PacketType : uint8_t { Discard, First, Inter, Last };
    PacketType lastPacketType = PacketType::Discard;
    std::vector<uint8_t> transferBuffer;
    uint64_t nextSequence = 1;
    std::atomic<uint64_t> framesProduced{0};
    std::atomic<uint64_t> framesDropped{0};

    // Error state.
    int lastErrorCodeValue = 0;
    std::string lastErrorText;

    void clearError()
    {
        lastErrorCodeValue = 0;
        lastErrorText.clear();
    }

    void setErrorText(const std::string &text, int code = -1)
    {
        lastErrorText = text;
        lastErrorCodeValue = code;
    }

    void setWin32Error(const std::string &context, DWORD error = 0)
    {
        if (error == 0)
            error = GetLastError();
        lastErrorCodeValue = static_cast<int>(error);
        lastErrorText = context + ": " + win32Message(error);
    }

    bool hasError() const { return lastErrorCodeValue != 0; }

    bool writeRegister(uint16_t reg, uint8_t value)
    {
        if (!winusb) {
            setErrorText("device is not open", ERROR_INVALID_HANDLE);
            return false;
        }
        WINUSB_SETUP_PACKET setup{};
        setup.RequestType = 0x40; // vendor, device, host-to-device
        setup.Request = 0x01;
        setup.Value = 0;
        setup.Index = reg;
        setup.Length = 1;
        UCHAR data = value;
        return controlTransfer(setup, &data, 1);
    }

    bool readRegister(uint16_t reg, uint8_t &value)
    {
        value = 0;
        if (!winusb) {
            setErrorText("device is not open", ERROR_INVALID_HANDLE);
            return false;
        }
        WINUSB_SETUP_PACKET setup{};
        setup.RequestType = 0xc0; // vendor, device, device-to-host
        setup.Request = 0x01;
        setup.Value = 0;
        setup.Index = reg;
        setup.Length = 1;
        UCHAR data = 0;
        ULONG transferred = 0;
        if (!controlTransfer(setup, &data, 1, &transferred))
            return false;
        if (transferred != 1) {
            setErrorText("WinUsb control read: short transfer", ERROR_BAD_LENGTH);
            return false;
        }
        value = data;
        return true;
    }

    // Synchronous helper for control transfers on an overlapped WinUSB handle.
    bool controlTransfer(WINUSB_SETUP_PACKET &setup, void *data, ULONG length,
                         ULONG *transferredOut = nullptr)
    {
        if (!controlEvent || !winusb) {
            setErrorText("device is not open", ERROR_INVALID_HANDLE);
            return false;
        }
        ResetEvent(controlEvent);
        OVERLAPPED overlapped{};
        overlapped.hEvent = controlEvent;
        ULONG transferred = 0;
        BOOL ok = WinUsb_ControlTransfer(winusb, setup, static_cast<PUCHAR>(data), length,
                                         &transferred, &overlapped);
        if (!ok) {
            DWORD error = GetLastError();
            if (error != ERROR_IO_PENDING) {
                setWin32Error("WinUsb_ControlTransfer", error);
                return false;
            }
            DWORD wait = WaitForSingleObject(controlEvent, 5000);
            if (wait != WAIT_OBJECT_0) {
                CancelIoEx(device, &overlapped);
                WinUsb_GetOverlappedResult(winusb, &overlapped, &transferred, TRUE);
                setErrorText("WinUsb control transfer timed out", ERROR_TIMEOUT);
                return false;
            }
            if (!WinUsb_GetOverlappedResult(winusb, &overlapped, &transferred, FALSE)) {
                setWin32Error("WinUsb_GetOverlappedResult(control)",
                              GetLastError());
                return false;
            }
        }
        if (transferredOut)
            *transferredOut = transferred;
        return true;
    }

    bool sccbCheckStatus()
    {
        for (int attempt = 0; attempt < 5; attempt++) {
            uint8_t status = 0;
            if (!readRegister(kRegStatus, status))
                return false;
            if (status == 0x00)
                return true;
            if (status == 0x04) {
                setErrorText("SCCB operation failed (status 0x04)");
                return false;
            }
            // 0x03 = busy; anything else = retry a few times.
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        setErrorText("SCCB operation timed out");
        return false;
    }

    bool sccbWrite(uint8_t reg, uint8_t value)
    {
        if (!writeRegister(kRegSubaddr, reg) || !writeRegister(kRegWrite, value) ||
            !writeRegister(kRegOperation, kOpWrite3))
            return false;
        return sccbCheckStatus();
    }

    bool sccbRead(uint8_t reg, uint8_t &value)
    {
        value = 0;
        if (!writeRegister(kRegSubaddr, reg))
            return false;
        if (!writeRegister(kRegOperation, kOpWrite2) || !sccbCheckStatus())
            return false;
        if (!writeRegister(kRegOperation, kOpRead2) || !sccbCheckStatus())
            return false;
        return readRegister(kRegRead, value);
    }

    bool writeArray(const uint8_t (*data)[2], size_t count)
    {
        for (size_t i = 0; i < count; i++) {
            if (!writeRegister(data[i][0], data[i][1]))
                return false;
        }
        return true;
    }

    bool sccbWriteArray(const uint8_t (*data)[2], size_t count)
    {
        for (size_t i = 0; i < count; i++) {
            if (data[i][0] != 0xff) {
                if (!sccbWrite(data[i][0], data[i][1]))
                    return false;
            } else {
                uint8_t dummy = 0;
                if (!sccbRead(data[i][1], dummy))
                    return false;
                if (!sccbWrite(0xff, 0x00))
                    return false;
            }
        }
        return true;
    }

    bool setLedInternal(bool on)
    {
        uint8_t data = 0;
        if (!readRegister(0x21, data))
            return false;
        data |= 0x80;
        if (!writeRegister(0x21, data))
            return false;
        if (!readRegister(0x23, data))
            return false;
        if (on)
            data |= 0x80;
        else
            data &= ~0x80;
        if (!writeRegister(0x23, data))
            return false;
        if (!on) {
            if (!readRegister(0x21, data))
                return false;
            data &= ~0x80;
            if (!writeRegister(0x21, data))
                return false;
        }
        return true;
    }

    bool writeFrameRate()
    {
        size_t count = 0;
        const Rate &r = selectRate(activeFps, resolution, &count);
        activeFps = r.fps;
        if (!sccbWrite(0x11, r.r11) || !sccbWrite(0x0d, r.r0d) ||
            !writeRegister(0xe5, r.re5))
            return false;
        return true;
    }

    bool writeGain()
    {
        uint8_t val = gain;
        switch (val & 0x30) {
        case 0x00:
            val &= 0x0f;
            break;
        case 0x10:
            val &= 0x0f;
            val |= 0x30;
            break;
        case 0x20:
            val &= 0x0f;
            val |= 0x70;
            break;
        default:
            val &= 0x0f;
            val |= 0xf0;
            break;
        }
        return sccbWrite(0x00, val);
    }

    bool writeExposure()
    {
        return sccbWrite(0x08, static_cast<uint8_t>(exposure >> 7)) &&
               sccbWrite(0x10, static_cast<uint8_t>(exposure << 1));
    }

    bool writeAwb()
    {
        uint8_t v13 = 0, v63 = 0;
        if (!sccbRead(0x13, v13) || !sccbRead(0x63, v63))
            return false;
        if (awb) {
            v13 |= 0x02;
            v63 |= 0xc0;
        } else {
            v13 &= static_cast<uint8_t>(~0x02);
            v63 &= static_cast<uint8_t>(~0xc0);
        }
        if (!sccbWrite(0x13, v13) || !sccbWrite(0x63, v63))
            return false;
        if (!awb) {
            if (!sccbWrite(0x43, redBalance) || !sccbWrite(0x44, greenBalance) ||
                !sccbWrite(0x42, blueBalance))
                return false;
        }
        return true;
    }

    bool writeAutoGain()
    {
        uint8_t v13 = 0, v64 = 0;
        if (!sccbRead(0x13, v13) || !sccbRead(0x64, v64))
            return false;
        constexpr uint8_t mask = (1 << 0) | (1 << 2); // AEC | AGC
        if (autoGain) {
            v13 |= mask;
            v64 |= 0x03;
        } else {
            v13 &= static_cast<uint8_t>(~mask);
            v64 &= static_cast<uint8_t>(~0x03);
        }
        if (!sccbWrite(0x13, v13) || !sccbWrite(0x64, v64))
            return false;
        if (!autoGain) {
            if (!writeGain() || !writeExposure())
                return false;
        }
        return true;
    }

    bool writeBrightness() { return sccbWrite(0x9b, brightness); }
    bool writeContrast() { return sccbWrite(0x9c, contrast); }
    bool writeHue() { return sccbWrite(0x01, hue); }
    bool writeSaturation()
    {
        return sccbWrite(0xa7, saturation) && sccbWrite(0xa8, saturation);
    }
    bool writeSharpness()
    {
        return sccbWrite(0x91, sharpness) && sccbWrite(0x8e, sharpness);
    }
    bool writeBalances()
    {
        return sccbWrite(0x43, redBalance) && sccbWrite(0x44, greenBalance) &&
               sccbWrite(0x42, blueBalance);
    }
    bool writeFlip()
    {
        // Always keep the sensor in its normal orientation. Sensor-side
        // mirroring changes the Bayer phase, which would require a different
        // colour correction; requested flips are applied in software after
        // the debayer instead (see Camera::getFrame).
        uint8_t val = 0;
        if (!sccbRead(0x0c, val))
            return false;
        val &= static_cast<uint8_t>(~0xc0);
        val |= 0xc0;
        return sccbWrite(0x0c, val);
    }
    bool writeTestPattern()
    {
        uint8_t val = 0;
        if (!sccbRead(0x0c, val))
            return false;
        val &= static_cast<uint8_t>(~0x01);
        if (testPattern)
            val |= 0x01;
        return sccbWrite(0x0c, val);
    }

    bool writeAllControls()
    {
        return writeHue() && writeSaturation() && writeAwb() && writeAutoGain() &&
               writeGain() && writeExposure() && writeBrightness() && writeContrast() &&
               writeSharpness() && writeBalances() && writeFlip() && writeTestPattern();
    }

    void resetParser()
    {
        currentFrameLen = 0;
        lastPts = 0;
        lastFid = 0;
        lastPacketType = PacketType::Discard;
        if (currentFrame.size() != static_cast<size_t>(width) * height)
            currentFrame.assign(static_cast<size_t>(width) * height, 0);
    }

    void enqueueFrame()
    {
        const uint32_t sequence = static_cast<uint32_t>(nextSequence++);
        framesProduced.fetch_add(1, std::memory_order_relaxed);
        std::lock_guard<std::mutex> lock(queueMutex);
        if (queue.size() >= kMaxQueuedFrames) {
            queue.pop_front();
            framesDropped.fetch_add(1, std::memory_order_relaxed);
        }
        QueuedFrame q;
        q.bayer = currentFrame;
        q.sequence = sequence;
        queue.push_back(std::move(q));
        queueCv.notify_one();
    }

    void frameAdd(PacketType type, const uint8_t *data, size_t len)
    {
        if (type == PacketType::First) {
            currentFrameLen = 0;
        } else {
            switch (lastPacketType) {
            case PacketType::Discard:
                if (type == PacketType::Last) {
                    lastPacketType = type;
                    currentFrameLen = 0;
                }
                return;
            case PacketType::Last:
                return;
            default:
                break;
            }
        }

        if (len > 0) {
            if (currentFrameLen + len > currentFrame.size()) {
                type = PacketType::Discard;
                currentFrameLen = 0;
            } else {
                std::memcpy(currentFrame.data() + currentFrameLen, data, len);
                currentFrameLen += len;
            }
        }

        lastPacketType = type;

        if (type == PacketType::Last) {
            currentFrameLen = 0;
            enqueueFrame();
        }
    }

    void parseTransfer(const uint8_t *data, size_t len)
    {
        size_t remaining = len;
        while (remaining > 0) {
            const size_t chunk = std::min<size_t>(remaining, kPayloadSize);
            if (chunk < 12 || data[0] != 12) {
                frameAdd(PacketType::Discard, nullptr, 0);
            } else if (data[1] & kUvcStreamErr) {
                frameAdd(PacketType::Discard, nullptr, 0);
            } else if (!(data[1] & kUvcStreamPts)) {
                frameAdd(PacketType::Discard, nullptr, 0);
            } else {
                const uint32_t pts = static_cast<uint32_t>(data[2]) |
                                     (static_cast<uint32_t>(data[3]) << 8) |
                                     (static_cast<uint32_t>(data[4]) << 16) |
                                     (static_cast<uint32_t>(data[5]) << 24);
                const uint16_t fid = (data[1] & kUvcStreamFid) ? 1 : 0;
                const size_t payload = chunk - 12;

                if (pts != lastPts || fid != lastFid) {
                    if (lastPacketType == PacketType::Inter)
                        frameAdd(PacketType::Discard, nullptr, 0);
                    lastPts = pts;
                    lastFid = fid;
                    frameAdd(PacketType::First, data + 12, payload);
                } else if (data[1] & kUvcStreamEof) {
                    lastPts = 0;
                    if (currentFrameLen + payload != currentFrame.size()) {
                        frameAdd(PacketType::Discard, nullptr, 0);
                    } else {
                        frameAdd(PacketType::Last, data + 12, payload);
                    }
                } else {
                    frameAdd(PacketType::Inter, data + 12, payload);
                }
            }
            remaining -= chunk;
            data += chunk;
        }
    }

    void captureLoop()
    {
        transferBuffer.resize(kTransferSize);
        HANDLE readEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!readEvent) {
            setWin32Error("CreateEventW(capture)");
            captureFailed.store(true);
            queueCv.notify_all();
            return;
        }
        int consecutiveTimeouts = 0;
        while (!stopRequested.load(std::memory_order_relaxed)) {
            ResetEvent(readEvent);
            OVERLAPPED overlapped{};
            overlapped.hEvent = readEvent;
            ULONG transferred = 0;
            BOOL ok = WinUsb_ReadPipe(winusb, bulkInPipe, transferBuffer.data(),
                                      static_cast<ULONG>(transferBuffer.size()), &transferred,
                                      &overlapped);
            DWORD error = ok ? ERROR_SUCCESS : GetLastError();
            if (!ok && error == ERROR_IO_PENDING) {
                DWORD wait = WaitForSingleObject(readEvent, kPipeTimeoutMs + 1500);
                if (wait == WAIT_OBJECT_0) {
                    if (!WinUsb_GetOverlappedResult(winusb, &overlapped, &transferred, FALSE)) {
                        error = GetLastError();
                        ok = FALSE;
                    } else {
                        ok = TRUE;
                    }
                } else {
                    CancelIoEx(device, &overlapped);
                    WinUsb_GetOverlappedResult(winusb, &overlapped, &transferred, TRUE);
                    error = ERROR_SEM_TIMEOUT;
                    ok = FALSE;
                }
            }
            if (ok) {
                consecutiveTimeouts = 0;
                if (transferred > 0)
                    parseTransfer(transferBuffer.data(), transferred);
                continue;
            }
            if (error == ERROR_SEM_TIMEOUT || error == ERROR_TIMEOUT) {
                if (stopRequested.load(std::memory_order_relaxed))
                    break;
                if (++consecutiveTimeouts >= 10) {
                    setErrorText("Timeout waiting for video data from the camera",
                                 static_cast<int>(error));
                    captureFailed.store(true);
                    break;
                }
                continue;
            }
            if (error == ERROR_OPERATION_ABORTED || error == ERROR_CANCELLED) {
                break;
            }
            if (!stopRequested.load(std::memory_order_relaxed)) {
                setWin32Error("WinUsb_ReadPipe", error);
                captureFailed.store(true);
            }
            break;
        }
        CloseHandle(readEvent);
        queueCv.notify_all();
    }

    bool dequeueRaw(QueuedFrame &out, int timeoutMs)
    {
        std::unique_lock<std::mutex> lock(queueMutex);
        if (!queueCv.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                              [this] { return !queue.empty() || captureFailed.load(); }))
            return false;
        if (queue.empty())
            return false;
        out = std::move(queue.front());
        queue.pop_front();
        return true;
    }

    bool configurePipes()
    {
        bulkInPipeFound = false;
        for (UCHAR alt = 0; alt < 8 && !bulkInPipeFound; alt++) {
            USB_INTERFACE_DESCRIPTOR iface{};
            if (!WinUsb_QueryInterfaceSettings(winusb, alt, &iface))
                break;
            for (UCHAR i = 0; i < iface.bNumEndpoints; i++) {
                WINUSB_PIPE_INFORMATION pipe{};
                if (!WinUsb_QueryPipe(winusb, alt, i, &pipe))
                    continue;
                if (pipe.PipeType == UsbdPipeTypeBulk && (pipe.PipeId & 0x80)) {
                    if (alt != 0) {
                        if (!WinUsb_SetCurrentAlternateSetting(winusb, alt))
                            continue;
                    }
                    bulkInPipe = pipe.PipeId;
                    bulkInPipeFound = true;
                    break;
                }
            }
        }
        if (!bulkInPipeFound) {
            setErrorText("bulk IN endpoint not found on WinUSB interface");
            return false;
        }

        ULONG timeout = kPipeTimeoutMs;
        if (!WinUsb_SetPipePolicy(winusb, bulkInPipe, PIPE_TRANSFER_TIMEOUT,
                                  sizeof(timeout), &timeout)) {
            setWin32Error("WinUsb_SetPipePolicy(PIPE_TRANSFER_TIMEOUT)");
            return false;
        }
        BOOLEAN allowPartial = TRUE;
        if (!WinUsb_SetPipePolicy(winusb, bulkInPipe, ALLOW_PARTIAL_READS,
                                  sizeof(allowPartial), &allowPartial)) {
            setWin32Error("WinUsb_SetPipePolicy(ALLOW_PARTIAL_READS)");
            return false;
        }
        BOOLEAN autoClear = TRUE;
        WinUsb_SetPipePolicy(winusb, bulkInPipe, AUTO_CLEAR_STALL, sizeof(autoClear),
                             &autoClear);
        return true;
    }

    bool openPath(const std::wstring &devicePath)
    {
        close();
        clearError();
        HANDLE h = CreateFileW(devicePath.c_str(), GENERIC_READ | GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            setWin32Error("Cannot open PS3 Eye device (is the WinUSB driver installed?)");
            return false;
        }
        WINUSB_INTERFACE_HANDLE w = nullptr;
        if (!WinUsb_Initialize(h, &w)) {
            setWin32Error("WinUsb_Initialize");
            CloseHandle(h);
            return false;
        }
        device = h;
        winusb = w;
        path = devicePath;
        controlEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!controlEvent) {
            setWin32Error("CreateEventW(control)");
            WinUsb_Free(winusb);
            winusb = nullptr;
            CloseHandle(device);
            device = INVALID_HANDLE_VALUE;
            path.clear();
            return false;
        }
        if (!configurePipes()) {
            WinUsb_Free(winusb);
            winusb = nullptr;
            CloseHandle(device);
            device = INVALID_HANDLE_VALUE;
            CloseHandle(controlEvent);
            controlEvent = nullptr;
            path.clear();
            return false;
        }
        width = kWidthVga;
        height = kHeightVga;
        resolution = Resolution::VGA;
        return true;
    }

    void stopInternal()
    {
        if (!streaming)
            return;
        stopRequested.store(true, std::memory_order_relaxed);
        if (device != INVALID_HANDLE_VALUE)
            CancelIoEx(device, nullptr);
        if (thread.joinable())
            thread.join();
        // Turn the stream off and the LED off; ignore errors during shutdown.
        if (winusb) {
            writeRegister(0xe0, 0x09);
            setLedInternal(false);
            lastErrorCodeValue = 0;
            lastErrorText.clear();
        }
        streaming = false;
        captureFailed.store(false);
    }

    void close()
    {
        stopInternal();
        if (winusb) {
            WinUsb_Free(winusb);
            winusb = nullptr;
        }
        if (device != INVALID_HANDLE_VALUE) {
            CloseHandle(device);
            device = INVALID_HANDLE_VALUE;
        }
        if (controlEvent) {
            CloseHandle(controlEvent);
            controlEvent = nullptr;
        }
        path.clear();
        initialized = false;
        bulkInPipeFound = false;
        bulkInPipe = 0;
        {
            std::lock_guard<std::mutex> lock(queueMutex);
            queue.clear();
        }
        transferBuffer.clear();
        transferBuffer.shrink_to_fit();
    }
};

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

Camera::Camera() : impl_(new Impl()) {}

Camera::~Camera()
{
    if (impl_)
        impl_->close();
}

std::vector<DeviceInfo> Camera::listDevices()
{
    std::vector<DeviceInfo> result;
    HDEVINFO set = SetupDiGetClassDevsW(&kDeviceInterfaceGuid, nullptr, nullptr,
                                        DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE)
        return result;

    for (DWORD index = 0;; index++) {
        SP_DEVICE_INTERFACE_DATA interfaceData{};
        interfaceData.cbSize = sizeof(interfaceData);
        if (!SetupDiEnumDeviceInterfaces(set, nullptr, &kDeviceInterfaceGuid, index,
                                         &interfaceData))
            break;

        DWORD required = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &interfaceData, nullptr, 0, &required, nullptr);
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || required == 0)
            continue;

        std::vector<BYTE> buffer(required);
        auto *detail = reinterpret_cast<PSP_DEVICE_INTERFACE_DETAIL_DATA_W>(buffer.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        SP_DEVINFO_DATA deviceInfo{};
        deviceInfo.cbSize = sizeof(deviceInfo);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &interfaceData, detail, required, nullptr,
                                              &deviceInfo))
            continue;

        DeviceInfo info;
        info.path = detail->DevicePath;

        wchar_t name[512];
        DWORD nameType = 0;
        DWORD nameSize = sizeof(name);
        if (SetupDiGetDeviceRegistryPropertyW(set, &deviceInfo, SPDRP_FRIENDLYNAME, &nameType,
                                              reinterpret_cast<PBYTE>(name), nameSize,
                                              nullptr)) {
            info.name = name;
        } else {
            info.name = L"PlayStation Eye";
        }

        result.push_back(std::move(info));
    }
    SetupDiDestroyDeviceInfoList(set);
    return result;
}

std::vector<int> Camera::supportedFramerates(Resolution res)
{
    size_t count = 0;
    const Rate *rates = ratesFor(res, &count);
    std::vector<int> result;
    result.reserve(count);
    for (size_t i = 0; i < count; i++)
        result.push_back(rates[i].fps);
    return result;
}

int Camera::normalizeFramerate(int fps, Resolution res)
{
    return selectRate(fps, res).fps;
}

bool Camera::open(const std::wstring &devicePath)
{
    if (!devicePath.empty())
        return impl_->openPath(devicePath);
    auto devices = listDevices();
    if (devices.empty()) {
        impl_->setErrorText(
            "No PS3 Eye WinUSB device found. Install the WinUSB driver for "
            "USB\\VID_1415&PID_2000&MI_00 (driver\\ps3eye_winusb.inf).");
        return false;
    }
    return impl_->openPath(devices.front().path);
}

bool Camera::openIndex(size_t index)
{
    auto devices = listDevices();
    if (index >= devices.size()) {
        impl_->setErrorText("PS3 Eye device index out of range");
        return false;
    }
    return impl_->openPath(devices[index].path);
}

void Camera::close()
{
    impl_->close();
    impl_->clearError();
}

bool Camera::isOpen() const
{
    return impl_->winusb != nullptr;
}

bool Camera::initialize(Resolution res, int fps)
{
    Impl &d = *impl_;
    d.clearError();
    if (!d.winusb) {
        d.setErrorText("device is not open", ERROR_INVALID_HANDLE);
        return false;
    }
    if (d.streaming)
        d.stopInternal();
    d.initialized = false;
    d.sensorId = 0;
    d.resolution = res;
    d.width = (res == Resolution::VGA) ? kWidthVga : kWidthQvga;
    d.height = (res == Resolution::VGA) ? kHeightVga : kHeightQvga;
    d.requestedFps = fps;
    d.activeFps = normalizeFramerate(fps, res);
    {
        std::lock_guard<std::mutex> lock(d.queueMutex);
        d.queue.clear();
    }
    d.resetParser();

    if (!d.writeRegister(0xe7, 0x3a))
        return false;
    if (!d.writeRegister(0xe0, 0x08))
        return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    if (!d.writeRegister(kRegAddress, 0x42))
        return false;
    if (!d.sccbWrite(0x12, 0x80))
        return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));

    // Sensor probe (OV772x expected). Failure here is not fatal: the actual
    // initialization below will report any real problem.
    uint8_t hi = 0, lo = 0;
    if (d.sccbRead(0x0a, hi) && d.sccbRead(0x0b, lo))
        d.sensorId = static_cast<uint16_t>((hi << 8) | lo);
    d.clearError();

    if (!d.writeArray(kOv534Init, sizeof(kOv534Init) / sizeof(kOv534Init[0])))
        return false;
    if (!d.setLedInternal(true))
        return false;
    if (!d.sccbWriteArray(kOv772xInit, sizeof(kOv772xInit) / sizeof(kOv772xInit[0])))
        return false;
    if (!d.writeRegister(0xe0, 0x09))
        return false;
    if (!d.setLedInternal(false))
        return false;

    d.initialized = true;
    return true;
}

bool Camera::start()
{
    Impl &d = *impl_;
    d.clearError();
    if (!d.winusb || !d.initialized) {
        d.setErrorText("camera is not initialized", ERROR_INVALID_STATE);
        return false;
    }
    if (d.streaming)
        return true;

    if (d.resolution == Resolution::QVGA) {
        if (!d.writeArray(kBridgeStartQvga, sizeof(kBridgeStartQvga) / sizeof(kBridgeStartQvga[0])))
            return false;
        if (!d.sccbWriteArray(kSensorStartQvga,
                              sizeof(kSensorStartQvga) / sizeof(kSensorStartQvga[0])))
            return false;
    } else {
        if (!d.writeArray(kBridgeStartVga, sizeof(kBridgeStartVga) / sizeof(kBridgeStartVga[0])))
            return false;
        if (!d.sccbWriteArray(kSensorStartVga,
                              sizeof(kSensorStartVga) / sizeof(kSensorStartVga[0])))
            return false;
    }
    if (!d.writeFrameRate())
        return false;
    if (!d.writeAllControls())
        return false;
    if (!d.setLedInternal(true))
        return false;
    if (!d.writeRegister(0xe0, 0x00)) // start stream
        return false;

    {
        std::lock_guard<std::mutex> lock(d.queueMutex);
        d.queue.clear();
    }
    d.resetParser();
    d.stopRequested.store(false, std::memory_order_relaxed);
    d.captureFailed.store(false, std::memory_order_relaxed);
    d.streaming = true;
    try {
        d.thread = std::thread([&d] { d.captureLoop(); });
    } catch (...) {
        d.streaming = false;
        d.writeRegister(0xe0, 0x09);
        d.setErrorText("failed to start capture thread");
        return false;
    }
    return true;
}

void Camera::stop()
{
    impl_->stopInternal();
}

bool Camera::isStreaming() const
{
    return impl_->streaming;
}

bool Camera::getFrame(Frame &frame, Format fmt, int timeoutMs)
{
    Impl &d = *impl_;
    if (!d.streaming) {
        d.setErrorText("capture is not started", ERROR_INVALID_STATE);
        return false;
    }

    Impl::QueuedFrame raw;
    if (!d.dequeueRaw(raw, timeoutMs)) {
        if (d.captureFailed.load()) {
            // Keep the error set by the capture thread.
            return false;
        }
        return false;
    }

    const int W = d.width;
    const int H = d.height;
    const size_t channels = formatChannels(fmt);
    frame.width = W;
    frame.height = H;
    frame.format = fmt;
    frame.sequence = raw.sequence;
    frame.data.resize(static_cast<size_t>(W) * H * channels);

    switch (fmt) {
    case Format::Bayer:
        frame.data = std::move(raw.bayer);
        break;
    case Format::BGR:
        debayerRgb<3, true>(W, H, raw.bayer.data(), frame.data.data(), false);
        break;
    case Format::RGB:
        debayerRgb<3, false>(W, H, raw.bayer.data(), frame.data.data(), false);
        break;
    case Format::BGRA:
        debayerRgb<4, true>(W, H, raw.bayer.data(), frame.data.data(), false);
        break;
    case Format::RGBA:
        debayerRgb<4, false>(W, H, raw.bayer.data(), frame.data.data(), false);
        break;
    case Format::Gray:
        debayerGray(W, H, raw.bayer.data(), frame.data.data());
        break;
    }

    // Software mirroring (the sensor itself always runs unflipped).
    const size_t pixelBytes = formatChannels(fmt);
    if (d.flipH) {
        for (int y = 0; y < H; y++) {
            uint8_t *row = frame.data.data() + static_cast<size_t>(y) * W * pixelBytes;
            for (int x = 0; x < W / 2; x++) {
                uint8_t *a = row + static_cast<size_t>(x) * pixelBytes;
                uint8_t *b = row + static_cast<size_t>(W - 1 - x) * pixelBytes;
                for (size_t c = 0; c < pixelBytes; c++)
                    std::swap(a[c], b[c]);
            }
        }
    }
    if (d.flipV) {
        const size_t rowBytes = static_cast<size_t>(W) * pixelBytes;
        for (int y = 0; y < H / 2; y++) {
            uint8_t *a = frame.data.data() + static_cast<size_t>(y) * rowBytes;
            uint8_t *b = frame.data.data() + static_cast<size_t>(H - 1 - y) * rowBytes;
            std::swap_ranges(a, a + rowBytes, b);
        }
    }
    return true;
}

bool Camera::setFramerate(int fps)
{
    Impl &d = *impl_;
    if (d.streaming) {
        d.setErrorText("cannot change frame rate while streaming");
        return false;
    }
    d.requestedFps = fps;
    d.activeFps = normalizeFramerate(fps, d.resolution);
    return true;
}

#define PS3EYE_SIMPLE_SETTER(method, field, writer)                 \
    bool Camera::method(int value)                                  \
    {                                                               \
        Impl &d = *impl_;                                           \
        if (value < 0)                                              \
            value = 0;                                              \
        if (value > 255)                                            \
            value = 255;                                            \
        d.field = static_cast<uint8_t>(value);                      \
        if (!d.streaming)                                           \
            return true;                                            \
        d.clearError();                                             \
        return d.writer();                                          \
    }

PS3EYE_SIMPLE_SETTER(setExposure, exposure, writeExposure)
PS3EYE_SIMPLE_SETTER(setBrightness, brightness, writeBrightness)
PS3EYE_SIMPLE_SETTER(setContrast, contrast, writeContrast)
PS3EYE_SIMPLE_SETTER(setSaturation, saturation, writeSaturation)
PS3EYE_SIMPLE_SETTER(setRedBalance, redBalance, writeBalances)
PS3EYE_SIMPLE_SETTER(setGreenBalance, greenBalance, writeBalances)
PS3EYE_SIMPLE_SETTER(setBlueBalance, blueBalance, writeBalances)

#undef PS3EYE_SIMPLE_SETTER

bool Camera::setGain(int value)
{
    Impl &d = *impl_;
    if (value < 0)
        value = 0;
    if (value > 63)
        value = 63;
    d.gain = static_cast<uint8_t>(value);
    if (!d.streaming)
        return true;
    d.clearError();
    return d.writeGain();
}

bool Camera::setHue(int value)
{
    Impl &d = *impl_;
    if (value < 0)
        value = 0;
    if (value > 128)
        value = 128;
    d.hue = static_cast<uint8_t>(value);
    if (!d.streaming)
        return true;
    d.clearError();
    return d.writeHue();
}

bool Camera::setSharpness(int value)
{
    Impl &d = *impl_;
    if (value < 0)
        value = 0;
    if (value > 63)
        value = 63;
    d.sharpness = static_cast<uint8_t>(value);
    if (!d.streaming)
        return true;
    d.clearError();
    return d.writeSharpness();
}

bool Camera::setAutoGain(bool enable)
{
    Impl &d = *impl_;
    d.autoGain = enable;
    if (!d.streaming)
        return true;
    d.clearError();
    return d.writeAutoGain();
}

bool Camera::setAutoWhiteBalance(bool enable)
{
    Impl &d = *impl_;
    d.awb = enable;
    if (!d.streaming)
        return true;
    d.clearError();
    return d.writeAwb();
}

bool Camera::setFlip(bool horizontal, bool vertical)
{
    Impl &d = *impl_;
    d.flipH = horizontal;
    d.flipV = vertical;
    d.clearError();
    return true;
}

bool Camera::setTestPattern(bool enable)
{
    Impl &d = *impl_;
    d.testPattern = enable;
    if (!d.streaming)
        return true;
    d.clearError();
    return d.writeTestPattern();
}

bool Camera::setLed(bool on)
{
    Impl &d = *impl_;
    d.clearError();
    if (!d.winusb) {
        d.setErrorText("device is not open", ERROR_INVALID_HANDLE);
        return false;
    }
    return d.setLedInternal(on);
}

bool Camera::setRegister(uint16_t reg, uint8_t value)
{
    Impl &d = *impl_;
    d.clearError();
    return d.writeRegister(reg, value);
}

bool Camera::getRegister(uint16_t reg, uint8_t &value)
{
    Impl &d = *impl_;
    d.clearError();
    return d.readRegister(reg, value);
}

int Camera::width() const { return impl_->width; }
int Camera::height() const { return impl_->height; }
Resolution Camera::resolution() const { return impl_->resolution; }
int Camera::framerate() const { return impl_->activeFps; }
uint16_t Camera::sensorId() const { return impl_->sensorId; }
uint64_t Camera::framesCaptured() const { return impl_->framesProduced.load(); }
uint64_t Camera::framesDropped() const { return impl_->framesDropped.load(); }
const std::string &Camera::lastError() const { return impl_->lastErrorText; }
int Camera::lastErrorCode() const { return impl_->lastErrorCodeValue; }

} // namespace ps3eye
