// PS3 Eye command line capture utility.

#include "ps3eye/ps3eye.hpp"

#include "avi_writer.hpp"
#include "image_io.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace ps3eye;

namespace {

constexpr const char *kVersion = "1.0.0";

struct Options {
    int device = 0;
    Resolution resolution = Resolution::VGA;
    int fps = 0; // 0 = command default
    bool autoGain = true;
    bool awb = true;
    int exposure = -1;
    int gain = -1;
    int brightness = -1;
    int contrast = -1;
    int sharpness = -1;
    int saturation = -1;
    int hue = -1;
    int red = -1;
    int green = -1;
    int blue = -1;
    bool flipH = false;
    bool flipV = false;
    bool testPattern = false;
    int led = -1;
    int warmupMs = 300;
    int timeoutMs = 3000;
    int frames = -1;
    double seconds = -1.0;
    int quality = 90;
    std::string ext = "png";
    bool stats = false;
};

void printUsage()
{
    std::cout <<
        "PS3 Eye CLI " << kVersion << " - PlayStation Eye (WinUSB) capture tool\n"
        "\n"
        "Usage:\n"
        "  ps3eye-cli list\n"
        "  ps3eye-cli info [--device N]\n"
        "  ps3eye-cli still <output.png|jpg|bmp> [options]\n"
        "  ps3eye-cli burst <directory> [--frames N] [--ext png|jpg|bmp] [options]\n"
        "  ps3eye-cli record <output.avi> [--seconds S | --frames N] [options]\n"
        "  ps3eye-cli bench [--seconds S | --frames N] [options]\n"
        "\n"
        "Common options:\n"
        "  --device N          camera index from 'list' (default 0)\n"
        "  --size vga|qvga     resolution: 640x480 or 320x240 (default vga)\n"
        "  --fps N             requested frame rate (camera picks nearest supported <= N)\n"
        "  --warmup MS         let exposure/WB settle before capture (default 300)\n"
        "  --timeout MS        frame timeout in ms (default 3000)\n"
        "  --auto-gain 0|1     automatic exposure/gain (default 1)\n"
        "  --awb 0|1           auto white balance (default 1)\n"
        "  --exposure N        0..255 (manual mode)\n"
        "  --gain N            0..63\n"
        "  --brightness N      0..255\n"
        "  --contrast N        0..255\n"
        "  --sharpness N       0..63\n"
        "  --saturation N      0..255\n"
        "  --hue N             0..128 (64 = neutral)\n"
        "  --red/--green/--blue N   0..255 (manual white balance)\n"
        "  --flip-h, --flip-v  flip image in hardware\n"
        "  --test-pattern      enable sensor colour bar test pattern\n"
        "  --led 0|1           camera LED (default on while streaming)\n"
        "  --quality N         JPEG/AVI quality 1..100 (default 90)\n"
        "  --stats             print frame statistics\n"
        "\n"
        "Record defaults to 30 fps unless --fps is given. Use 30 fps for VGA\n"
        "recording to leave CPU headroom for JPEG encoding.\n";
}

bool parseInt(const char *text, int &out)
{
    if (!text || !*text)
        return false;
    char *end = nullptr;
    long v = std::strtol(text, &end, 10);
    if (end == text || *end != '\0')
        return false;
    out = static_cast<int>(v);
    return true;
}

bool parseDouble(const char *text, double &out)
{
    if (!text || !*text)
        return false;
    char *end = nullptr;
    double v = std::strtod(text, &end);
    if (end == text || *end != '\0')
        return false;
    out = v;
    return true;
}

bool parseResolution(const std::string &s, Resolution &out)
{
    if (s == "vga" || s == "640x480" || s == "VGA") {
        out = Resolution::VGA;
        return true;
    }
    if (s == "qvga" || s == "320x240" || s == "QVGA") {
        out = Resolution::QVGA;
        return true;
    }
    return false;
}

bool parseOptions(int argc, char **argv, int start, Options &o, std::string &error)
{
    auto needValue = [&](int &i) -> const char * {
        if (i + 1 >= argc) {
            error = std::string("missing value for ") + argv[i];
            return nullptr;
        }
        return argv[++i];
    };

    for (int i = start; i < argc; i++) {
        const std::string arg = argv[i];
        if (arg == "--device") {
            const char *v = needValue(i);
            if (!v || !parseInt(v, o.device) || o.device < 0) {
                error = "invalid --device";
                return false;
            }
        } else if (arg == "--size") {
            const char *v = needValue(i);
            if (!v || !parseResolution(v, o.resolution)) {
                error = "invalid --size (use vga or qvga)";
                return false;
            }
        } else if (arg == "--fps") {
            const char *v = needValue(i);
            if (!v || !parseInt(v, o.fps) || o.fps <= 0) {
                error = "invalid --fps";
                return false;
            }
        } else if (arg == "--warmup") {
            const char *v = needValue(i);
            if (!v || !parseInt(v, o.warmupMs) || o.warmupMs < 0) {
                error = "invalid --warmup";
                return false;
            }
        } else if (arg == "--timeout") {
            const char *v = needValue(i);
            if (!v || !parseInt(v, o.timeoutMs) || o.timeoutMs <= 0) {
                error = "invalid --timeout";
                return false;
            }
        } else if (arg == "--auto-gain") {
            const char *v = needValue(i);
            int n = 0;
            if (!v || !parseInt(v, n)) {
                error = "invalid --auto-gain";
                return false;
            }
            o.autoGain = n != 0;
        } else if (arg == "--no-auto-gain") {
            o.autoGain = false;
        } else if (arg == "--awb") {
            const char *v = needValue(i);
            int n = 0;
            if (!v || !parseInt(v, n)) {
                error = "invalid --awb";
                return false;
            }
            o.awb = n != 0;
        } else if (arg == "--no-awb") {
            o.awb = false;
        } else if (arg == "--exposure" || arg == "--gain" || arg == "--brightness" ||
                   arg == "--contrast" || arg == "--sharpness" ||
                   arg == "--saturation" || arg == "--hue" || arg == "--red" ||
                   arg == "--green" || arg == "--blue") {
            const char *v = needValue(i);
            int n = 0;
            if (!v || !parseInt(v, n) || n < 0) {
                error = "invalid value for " + arg;
                return false;
            }
            if (arg == "--exposure") o.exposure = n;
            else if (arg == "--gain") o.gain = n;
            else if (arg == "--brightness") o.brightness = n;
            else if (arg == "--contrast") o.contrast = n;
            else if (arg == "--sharpness") o.sharpness = n;
            else if (arg == "--saturation") o.saturation = n;
            else if (arg == "--hue") o.hue = n;
            else if (arg == "--red") o.red = n;
            else if (arg == "--green") o.green = n;
            else if (arg == "--blue") o.blue = n;
        } else if (arg == "--flip-h") {
            o.flipH = true;
        } else if (arg == "--flip-v") {
            o.flipV = true;
        } else if (arg == "--test-pattern") {
            o.testPattern = true;
        } else if (arg == "--led") {
            const char *v = needValue(i);
            int n = 0;
            if (!v || !parseInt(v, n)) {
                error = "invalid --led";
                return false;
            }
            o.led = n != 0 ? 1 : 0;
        } else if (arg == "--quality") {
            const char *v = needValue(i);
            if (!v || !parseInt(v, o.quality) || o.quality < 1 || o.quality > 100) {
                error = "invalid --quality (1..100)";
                return false;
            }
        } else if (arg == "--frames") {
            const char *v = needValue(i);
            if (!v || !parseInt(v, o.frames) || o.frames <= 0) {
                error = "invalid --frames";
                return false;
            }
        } else if (arg == "--seconds") {
            const char *v = needValue(i);
            if (!v || !parseDouble(v, o.seconds) || o.seconds <= 0) {
                error = "invalid --seconds";
                return false;
            }
        } else if (arg == "--ext") {
            const char *v = needValue(i);
            if (!v) {
                error = "missing value for --ext";
                return false;
            }
            o.ext = v;
            std::transform(o.ext.begin(), o.ext.end(), o.ext.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (o.ext != "png" && o.ext != "jpg" && o.ext != "jpeg" && o.ext != "bmp") {
                error = "unsupported --ext (use png, jpg, bmp)";
                return false;
            }
        } else if (arg == "--stats") {
            o.stats = true;
        } else {
            error = "unknown option: " + arg;
            return false;
        }
    }
    return true;
}

void applyControls(Camera &cam, const Options &o)
{
    cam.setAutoGain(o.autoGain);
    cam.setAutoWhiteBalance(o.awb);
    if (o.exposure >= 0) cam.setExposure(o.exposure);
    if (o.gain >= 0) cam.setGain(o.gain);
    if (o.brightness >= 0) cam.setBrightness(o.brightness);
    if (o.contrast >= 0) cam.setContrast(o.contrast);
    if (o.sharpness >= 0) cam.setSharpness(o.sharpness);
    if (o.saturation >= 0) cam.setSaturation(o.saturation);
    if (o.hue >= 0) cam.setHue(o.hue);
    if (o.red >= 0) cam.setRedBalance(o.red);
    if (o.green >= 0) cam.setGreenBalance(o.green);
    if (o.blue >= 0) cam.setBlueBalance(o.blue);
    cam.setFlip(o.flipH, o.flipV);
    cam.setTestPattern(o.testPattern);
}

bool openAndStart(Camera &cam, const Options &o, int defaultFps)
{
    if (!cam.openIndex(static_cast<size_t>(o.device))) {
        std::cerr << "Cannot open camera " << o.device << ": " << cam.lastError() << "\n";
        return false;
    }
    const int requestedFps = o.fps > 0 ? o.fps : defaultFps;
    if (!cam.initialize(o.resolution, requestedFps)) {
        std::cerr << "Camera initialization failed: " << cam.lastError()
                  << " (code " << cam.lastErrorCode() << ")\n";
        return false;
    }
    applyControls(cam, o);
    if (!cam.start()) {
        std::cerr << "Cannot start streaming: " << cam.lastError() << "\n";
        return false;
    }
    if (o.led >= 0)
        cam.setLed(o.led != 0);
    const int actualFps = cam.framerate();
    if (requestedFps != actualFps) {
        std::cerr << "Note: requested " << requestedFps << " fps, using " << actualFps
                  << " fps\n";
    }
    if (o.warmupMs > 0) {
        // Keep consuming frames while the sensor settles so that the frame
        // queue does not overflow and "dropped" statistics stay meaningful.
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::milliseconds(o.warmupMs);
        Frame warm;
        while (std::chrono::steady_clock::now() < deadline) {
            if (!cam.getFrame(warm, Format::Bayer, o.timeoutMs)) {
                std::cerr << "Warm-up capture failed: " << cam.lastError() << "\n";
                return false;
            }
        }
    }
    return true;
}

int cmdList()
{
    auto devices = Camera::listDevices();
    if (devices.empty()) {
        std::cout << "No PS3 Eye WinUSB devices found.\n"
                     "Install the WinUSB driver for USB\\VID_1415&PID_2000&MI_00 "
                     "(scripts\\install-driver.ps1).\n";
        return 1;
    }
    std::cout << "Found " << devices.size() << " device(s):\n";
    for (size_t i = 0; i < devices.size(); i++) {
        std::wcout << L"[" << i << L"] " << devices[i].name << L"\n    "
                   << devices[i].path << L"\n";
    }
    return 0;
}

int cmdInfo(const Options &o)
{
    Camera cam;
    if (!cam.openIndex(static_cast<size_t>(o.device))) {
        std::cerr << "Cannot open camera: " << cam.lastError() << "\n";
        return 1;
    }
    if (!cam.initialize(Resolution::VGA, 60)) {
        std::cerr << "Camera initialization failed: " << cam.lastError() << "\n";
        return 1;
    }
    std::cout << "Device: " << o.device << "\n"
              << "Sensor: OV" << std::hex << cam.sensorId() << std::dec << " (ID 0x"
              << std::hex << std::setw(4) << std::setfill('0') << cam.sensorId() << std::dec
              << ")\n";
    for (Resolution res : {Resolution::VGA, Resolution::QVGA}) {
        cam.initialize(res, 60);
        std::cout << (res == Resolution::VGA ? "640x480" : "320x240") << " fps:";
        for (int fps : Camera::supportedFramerates(res))
            std::cout << " " << fps;
        std::cout << "\n";
    }
    std::cout << "Modes are selected on initialize(); before start() the camera does not "
                 "stream.\n";
    cam.close();
    return 0;
}

int cmdStill(const std::string &path, const Options &o)
{
    Camera cam;
    if (!openAndStart(cam, o, 60))
        return 1;
    Frame frame;
    if (!cam.getFrame(frame, Format::RGB, o.timeoutMs)) {
        std::cerr << "Frame capture failed: " << cam.lastError() << "\n";
        cam.stop();
        return 1;
    }
    if (!saveImage(path, frame.data.data(), frame.width, frame.height, Format::RGB,
                   o.quality)) {
        std::cerr << "Cannot write image '" << path << "' (use .png, .jpg or .bmp)\n";
        cam.stop();
        return 1;
    }
    std::cout << "Saved " << path << " (" << frame.width << "x" << frame.height
              << ", " << cam.framerate() << " fps, frame #" << frame.sequence << ")\n";
    if (o.stats) {
        std::cout << "captured=" << cam.framesCaptured() << " dropped=" << cam.framesDropped()
                  << "\n";
    }
    cam.stop();
    return 0;
}

int cmdBurst(const std::string &dir, const Options &o)
{
    const int count = o.frames > 0 ? o.frames : 10;
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) {
        std::cerr << "Cannot create directory '" << dir << "': " << ec.message() << "\n";
        return 1;
    }
    Camera cam;
    if (!openAndStart(cam, o, 60))
        return 1;
    const int droppedBefore = static_cast<int>(cam.framesDropped());
    int written = 0;
    for (int i = 0; i < count; i++) {
        Frame frame;
        if (!cam.getFrame(frame, Format::RGB, o.timeoutMs)) {
            std::cerr << "Frame capture failed at " << i << ": " << cam.lastError() << "\n";
            break;
        }
        std::ostringstream filename;
        filename << dir << "/frame_" << std::setw(6) << std::setfill('0') << (i + 1) << "."
                 << o.ext;
        if (!saveImage(filename.str(), frame.data.data(), frame.width, frame.height,
                       Format::RGB, o.quality)) {
            std::cerr << "Cannot write " << filename.str() << "\n";
            break;
        }
        written++;
    }
    std::cout << "Wrote " << written << " of " << count << " frames to " << dir << "\n";
    if (o.stats) {
        std::cout << "captured=" << cam.framesCaptured() << " dropped="
                  << (static_cast<int>(cam.framesDropped()) - droppedBefore) << "\n";
    }
    cam.stop();
    return written == count ? 0 : 1;
}

int cmdRecord(const std::string &path, const Options &o)
{
    const int defaultFps = o.fps > 0 ? o.fps : 30;
    Camera cam;
    if (!openAndStart(cam, o, 30))
        return 1;
    const int fps = cam.framerate();
    const int width = cam.width();
    const int height = cam.height();
    AviWriter writer;
    if (!writer.open(path, width, height, fps, o.quality)) {
        std::cerr << "Cannot create AVI: " << writer.lastError() << "\n";
        cam.stop();
        return 1;
    }
    const uint64_t droppedBefore = cam.framesDropped();
    const auto start = std::chrono::steady_clock::now();
    const bool limitBySeconds = o.seconds > 0;
    const int maxFrames = o.frames > 0 ? o.frames : (limitBySeconds ? 0 : fps * 5);
    const double maxSeconds = limitBySeconds ? o.seconds : 0.0;
    int written = 0;
    bool failed = false;
    while (true) {
        if (maxFrames > 0 && written >= maxFrames)
            break;
        if (limitBySeconds) {
            double elapsed = std::chrono::duration<double>(
                                 std::chrono::steady_clock::now() - start)
                                 .count();
            if (elapsed >= maxSeconds)
                break;
        }
        Frame frame;
        if (!cam.getFrame(frame, Format::RGB, o.timeoutMs)) {
            std::cerr << "Frame capture failed: " << cam.lastError() << "\n";
            failed = true;
            break;
        }
        if (!writer.addFrame(frame.data.data(), frame.width, frame.height)) {
            std::cerr << "Cannot write AVI frame: " << writer.lastError() << "\n";
            failed = true;
            break;
        }
        written++;
        if ((written % fps) == 0) {
            std::cerr << "\r" << written << " frames (" << std::fixed << std::setprecision(1)
                      << (written / double(fps)) << " s)" << std::flush;
        }
    }
    std::cerr << "\n";
    const double elapsed =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    if (!writer.close()) {
        std::cerr << "Error finishing AVI: " << writer.lastError() << "\n";
        failed = true;
    }
    const uint64_t droppedDuring = cam.framesDropped() - droppedBefore;
    std::cout << "Wrote " << written << " frames (" << width << "x" << height << " @ " << fps
              << " fps, " << elapsed << " s wall) to " << path << "\n";
    if (droppedDuring > 0) {
        std::cerr << "Warning: " << droppedDuring
                  << " frames were dropped during recording; playback timing may drift. "
                     "Use --fps 30 or lower resolution.\n";
    }
    if (o.stats) {
        std::cout << "captured=" << cam.framesCaptured() << " dropped=" << droppedDuring
                  << "\n";
    }
    cam.stop();
    return (failed || written == 0) ? 1 : 0;
}

int cmdBench(const Options &o)
{
    Camera cam;
    if (!openAndStart(cam, o, 60))
        return 1;
    const double maxSeconds = o.seconds > 0 ? o.seconds : 3.0;
    const int maxFrames = o.frames > 0 ? o.frames : 0;
    const uint64_t droppedBefore = cam.framesDropped();
    const auto start = std::chrono::steady_clock::now();
    uint64_t count = 0;
    uint64_t seqGaps = 0;
    uint32_t prevSeq = 0;
    bool failed = false;
    while (true) {
        if (maxFrames > 0 && count >= static_cast<uint64_t>(maxFrames))
            break;
        if (maxFrames == 0) {
            double elapsed = std::chrono::duration<double>(
                                 std::chrono::steady_clock::now() - start)
                                 .count();
            if (elapsed >= maxSeconds)
                break;
        }
        Frame frame;
        if (!cam.getFrame(frame, Format::Bayer, o.timeoutMs)) {
            std::cerr << "Frame capture failed after " << count
                      << " frames: " << cam.lastError() << "\n";
            failed = true;
            break;
        }
        if (prevSeq != 0 && frame.sequence != prevSeq + 1)
            seqGaps += static_cast<uint64_t>(frame.sequence - prevSeq - 1);
        prevSeq = frame.sequence;
        count++;
        if ((count % 60) == 0) {
            std::cerr << "\r" << count << " frames" << std::flush;
        }
    }
    std::cerr << "\n";
    const double elapsed =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    const uint64_t dropped = cam.framesDropped() - droppedBefore;
    std::cout << (o.resolution == Resolution::VGA ? "VGA 640x480" : "QVGA 320x240")
              << " @ " << cam.framerate() << " fps requested\n"
              << "frames=" << count << " elapsed=" << elapsed << " s delivered_fps="
              << (elapsed > 0 ? count / elapsed : 0.0) << " sequence_gaps=" << seqGaps
              << " queue_drops=" << dropped << "\n";
    if (o.stats) {
        std::cout << "captured=" << cam.framesCaptured() << " sensor=0x" << std::hex
                  << cam.sensorId() << std::dec << "\n";
    }
    cam.stop();
    return failed ? 1 : 0;
}

} // namespace

