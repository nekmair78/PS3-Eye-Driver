// PS3 Eye GUI: live preview, camera controls, snapshots and AVI recording.

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>

#include "ps3eye/ps3eye.hpp"

#include "avi_writer.hpp"
#include "image_io.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

using namespace ps3eye;

namespace {

constexpr int kPreviewW = 640;
constexpr int kPreviewH = 480;
constexpr int kPreviewX = 12;
constexpr int kPreviewY = 12;
constexpr int kClientW = 980;
constexpr int kClientH = 596;
constexpr int kPanelX = 668;
constexpr int kPanelW = 296;

enum : int {
    IDC_RES_COMBO = 100,
    IDC_FPS_COMBO,
    IDC_AUTOGAIN_CHECK,
    IDC_AWB_CHECK,
    IDC_FLIPH_CHECK,
    IDC_FLIPV_CHECK,
    IDC_TEST_CHECK,
    IDC_EXPOSURE_SLIDER,
    IDC_GAIN_SLIDER,
    IDC_BRIGHTNESS_SLIDER,
    IDC_CONTRAST_SLIDER,
    IDC_SHARPNESS_SLIDER,
    IDC_EXPOSURE_VALUE,
    IDC_GAIN_VALUE,
    IDC_BRIGHTNESS_VALUE,
    IDC_CONTRAST_VALUE,
    IDC_SHARPNESS_VALUE,
    IDC_SNAPSHOT_BUTTON,
    IDC_RECORD_BUTTON,
    IDC_FOLDER_BUTTON,
    IDC_STATUS_TEXT,
};

struct App {
    HWND hwnd = nullptr;
    HINSTANCE instance = nullptr;
    HFONT font = nullptr;
    RECT previewRect{};

    HWND resCombo = nullptr;
    HWND fpsCombo = nullptr;
    HWND autoGainCheck = nullptr;
    HWND awbCheck = nullptr;
    HWND flipHCheck = nullptr;
    HWND flipVCheck = nullptr;
    HWND testCheck = nullptr;
    HWND exposureSlider = nullptr;
    HWND gainSlider = nullptr;
    HWND brightnessSlider = nullptr;
    HWND contrastSlider = nullptr;
    HWND sharpnessSlider = nullptr;
    HWND exposureValue = nullptr;
    HWND gainValue = nullptr;
    HWND brightnessValue = nullptr;
    HWND contrastValue = nullptr;
    HWND sharpnessValue = nullptr;
    HWND snapshotButton = nullptr;
    HWND recordButton = nullptr;
    HWND folderButton = nullptr;
    HWND statusText = nullptr;

    Camera camera;
    Frame frame;
    std::vector<uint8_t> displayBgr; // GDI 24-bpp DIB expects BGR byte order
    bool haveFrame = false;
    bool fillingCombos = false;

    bool recording = false;
    AviWriter writer;
    std::wstring recordPath;

    std::filesystem::path outputDir;
    uint64_t renderedFrames = 0;
    uint64_t lastRenderedFrames = 0;
    ULONGLONG lastStatusTick = 0;
    double shownFps = 0.0;
    std::wstring statusOverride;
};

App g_app;

std::wstring widen(const std::string &text, UINT codePage = CP_ACP)
{
    if (text.empty())
        return {};
    int n = MultiByteToWideChar(codePage, 0, text.c_str(), static_cast<int>(text.size()),
                                nullptr, 0);
    if (n <= 0)
        return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(codePage, 0, text.c_str(), static_cast<int>(text.size()), out.data(), n);
    return out;
}

std::string narrow(const std::wstring &text)
{
    if (text.empty())
        return {};
    int n = WideCharToMultiByte(CP_ACP, 0, text.c_str(), static_cast<int>(text.size()),
                                nullptr, 0, nullptr, nullptr);
    if (n <= 0)
        return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_ACP, 0, text.c_str(), static_cast<int>(text.size()), out.data(), n,
                        nullptr, nullptr);
    return out;
}

bool isChecked(HWND control)
{
    return SendMessageW(control, BM_GETCHECK, 0, 0) == BST_CHECKED;
}

HFONT createUiFont()
{
    LOGFONTW lf{};
    lf.lfHeight = -15;
    lf.lfWeight = FW_NORMAL;
    wcscpy(lf.lfFaceName, L"Segoe UI");
    return CreateFontIndirectW(&lf);
}

