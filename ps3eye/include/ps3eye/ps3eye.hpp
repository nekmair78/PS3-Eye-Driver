// PS3 Eye (PlayStation Eye) userspace driver for Windows.
//
// The camera's video interface (USB VID 1415:PID 2000, interface MI_00) must
// be bound to the WinUSB driver (see driver/ps3eye_winusb.inf). The audio
// part of the camera (MI_01) is a standard USB Audio device handled by
// Windows itself and is not touched by this library.

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace ps3eye {

enum class Resolution : uint8_t {
    VGA,  // 640x480
    QVGA, // 320x240
};

enum class Format : uint8_t {
    Bayer, // raw 8-bit Bayer (GRBG-ish, as delivered by the sensor)
    BGR,
    RGB,
    BGRA,
    RGBA,
    Gray,
};

struct DeviceInfo {
    std::wstring path; // device interface path for open()
    std::wstring name; // friendly name from Device Manager, if available
};

struct Frame {
    int width = 0;
    int height = 0;
    Format format = Format::BGR;
    std::vector<uint8_t> data;
    uint32_t sequence = 0;
};

class Camera {
public:
    static constexpr uint16_t kVendorId = 0x1415;
    static constexpr uint16_t kProductId = 0x2000;

    Camera();
    ~Camera();

    Camera(const Camera&) = delete;
    Camera& operator=(const Camera&) = delete;

    // Enumerates PlayStation Eye devices that are bound to WinUSB.
    static std::vector<DeviceInfo> listDevices();

    // Frame rates (in descending order) supported by the sensor setup used
    // by this driver. The highest VGA/QVGA rates are known to be unreliable
    // on some cameras; request a lower rate if you see corrupted frames.
    static std::vector<int> supportedFramerates(Resolution res);
    static int normalizeFramerate(int fps, Resolution res);

    // Opens a device. With an empty path the first available camera is used.
    bool open(const std::wstring& devicePath = L"");
    bool openIndex(size_t index);
    void close();
    bool isOpen() const;

    // Resets and initializes the camera for the given mode. Does not start
    // streaming. Safe to call again to change resolution/frame rate.
    bool initialize(Resolution res = Resolution::VGA, int fps = 60);

    // Starts streaming. initialize() must have been called first.
    bool start();
    void stop();
    bool isStreaming() const;

    // Blocks up to timeoutMs for the next completed frame.
    // Returns false on timeout, error, or if capture has not been started.
    bool getFrame(Frame& frame, Format fmt = Format::BGR, int timeoutMs = 1000);

    // Controls. Before streaming they only update stored values (applied by
    // start()); while streaming they are written to the camera immediately.
    bool setFramerate(int fps); // only while not streaming
    bool setAutoGain(bool enable);
    bool setGain(int value);         // 0..63
    bool setExposure(int value);     // 0..255
    bool setAutoWhiteBalance(bool enable);
    bool setRedBalance(int value);   // 0..255
    bool setGreenBalance(int value); // 0..255
    bool setBlueBalance(int value);  // 0..255
    bool setBrightness(int value);   // 0..255
    bool setContrast(int value);     // 0..255
    bool setSharpness(int value);    // 0..63
    bool setSaturation(int value);   // 0..255
    bool setHue(int value);          // 0..128 (64 = neutral)
    bool setFlip(bool horizontal, bool vertical);
    bool setTestPattern(bool enable);
    bool setLed(bool on);

    // Direct OV534 bridge register access (advanced use / diagnostics).
    bool setRegister(uint16_t reg, uint8_t value);
    bool getRegister(uint16_t reg, uint8_t& value);

    int width() const;
    int height() const;
    Resolution resolution() const;
    int framerate() const; // effective (normalized) frame rate

    uint16_t sensorId() const; // SCCB ID read during initialize(), 0 if unknown
    uint64_t framesCaptured() const;
    uint64_t framesDropped() const;

    const std::string& lastError() const;
    int lastErrorCode() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace ps3eye