int main(int argc, char **argv)
{
    if (argc < 2) {
        printUsage();
        return 1;
    }
    const std::string command = argv[1];
    if (command == "--help" || command == "-h" || command == "help") {
        printUsage();
        return 0;
    }
    if (command == "--version" || command == "-V") {
        std::cout << "ps3eye-cli " << kVersion << "\n";
        return 0;
    }
    if (command == "list") {
        return cmdList();
    }

    Options options;
    std::string error;
    if (command == "info" || command == "still" || command == "burst" ||
        command == "record" || command == "bench") {
        int optionStart = 2;
        std::string target;
        if (command != "info" && command != "bench") {
            if (argc < 3) {
                std::cerr << "Missing output path. Use --help.\n";
                return 1;
            }
            target = argv[2];
            optionStart = 3;
        }
        if (!parseOptions(argc, argv, optionStart, options, error)) {
            std::cerr << "Error: " << error << "\n";
            return 1;
        }
        if (command == "info")
            return cmdInfo(options);
        if (command == "still")
            return cmdStill(target, options);
        if (command == "burst")
            return cmdBurst(target, options);
        if (command == "bench")
            return cmdBench(options);
        return cmdRecord(target, options);
    }

    std::cerr << "Unknown command: " << command << "\n";
    printUsage();
    return 1;
}