HWND createControl(const wchar_t *className, const wchar_t *text, DWORD style, int x, int y,
                   int w, int h, int id)
{
    HWND control = CreateWindowExW(0, className, text, WS_CHILD | WS_VISIBLE | style, x, y, w,
                                   h, g_app.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                   g_app.instance, nullptr);
    if (control && g_app.font)
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(g_app.font), TRUE);
    return control;
}

HWND createLabel(const wchar_t *text, int x, int y, int w, int h, int id = -1)
{
    return createControl(L"STATIC", text, SS_LEFT, x, y, w, h, id);
}

HWND createButton(const wchar_t *text, int x, int y, int w, int h, int id)
{
    return createControl(L"BUTTON", text, BS_PUSHBUTTON | WS_TABSTOP, x, y, w, h, id);
}

HWND createCheck(const wchar_t *text, int x, int y, int w, int id, bool checked)
{
    HWND c = createControl(L"BUTTON", text, BS_AUTOCHECKBOX | WS_TABSTOP, x, y, w, 22, id);
    if (c)
        SendMessageW(c, BM_SETCHECK, checked ? BST_CHECKED : BST_UNCHECKED, 0);
    return c;
}

HWND createSlider(int x, int y, int w, int id, int minValue, int maxValue, int value)
{
    HWND s = createControl(TRACKBAR_CLASSW, L"",
                           TBS_HORZ | TBS_AUTOTICKS | WS_TABSTOP, x, y, w, 28, id);
    if (s) {
        SendMessageW(s, TBM_SETRANGE, TRUE, MAKELPARAM(minValue, maxValue));
        SendMessageW(s, TBM_SETTICFREQ, (maxValue - minValue) / 10 > 0 ? (maxValue - minValue) / 10 : 1, 0);
        SendMessageW(s, TBM_SETPOS, TRUE, value);
    }
    return s;
}

std::wstring modeStatusLine()
{
    std::wstring s;
    if (g_app.camera.isStreaming()) {
        s = std::to_wstring(g_app.camera.width()) + L"x" +
            std::to_wstring(g_app.camera.height()) + L" @ " +
            std::to_wstring(g_app.camera.framerate()) + L" fps";
        wchar_t buffer[128];
        std::swprintf(buffer, 128, L" | shown %.1f fps | frames %llu | dropped %llu",
                      g_app.shownFps,
                      static_cast<unsigned long long>(g_app.renderedFrames),
                      static_cast<unsigned long long>(g_app.camera.framesDropped()));
        s += buffer;
        if (g_app.recording) {
            s += L" | REC";
            if (!g_app.recordPath.empty())
                s += L" " + std::filesystem::path(g_app.recordPath).filename().wstring();
        }
    } else {
        s = L"Camera is not streaming";
    }
    if (!g_app.statusOverride.empty())
        s += L"\n" + g_app.statusOverride;
    return s;
}

void updateStatus()
{
    if (g_app.statusText)
        SetWindowTextW(g_app.statusText, modeStatusLine().c_str());
}

void refreshValueLabels()
{
    auto setValue = [](HWND control, HWND label) {
        int v = static_cast<int>(SendMessageW(control, TBM_GETPOS, 0, 0));
        SetWindowTextW(label, std::to_wstring(v).c_str());
    };
    setValue(g_app.exposureSlider, g_app.exposureValue);
    setValue(g_app.gainSlider, g_app.gainValue);
    setValue(g_app.brightnessSlider, g_app.brightnessValue);
    setValue(g_app.contrastSlider, g_app.contrastValue);
    setValue(g_app.sharpnessSlider, g_app.sharpnessValue);
}

int sliderValue(HWND slider)
{
    return static_cast<int>(SendMessageW(slider, TBM_GETPOS, 0, 0));
}

int selectedFps()
{
    int sel = static_cast<int>(SendMessageW(g_app.fpsCombo, CB_GETCURSEL, 0, 0));
    if (sel == CB_ERR)
        return 60;
    int fps = static_cast<int>(SendMessageW(g_app.fpsCombo, CB_GETITEMDATA, sel, 0));
    return fps > 0 ? fps : 60;
}

Resolution selectedResolution()
{
    int sel = static_cast<int>(SendMessageW(g_app.resCombo, CB_GETCURSEL, 0, 0));
    return sel == 1 ? Resolution::QVGA : Resolution::VGA;
}

void populateFpsCombo(Resolution res, int preferredFps)
{
    g_app.fillingCombos = true;
    SendMessageW(g_app.fpsCombo, CB_RESETCONTENT, 0, 0);
    auto rates = Camera::supportedFramerates(res);
    int selectIndex = 0;
    for (int i = 0; i < static_cast<int>(rates.size()); i++) {
        std::wstring text = std::to_wstring(rates[i]) + L" fps";
        int index = static_cast<int>(SendMessageW(g_app.fpsCombo, CB_ADDSTRING, 0,
                                                  reinterpret_cast<LPARAM>(text.c_str())));
        if (index != CB_ERR) {
            SendMessageW(g_app.fpsCombo, CB_SETITEMDATA, index, rates[i]);
            if (rates[i] == preferredFps)
                selectIndex = index;
            else if (preferredFps > rates[i] && rates[i] > 0) {
                // pick the first rate <= requested (the combo is descending)
                if (rates[selectIndex] > preferredFps)
                    selectIndex = index;
            }
        }
    }
    SendMessageW(g_app.fpsCombo, CB_SETCURSEL, selectIndex, 0);
    g_app.fillingCombos = false;
}

void stopRecording()
{
    if (!g_app.recording)
        return;
    g_app.recording = false;
    const bool ok = g_app.writer.close();
    SetWindowTextW(g_app.recordButton, L"Record AVI");
    if (ok) {
        g_app.statusOverride = L"Saved " + g_app.recordPath;
    } else {
        g_app.statusOverride = L"Recording finished with an error: " +
                               widen(g_app.writer.lastError());
    }
    updateStatus();
}

void startCamera()
{
    stopRecording();
    g_app.camera.stop();
    g_app.camera.close();
    g_app.haveFrame = false;
    g_app.displayBgr.clear();
    g_app.renderedFrames = 0;
    g_app.lastRenderedFrames = 0;
    g_app.shownFps = 0.0;
    g_app.statusOverride.clear();

    if (!g_app.camera.openIndex(0)) {
        g_app.statusOverride = L"Open failed: " + widen(g_app.camera.lastError());
        updateStatus();
        MessageBoxW(g_app.hwnd, g_app.statusOverride.c_str(), L"PS3 Eye", MB_ICONERROR);
        return;
    }
    const Resolution res = selectedResolution();
    const int fps = selectedFps();
    if (!g_app.camera.initialize(res, fps)) {
        g_app.statusOverride = L"Initialization failed: " + widen(g_app.camera.lastError());
        updateStatus();
        MessageBoxW(g_app.hwnd, g_app.statusOverride.c_str(), L"PS3 Eye", MB_ICONERROR);
        return;
    }
    g_app.camera.setAutoGain(isChecked(g_app.autoGainCheck));
    g_app.camera.setAutoWhiteBalance(isChecked(g_app.awbCheck));
    g_app.camera.setExposure(sliderValue(g_app.exposureSlider));
    g_app.camera.setGain(sliderValue(g_app.gainSlider));
    g_app.camera.setBrightness(sliderValue(g_app.brightnessSlider));
    g_app.camera.setContrast(sliderValue(g_app.contrastSlider));
    g_app.camera.setSharpness(sliderValue(g_app.sharpnessSlider));
    g_app.camera.setFlip(isChecked(g_app.flipHCheck), isChecked(g_app.flipVCheck));
    g_app.camera.setTestPattern(isChecked(g_app.testCheck));
    if (!g_app.camera.start()) {
        g_app.statusOverride = L"Start failed: " + widen(g_app.camera.lastError());
        updateStatus();
        MessageBoxW(g_app.hwnd, g_app.statusOverride.c_str(), L"PS3 Eye", MB_ICONERROR);
        return;
    }
    g_app.lastStatusTick = GetTickCount64();
    updateStatus();
    if (g_app.hwnd)
        InvalidateRect(g_app.hwnd, &g_app.previewRect, FALSE);
}

void takeSnapshot()
{
    if (!g_app.haveFrame) {
        g_app.statusOverride = L"No frame available yet";
        updateStatus();
        return;
    }
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t name[128];
    std::swprintf(name, 128, L"snapshot_%04u%02u%02u_%02u%02u%02u_%03u.png", st.wYear,
                  st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    std::filesystem::path path = g_app.outputDir / name;
    if (saveImage(narrow(path.wstring()), g_app.frame.data.data(), g_app.frame.width,
                  g_app.frame.height, g_app.frame.format, 100)) {
        g_app.statusOverride = L"Saved " + path.wstring();
    } else {
        g_app.statusOverride = L"Failed to save snapshot";
    }
    updateStatus();
}

void toggleRecording()
{
    if (g_app.recording) {
        stopRecording();
        return;
    }
    if (!g_app.camera.isStreaming()) {
        g_app.statusOverride = L"Camera is not streaming";
        updateStatus();
        return;
    }
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t name[128];
    std::swprintf(name, 128, L"record_%04u%02u%02u_%02u%02u%02u.avi", st.wYear, st.wMonth,
                  st.wDay, st.wHour, st.wMinute, st.wSecond);
    std::filesystem::path path = g_app.outputDir / name;
    if (!g_app.writer.open(narrow(path.wstring()), g_app.camera.width(),
                           g_app.camera.height(), g_app.camera.framerate(), 85)) {
        g_app.statusOverride = L"Cannot start recording: " + widen(g_app.writer.lastError());
        updateStatus();
        MessageBoxW(g_app.hwnd, g_app.statusOverride.c_str(), L"PS3 Eye", MB_ICONERROR);
        return;
    }
    g_app.recording = true;
    g_app.recordPath = path.wstring();
    g_app.statusOverride = L"Recording to " + g_app.recordPath;
    SetWindowTextW(g_app.recordButton, L"Stop recording");
    updateStatus();
}

void onTimer()
{
    if (!g_app.camera.isStreaming())
        return;
    Frame frame;
    if (g_app.camera.getFrame(frame, Format::RGB, 0)) {
        g_app.frame = std::move(frame);
        // StretchDIBits with a 24-bpp BITMAPINFOHEADER expects BGR memory.
        const std::vector<uint8_t> &rgb = g_app.frame.data;
        g_app.displayBgr.resize(rgb.size());
        for (size_t i = 0; i + 2 < rgb.size(); i += 3) {
            g_app.displayBgr[i] = rgb[i + 2];
            g_app.displayBgr[i + 1] = rgb[i + 1];
            g_app.displayBgr[i + 2] = rgb[i];
        }
        g_app.haveFrame = true;
        g_app.renderedFrames++;
        if (g_app.recording) {
            if (!g_app.writer.addFrame(g_app.frame.data.data(), g_app.frame.width,
                                       g_app.frame.height)) {
                const std::string err = g_app.writer.lastError();
                stopRecording();
                g_app.statusOverride = L"Recording error: " + widen(err);
                updateStatus();
            }
        }
        InvalidateRect(g_app.hwnd, &g_app.previewRect, FALSE);
    } else if (!g_app.camera.lastError().empty()) {
        g_app.statusOverride = L"Capture error: " + widen(g_app.camera.lastError());
        g_app.camera.stop();
        SetWindowTextW(g_app.recordButton, L"Record AVI");
        updateStatus();
    }
    const ULONGLONG now = GetTickCount64();
    if (now - g_app.lastStatusTick >= 500) {
        const double dt = (now - g_app.lastStatusTick) / 1000.0;
        const uint64_t delta = g_app.renderedFrames - g_app.lastRenderedFrames;
        if (dt > 0)
            g_app.shownFps = delta / dt;
        g_app.lastRenderedFrames = g_app.renderedFrames;
        g_app.lastStatusTick = now;
        updateStatus();
    }
}

void drawPreview(HDC hdc)
{
    RECT target = g_app.previewRect;
    FillRect(hdc, &target, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
    if (g_app.haveFrame && !g_app.displayBgr.empty()) {
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = g_app.frame.width;
        info.bmiHeader.biHeight = -g_app.frame.height; // top-down
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 24;
        info.bmiHeader.biCompression = BI_RGB;
        SetStretchBltMode(hdc, HALFTONE);
        SetBrushOrgEx(hdc, 0, 0, nullptr);
        StretchDIBits(hdc, target.left, target.top, target.right - target.left,
                      target.bottom - target.top, 0, 0, g_app.frame.width, g_app.frame.height,
                      g_app.displayBgr.data(), &info, DIB_RGB_COLORS, SRCCOPY);
    } else {
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(200, 200, 200));
        RECT textRect = target;
        DrawTextW(hdc, L"No signal", -1, &textRect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
}

void paintPreview(HWND hwnd)
{
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    drawPreview(hdc);
    EndPaint(hwnd, &ps);
}

void createControls(HWND hwnd)
{
    g_app.font = createUiFont();
    g_app.previewRect = {kPreviewX, kPreviewY, kPreviewX + kPreviewW, kPreviewY + kPreviewH};

    createLabel(L"Resolution", kPanelX, 14, kPanelW, 20);
    g_app.resCombo = createControl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                                   kPanelX, 34, kPanelW, 160, IDC_RES_COMBO);
    SendMessageW(g_app.resCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"640x480 (VGA)"));
    SendMessageW(g_app.resCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"320x240 (QVGA)"));
    SendMessageW(g_app.resCombo, CB_SETCURSEL, 0, 0);

    createLabel(L"Frame rate", kPanelX, 68, 140, 20);
    g_app.fpsCombo = createControl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                                   kPanelX, 88, 140, 240, IDC_FPS_COMBO);
    populateFpsCombo(Resolution::VGA, 60);

    g_app.autoGainCheck = createCheck(L"Auto gain / exposure", kPanelX, 124, 166, IDC_AUTOGAIN_CHECK, true);
    g_app.awbCheck = createCheck(L"Auto WB", kPanelX + 170, 124, 110, IDC_AWB_CHECK, true);
    g_app.flipHCheck = createCheck(L"Flip H", kPanelX, 148, 100, IDC_FLIPH_CHECK, false);
    g_app.flipVCheck = createCheck(L"Flip V", kPanelX + 100, 148, 100, IDC_FLIPV_CHECK, false);
    g_app.testCheck = createCheck(L"Test pattern", kPanelX, 172, 150, IDC_TEST_CHECK, false);

    int y = 202;
    auto makeSlider = [&](const wchar_t *label, int id, int valueId, int minValue, int maxValue,
                          int value, HWND *sliderOut, HWND *valueOut) {
        createLabel(label, kPanelX, y, 200, 18);
        HWND valueLabel = createLabel(L"", kPanelX + 230, y, 60, 18, valueId);
        HWND slider = createSlider(kPanelX, y + 18, kPanelW, id, minValue, maxValue, value);
        y += 52;
        *sliderOut = slider;
        *valueOut = valueLabel;
    };
    makeSlider(L"Exposure", IDC_EXPOSURE_SLIDER, IDC_EXPOSURE_VALUE, 0, 255, 255,
               &g_app.exposureSlider, &g_app.exposureValue);
    makeSlider(L"Gain", IDC_GAIN_SLIDER, IDC_GAIN_VALUE, 0, 63, 20, &g_app.gainSlider,
               &g_app.gainValue);
    makeSlider(L"Brightness", IDC_BRIGHTNESS_SLIDER, IDC_BRIGHTNESS_VALUE, 0, 255, 20,
               &g_app.brightnessSlider, &g_app.brightnessValue);
    makeSlider(L"Contrast", IDC_CONTRAST_SLIDER, IDC_CONTRAST_VALUE, 0, 255, 0,
               &g_app.contrastSlider, &g_app.contrastValue);
    makeSlider(L"Sharpness", IDC_SHARPNESS_SLIDER, IDC_SHARPNESS_VALUE, 0, 63, 0,
               &g_app.sharpnessSlider, &g_app.sharpnessValue);

    g_app.snapshotButton = createButton(L"Snapshot PNG", kPanelX, 478, 140, 30,
                                        IDC_SNAPSHOT_BUTTON);
    g_app.recordButton = createButton(L"Record AVI", kPanelX + 150, 478, 146, 30,
                                      IDC_RECORD_BUTTON);
    g_app.folderButton = createButton(L"Open captures folder", kPanelX, 514, kPanelW, 28,
                                      IDC_FOLDER_BUTTON);
    g_app.statusText = createLabel(L"", kPreviewX, 506, 640, 76, IDC_STATUS_TEXT);
    refreshValueLabels();
}

void onCommand(WPARAM wParam, LPARAM lParam)
{
    const int id = LOWORD(wParam);
    const int notification = HIWORD(wParam);
    switch (id) {
    case IDC_RES_COMBO:
        if (notification == CBN_SELCHANGE && !g_app.fillingCombos) {
            const Resolution res = selectedResolution();
            populateFpsCombo(res, res == Resolution::VGA ? 60 : 60);
            startCamera();
        }
        break;
    case IDC_FPS_COMBO:
        if (notification == CBN_SELCHANGE && !g_app.fillingCombos)
            startCamera();
        break;
    case IDC_AUTOGAIN_CHECK:
        if (g_app.camera.isStreaming()) {
            g_app.camera.setAutoGain(isChecked(g_app.autoGainCheck));
            g_app.statusOverride.clear();
        }
        break;
    case IDC_AWB_CHECK:
        if (g_app.camera.isStreaming()) {
            g_app.camera.setAutoWhiteBalance(isChecked(g_app.awbCheck));
            g_app.statusOverride.clear();
        }
        break;
    case IDC_FLIPH_CHECK:
    case IDC_FLIPV_CHECK:
        if (g_app.camera.isStreaming()) {
            g_app.camera.setFlip(isChecked(g_app.flipHCheck), isChecked(g_app.flipVCheck));
            g_app.statusOverride.clear();
        }
        break;
    case IDC_TEST_CHECK:
        if (g_app.camera.isStreaming()) {
            g_app.camera.setTestPattern(isChecked(g_app.testCheck));
            g_app.statusOverride.clear();
        }
        break;
    case IDC_SNAPSHOT_BUTTON:
        takeSnapshot();
        break;
    case IDC_RECORD_BUTTON:
        toggleRecording();
        break;
    case IDC_FOLDER_BUTTON:
        ShellExecuteW(nullptr, L"open", g_app.outputDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        break;
    default:
        break;
    }
    (void)lParam;
}

void onTrackbar(WPARAM wParam, LPARAM lParam)
{
    HWND slider = reinterpret_cast<HWND>(lParam);
    const int pos = sliderValue(slider);
    auto setLabel = [&](HWND sliderControl, HWND label) {
        if (slider == sliderControl)
            SetWindowTextW(label, std::to_wstring(pos).c_str());
    };
    setLabel(g_app.exposureSlider, g_app.exposureValue);
    setLabel(g_app.gainSlider, g_app.gainValue);
    setLabel(g_app.brightnessSlider, g_app.brightnessValue);
    setLabel(g_app.contrastSlider, g_app.contrastValue);
    setLabel(g_app.sharpnessSlider, g_app.sharpnessValue);
    if (!g_app.camera.isStreaming())
        return;
    if (slider == g_app.exposureSlider)
        g_app.camera.setExposure(pos);
    else if (slider == g_app.gainSlider)
        g_app.camera.setGain(pos);
    else if (slider == g_app.brightnessSlider)
        g_app.camera.setBrightness(pos);
    else if (slider == g_app.contrastSlider)
        g_app.camera.setContrast(pos);
    else if (slider == g_app.sharpnessSlider)
        g_app.camera.setSharpness(pos);
    (void)wParam;
}

LRESULT CALLBACK windowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message) {
    case WM_CREATE:
        g_app.hwnd = hwnd;
        createControls(hwnd);
        SetTimer(hwnd, 1, 10, nullptr);
        return 0;
    case WM_PAINT:
        if (g_app.statusText)
            paintPreview(hwnd);
        else {
            PAINTSTRUCT ps;
            BeginPaint(hwnd, &ps);
            EndPaint(hwnd, &ps);
        }
        return 0;
    case WM_ERASEBKGND:
        {
            RECT client;
            GetClientRect(hwnd, &client);
            FillRect(reinterpret_cast<HDC>(wParam), &client,
                     reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1));
        }
        return 1;
    case WM_PRINTCLIENT:
        {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            RECT client;
            GetClientRect(hwnd, &client);
            FillRect(hdc, &client, reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1));
            drawPreview(hdc);
        }
        return 0;
    case WM_TIMER:
        if (wParam == 1)
            onTimer();
        return 0;
    case WM_HSCROLL:
        onTrackbar(wParam, lParam);
        return 0;
    case WM_COMMAND:
        onCommand(wParam, lParam);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, 1);
        stopRecording();
        g_app.camera.stop();
        g_app.camera.close();
        if (g_app.font) {
            DeleteObject(g_app.font);
            g_app.font = nullptr;
        }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

} // namespace

int WINAPI WinMain(HINSTANCE instance, HINSTANCE, LPSTR, int showCommand)
{
    SetProcessDPIAware();
    INITCOMMONCONTROLSEX icc{};
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_BAR_CLASSES | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icc);

    g_app.instance = instance;
    wchar_t exePath[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    g_app.outputDir = std::filesystem::path(exePath).parent_path() / L"captures";
    std::error_code ec;
    std::filesystem::create_directories(g_app.outputDir, ec);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = windowProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"PS3EyeGuiWindow";
    if (!RegisterClassExW(&wc))
        return 1;

    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT rect{0, 0, kClientW, kClientH};
    AdjustWindowRectEx(&rect, style, FALSE, 0);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"PS3 Eye Camera", style,
                                CW_USEDEFAULT, CW_USEDEFAULT, rect.right - rect.left,
                                rect.bottom - rect.top, nullptr, nullptr, instance, nullptr);
    if (!hwnd)
        return 1;

    ShowWindow(hwnd, showCommand);
    UpdateWindow(hwnd);
    startCamera();

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
