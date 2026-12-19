// DirectShow source filter for the PS3 Eye (PlayStation Eye).
//
// The filter is an in-process COM server (DLL) that exposes the camera as a
// DirectShow video input device ("PS3 Eye Camera"). It uses the ps3eye
// WinUSB library to capture frames and delivers RGB24 or YUY2 samples.
//
// This is intentionally self-contained: it does not depend on the DirectShow
// BaseClasses library. The filter registers itself in the
// CLSID_VideoInputDeviceCategory, so applications such as OBS, Discord (when
// its capture backend enumerates DirectShow devices) and ffmpeg -f dshow can
// select it like a normal webcam.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <initguid.h>
#include <dshow.h>
#include <ole2.h>

#include "ps3eye/ps3eye.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

using namespace ps3eye;

namespace {

const CLSID CLSID_PS3EyeFilter = {0xb3f7a1d2, 0x6c4e, 0x4e9a, {0x9b, 0x2f, 0x1c, 0x7d, 0x5a, 0x8e, 0x3f, 0x21}};
const CLSID CLSID_PS3EyePin = {0xc4a8b2e3, 0x7d5f, 0x4f0b, {0x8a, 0x3e, 0x2d, 0x6e, 0x4b, 0x9c, 0x1f, 0x32}};

const wchar_t *kFilterName = L"PS3 Eye Camera";
const wchar_t *kPinName = L"Output";

HINSTANCE g_hInstance = nullptr;
std::atomic<long> g_liveObjects{0};
std::atomic<long> g_serverLocks{0};

struct FormatEntry {
    int width;
    int height;
    int fps;
    bool yuy2;
};

// Preferred formats are listed first. Cameras normally expose YUY2 first and
// RGB24 second; 640x480@30 is the default.
const FormatEntry kFormats[] = {
    {640, 480, 30, true},
    {640, 480, 60, true},
    {320, 240, 30, true},
    {320, 240, 60, true},
    {640, 480, 30, false},
    {640, 480, 60, false},
    {320, 240, 30, false},
    {320, 240, 60, false},
};
constexpr int kFormatCount = static_cast<int>(sizeof(kFormats) / sizeof(kFormats[0]));

size_t frameBytes(const FormatEntry &f)
{
    return static_cast<size_t>(f.width) * static_cast<size_t>(f.height) * (f.yuy2 ? 2u : 3u);
}

void freeMediaType(AM_MEDIA_TYPE &mt)
{
    if (mt.cbFormat && mt.pbFormat)
        CoTaskMemFree(mt.pbFormat);
    if (mt.pUnk)
        mt.pUnk->Release();
    std::memset(&mt, 0, sizeof(mt));
}

HRESULT copyMediaType(AM_MEDIA_TYPE &dst, const AM_MEDIA_TYPE &src)
{
    std::memset(&dst, 0, sizeof(dst));
    dst.majortype = src.majortype;
    dst.subtype = src.subtype;
    dst.bFixedSizeSamples = src.bFixedSizeSamples;
    dst.bTemporalCompression = src.bTemporalCompression;
    dst.lSampleSize = src.lSampleSize;
    dst.formattype = src.formattype;
    dst.cbFormat = src.cbFormat;
    if (src.cbFormat && src.pbFormat) {
        dst.pbFormat = static_cast<BYTE *>(CoTaskMemAlloc(src.cbFormat));
        if (!dst.pbFormat) {
            dst.cbFormat = 0;
            return E_OUTOFMEMORY;
        }
        std::memcpy(dst.pbFormat, src.pbFormat, src.cbFormat);
    }
    if (src.pUnk) {
        dst.pUnk = src.pUnk;
        dst.pUnk->AddRef();
    }
    return S_OK;
}

AM_MEDIA_TYPE makeMediaType(const FormatEntry &f)
{
    AM_MEDIA_TYPE mt{};
    mt.majortype = MEDIATYPE_Video;
    mt.subtype = f.yuy2 ? MEDIASUBTYPE_YUY2 : MEDIASUBTYPE_RGB24;
    mt.bFixedSizeSamples = TRUE;
    mt.bTemporalCompression = FALSE;
    mt.lSampleSize = static_cast<ULONG>(frameBytes(f));
    mt.formattype = FORMAT_VideoInfo;
    mt.cbFormat = sizeof(VIDEOINFOHEADER);
    auto *vih = static_cast<VIDEOINFOHEADER *>(CoTaskMemAlloc(sizeof(VIDEOINFOHEADER)));
    if (!vih) {
        mt.cbFormat = 0;
        return mt;
    }
    std::memset(vih, 0, sizeof(VIDEOINFOHEADER));
    vih->rcSource.left = 0;
    vih->rcSource.top = 0;
    vih->rcSource.right = f.width;
    vih->rcSource.bottom = f.height;
    vih->rcTarget = vih->rcSource;
    vih->dwBitRate = static_cast<DWORD>(frameBytes(f) * 8u * static_cast<size_t>(f.fps));
    vih->dwBitErrorRate = 0;
    vih->AvgTimePerFrame = 10000000LL / f.fps;
    vih->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    vih->bmiHeader.biWidth = f.width;
    vih->bmiHeader.biHeight = f.height;
    vih->bmiHeader.biPlanes = 1;
    vih->bmiHeader.biBitCount = f.yuy2 ? 16 : 24;
    vih->bmiHeader.biCompression = f.yuy2 ? MAKEFOURCC('Y', 'U', 'Y', '2') : BI_RGB;
    vih->bmiHeader.biSizeImage = static_cast<DWORD>(frameBytes(f));
    vih->bmiHeader.biXPelsPerMeter = 0;
    vih->bmiHeader.biYPelsPerMeter = 0;
    vih->bmiHeader.biClrUsed = 0;
    vih->bmiHeader.biClrImportant = 0;
    mt.pbFormat = reinterpret_cast<BYTE *>(vih);
    return mt;
}

int formatIndexFromMediaType(const AM_MEDIA_TYPE *pmt)
{
    if (!pmt || pmt->majortype != MEDIATYPE_Video || pmt->formattype != FORMAT_VideoInfo ||
        !pmt->pbFormat || pmt->cbFormat < sizeof(VIDEOINFOHEADER))
        return -1;

    bool yuy2;
    if (pmt->subtype == MEDIASUBTYPE_YUY2)
        yuy2 = true;
    else if (pmt->subtype == MEDIASUBTYPE_RGB24)
        yuy2 = false;
    else
        return -1;

    const auto *vih = reinterpret_cast<const VIDEOINFOHEADER *>(pmt->pbFormat);
    const int width = vih->bmiHeader.biWidth;
    const int height = std::abs(static_cast<int>(vih->bmiHeader.biHeight));
    const double requestedInterval = static_cast<double>(vih->AvgTimePerFrame);

    for (int i = 0; i < kFormatCount; i++) {
        const FormatEntry &f = kFormats[i];
        if (f.width != width || f.height != height || f.yuy2 != yuy2)
            continue;
        if (requestedInterval <= 0.0)
            return i;
        const double supportedInterval = 10000000.0 / f.fps;
        if (std::fabs(requestedInterval - supportedInterval) <= supportedInterval * 0.03)
            return i;
    }
    return -1;
}

void fillStreamConfigCaps(const FormatEntry &f, VIDEO_STREAM_CONFIG_CAPS &caps)
{
    std::memset(&caps, 0, sizeof(caps));
    caps.guid = MEDIATYPE_Video;
    caps.VideoStandard = 0;
    caps.InputSize.cx = f.width;
    caps.InputSize.cy = f.height;
    caps.MinCroppingSize = caps.InputSize;
    caps.MaxCroppingSize = caps.InputSize;
    caps.CropGranularityX = 1;
    caps.CropGranularityY = 1;
    caps.CropAlignX = 0;
    caps.CropAlignY = 0;
    caps.MinOutputSize.cx = f.width;
    caps.MinOutputSize.cy = f.height;
    caps.MaxOutputSize = caps.MinOutputSize;
    caps.OutputGranularityX = 0;
    caps.OutputGranularityY = 0;
    caps.StretchTapsX = 0;
    caps.StretchTapsY = 0;
    caps.ShrinkTapsX = 0;
    caps.ShrinkTapsY = 0;
    const LONGLONG interval = 10000000LL / f.fps;
    caps.MinFrameInterval = interval;
    caps.MaxFrameInterval = interval;
    caps.MinBitsPerSecond = 0;
    caps.MaxBitsPerSecond = static_cast<LONG>(std::min<size_t>(
        frameBytes(f) * 8u * static_cast<size_t>(f.fps), static_cast<size_t>(0x7fffffff)));
}

// ---------------------------------------------------------------------------
// IEnumMediaTypes
// ---------------------------------------------------------------------------

class MediaTypeEnumerator final : public IEnumMediaTypes {
public:
    MediaTypeEnumerator() : ref_(1)
    {
        for (int i = 0; i < kFormatCount; i++) {
            AM_MEDIA_TYPE mt = makeMediaType(kFormats[i]);
            if (!mt.pbFormat)
                break;
            items_.push_back(mt);
        }
    }

    ~MediaTypeEnumerator()
    {
        for (AM_MEDIA_TYPE &mt : items_)
            freeMediaType(mt);
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override
    {
        if (!ppv)
            return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IEnumMediaTypes) {
            *ppv = static_cast<IEnumMediaTypes *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(++ref_); }

    ULONG STDMETHODCALLTYPE Release() override
    {
        const long r = --ref_;
        if (r == 0) {
            delete this;
            return 0;
        }
        return static_cast<ULONG>(r);
    }

    HRESULT STDMETHODCALLTYPE Next(ULONG cMediaTypes, AM_MEDIA_TYPE **ppMediaTypes,
                                   ULONG *pcFetched) override
    {
        if (pcFetched)
            *pcFetched = 0;
        if (!ppMediaTypes && cMediaTypes > 0)
            return E_POINTER;
        ULONG produced = 0;
        while (produced < cMediaTypes && index_ < items_.size()) {
            auto *copy = static_cast<AM_MEDIA_TYPE *>(CoTaskMemAlloc(sizeof(AM_MEDIA_TYPE)));
            if (!copy)
                break;
            if (FAILED(copyMediaType(*copy, items_[index_]))) {
                CoTaskMemFree(copy);
                break;
            }
            ppMediaTypes[produced++] = copy;
            index_++;
        }
        if (pcFetched)
            *pcFetched = produced;
        return produced == cMediaTypes ? S_OK : S_FALSE;
    }

    HRESULT STDMETHODCALLTYPE Skip(ULONG cMediaTypes) override
    {
        index_ = std::min<size_t>(index_ + cMediaTypes, items_.size());
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Reset() override
    {
        index_ = 0;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Clone(IEnumMediaTypes **ppEnum) override
    {
        if (!ppEnum)
            return E_POINTER;
        auto *clone = new MediaTypeEnumerator();
        for (AM_MEDIA_TYPE &mt : clone->items_)
            freeMediaType(mt);
        clone->items_.clear();
        for (const AM_MEDIA_TYPE &src : items_) {
            AM_MEDIA_TYPE copy{};
            if (FAILED(copyMediaType(copy, src))) {
                clone->Release();
                return E_OUTOFMEMORY;
            }
            clone->items_.push_back(copy);
        }
        clone->index_ = index_;
        *ppEnum = clone;
        return S_OK;
    }

private:
    std::atomic<long> ref_;
    std::vector<AM_MEDIA_TYPE> items_;
    size_t index_ = 0;
};

class CPS3EyeFilter;
class CPS3EyePin;

// ---------------------------------------------------------------------------
// IEnumPins
// ---------------------------------------------------------------------------

class PinEnumerator final : public IEnumPins {
public:
    explicit PinEnumerator(IPin *pin) : ref_(1), pin_(pin)
    {
        if (pin_)
            pin_->AddRef();
    }

    ~PinEnumerator()
    {
        if (pin_)
            pin_->Release();
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override
    {
        if (!ppv)
            return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IEnumPins) {
            *ppv = static_cast<IEnumPins *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(++ref_); }

    ULONG STDMETHODCALLTYPE Release() override
    {
        const long r = --ref_;
        if (r == 0) {
            delete this;
            return 0;
        }
        return static_cast<ULONG>(r);
    }

    HRESULT STDMETHODCALLTYPE Next(ULONG cPins, IPin **ppPins, ULONG *pcFetched) override
    {
        if (pcFetched)
            *pcFetched = 0;
        if (!ppPins)
            return E_POINTER;
        if (cPins == 0 || index_ >= 1 || !pin_)
            return S_FALSE;
        ppPins[0] = pin_;
        pin_->AddRef();
        if (pcFetched)
            *pcFetched = 1;
        index_ = 1;
        return cPins == 1 ? S_OK : S_FALSE;
    }

    HRESULT STDMETHODCALLTYPE Skip(ULONG cPins) override
    {
        index_ = std::min<size_t>(index_ + cPins, 1);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Reset() override
    {
        index_ = 0;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Clone(IEnumPins **ppEnum) override
    {
        if (!ppEnum)
            return E_POINTER;
        auto *clone = new PinEnumerator(pin_);
        clone->index_ = index_;
        *ppEnum = clone;
        return S_OK;
    }

private:
    std::atomic<long> ref_;
    IPin *pin_;
    size_t index_ = 0;
};

// ---------------------------------------------------------------------------
// Filter
// ---------------------------------------------------------------------------

class CPS3EyeFilter final : public IBaseFilter {
public:
    CPS3EyeFilter();
    ~CPS3EyeFilter();

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override
    {
        if (!ppv)
            return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IPersist || riid == IID_IMediaFilter ||
            riid == IID_IBaseFilter) {
            *ppv = static_cast<IBaseFilter *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(++ref_); }

    ULONG STDMETHODCALLTYPE Release() override
    {
        const long r = --ref_;
        if (r == 0) {
            delete this;
            return 0;
        }
        return static_cast<ULONG>(r);
    }

    // IPersist
    HRESULT STDMETHODCALLTYPE GetClassID(CLSID *pClassID) override
    {
        if (!pClassID)
            return E_POINTER;
        *pClassID = CLSID_PS3EyeFilter;
        return S_OK;
    }

    // IMediaFilter
    HRESULT STDMETHODCALLTYPE Stop() override;
    HRESULT STDMETHODCALLTYPE Pause() override;
    HRESULT STDMETHODCALLTYPE Run(REFERENCE_TIME startTime) override;

    HRESULT STDMETHODCALLTYPE GetState(DWORD, FILTER_STATE *pState) override
    {
        if (!pState)
            return E_POINTER;
        *pState = state_;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE SetSyncSource(IReferenceClock *pClock) override
    {
        if (pClock)
            pClock->AddRef();
        if (clock_)
            clock_->Release();
        clock_ = pClock;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetSyncSource(IReferenceClock **pClock) override
    {
        if (!pClock)
            return E_POINTER;
        *pClock = clock_;
        if (clock_)
            clock_->AddRef();
        return S_OK;
    }

    // IBaseFilter
    HRESULT STDMETHODCALLTYPE EnumPins(IEnumPins **ppEnum) override;
    HRESULT STDMETHODCALLTYPE FindPin(LPCWSTR Id, IPin **ppPin) override;

    HRESULT STDMETHODCALLTYPE QueryFilterInfo(FILTER_INFO *pInfo) override
    {
        if (!pInfo)
            return E_POINTER;
        pInfo->pGraph = graph_;
        if (graph_)
            graph_->AddRef();
        std::wcsncpy(pInfo->achName, name_, 127);
        pInfo->achName[127] = 0;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE JoinFilterGraph(IFilterGraph *pGraph, LPCWSTR pName) override
    {
        graph_ = pGraph;
        if (pName) {
            std::wcsncpy(name_, pName, 127);
            name_[127] = 0;
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE QueryVendorInfo(LPWSTR *ppVendorInfo) override
    {
        if (ppVendorInfo)
            *ppVendorInfo = nullptr;
        return E_NOTIMPL;
    }

    FILTER_STATE state() const { return state_; }
    CPS3EyePin *pin() const { return pin_; }

private:
    std::atomic<long> ref_{1};
    CPS3EyePin *pin_ = nullptr;
    IFilterGraph *graph_ = nullptr;
    IReferenceClock *clock_ = nullptr;
    FILTER_STATE state_ = State_Stopped;
    wchar_t name_[128]{};
};

// ---------------------------------------------------------------------------
// Output pin
// ---------------------------------------------------------------------------

class CPS3EyePin final : public IPin, public IAMStreamConfig, public IKsPropertySet {
public:
    explicit CPS3EyePin(CPS3EyeFilter *filter) : ref_(1), filter_(filter)
    {
        g_liveObjects.fetch_add(1);
    }

    ~CPS3EyePin()
    {
        StopStreaming();
        camera_.close();
        if (inputPin_) {
            inputPin_->Release();
            inputPin_ = nullptr;
        }
        if (allocator_) {
            allocator_->Decommit();
            allocator_->Release();
            allocator_ = nullptr;
        }
        if (connectedPin_) {
            connectedPin_->Release();
            connectedPin_ = nullptr;
        }
        g_liveObjects.fetch_sub(1);
    }

    // IUnknown (shared by IPin and IAMStreamConfig)
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override
    {
        if (!ppv)
            return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IPin) {
            *ppv = static_cast<IPin *>(this);
            AddRef();
            return S_OK;
        }
        if (riid == IID_IAMStreamConfig) {
            *ppv = static_cast<IAMStreamConfig *>(this);
            AddRef();
            return S_OK;
        }
        if (riid == IID_IKsPropertySet) {
            *ppv = static_cast<IKsPropertySet *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(++ref_); }

    ULONG STDMETHODCALLTYPE Release() override
    {
        const long r = --ref_;
        if (r == 0) {
            delete this;
            return 0;
        }
        return static_cast<ULONG>(r);
    }

    // IPin
    HRESULT STDMETHODCALLTYPE Connect(IPin *pReceivePin, const AM_MEDIA_TYPE *pmt) override
    {
        if (!pReceivePin)
            return E_POINTER;
        if (connectedPin_)
            return VFW_E_ALREADY_CONNECTED;
        if (filter_->state() != State_Stopped)
            return VFW_E_NOT_STOPPED;

        HRESULT hr = VFW_E_TYPE_NOT_ACCEPTED;
        if (pmt) {
            const int index = formatIndexFromMediaType(pmt);
            if (index < 0)
                return VFW_E_TYPE_NOT_ACCEPTED;
            AM_MEDIA_TYPE mediaType = makeMediaType(kFormats[index]);
            if (!mediaType.pbFormat)
                return E_OUTOFMEMORY;
            hr = pReceivePin->ReceiveConnection(this, &mediaType);
            freeMediaType(mediaType);
            if (FAILED(hr))
                return hr;
            selectedFormat_ = index;
        } else {
            bool connected = false;
            for (int attempt = 0; attempt < kFormatCount && !connected; attempt++) {
                // Try the currently selected format first, then the rest.
                const int index = (selectedFormat_ + attempt) % kFormatCount;
                AM_MEDIA_TYPE mediaType = makeMediaType(kFormats[index]);
                if (!mediaType.pbFormat)
                    continue;
                hr = pReceivePin->ReceiveConnection(this, &mediaType);
                freeMediaType(mediaType);
                if (SUCCEEDED(hr)) {
                    selectedFormat_ = index;
                    connected = true;
                }
            }
            if (!connected)
                return hr;
        }

        IMemInputPin *input = nullptr;
        hr = pReceivePin->QueryInterface(IID_IMemInputPin, reinterpret_cast<void **>(&input));
        if (FAILED(hr)) {
            pReceivePin->Disconnect();
            return hr;
        }

        IMemAllocator *allocator = nullptr;
        hr = input->GetAllocator(&allocator);
        if (FAILED(hr) || !allocator) {
            allocator = nullptr;
            hr = CoCreateInstance(CLSID_MemoryAllocator, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_IMemAllocator, reinterpret_cast<void **>(&allocator));
            if (FAILED(hr)) {
                input->Release();
                pReceivePin->Disconnect();
                return hr;
            }
        }

        const FormatEntry &fmt = kFormats[selectedFormat_];
        ALLOCATOR_PROPERTIES requested{};
        requested.cBuffers = 4;
        requested.cbBuffer = static_cast<LONG>(frameBytes(fmt));
        requested.cbAlign = 1;
        requested.cbPrefix = 0;

        ALLOCATOR_PROPERTIES requirements{};
        if (SUCCEEDED(input->GetAllocatorRequirements(&requirements))) {
            if (requirements.cBuffers > requested.cBuffers)
                requested.cBuffers = requirements.cBuffers;
            if (requirements.cbBuffer > requested.cbBuffer)
                requested.cbBuffer = requirements.cbBuffer;
            if (requirements.cbAlign > requested.cbAlign)
                requested.cbAlign = requirements.cbAlign;
            requested.cbPrefix = requirements.cbPrefix;
        }

        ALLOCATOR_PROPERTIES actual{};
        hr = allocator->SetProperties(&requested, &actual);
        if (FAILED(hr) || actual.cbBuffer < static_cast<LONG>(frameBytes(fmt))) {
            allocator->Release();
            input->Release();
            pReceivePin->Disconnect();
            return FAILED(hr) ? hr : VFW_E_BUFFER_OVERFLOW;
        }

        hr = input->NotifyAllocator(allocator, FALSE);
        if (FAILED(hr)) {
            allocator->Release();
            input->Release();
            pReceivePin->Disconnect();
            return hr;
        }
        hr = allocator->Commit();
        if (FAILED(hr)) {
            allocator->Release();
            input->Release();
            pReceivePin->Disconnect();
            return hr;
        }

        connectedPin_ = pReceivePin;
        connectedPin_->AddRef();
        inputPin_ = input;
        allocator_ = allocator;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE ReceiveConnection(IPin *, const AM_MEDIA_TYPE *) override
    {
        return E_UNEXPECTED;
    }

    HRESULT STDMETHODCALLTYPE Disconnect() override
    {
        if (!connectedPin_)
            return S_FALSE;
        if (filter_->state() != State_Stopped)
            return VFW_E_NOT_STOPPED;
        if (inputPin_) {
            inputPin_->Release();
            inputPin_ = nullptr;
        }
        if (allocator_) {
            allocator_->Decommit();
            allocator_->Release();
            allocator_ = nullptr;
        }
        connectedPin_->Release();
        connectedPin_ = nullptr;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE ConnectedTo(IPin **pPin) override
    {
        if (!pPin)
            return E_POINTER;
        if (!connectedPin_) {
            *pPin = nullptr;
            return VFW_E_NOT_CONNECTED;
        }
        *pPin = connectedPin_;
        connectedPin_->AddRef();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE ConnectionMediaType(AM_MEDIA_TYPE *pmt) override
    {
        if (!pmt)
            return E_POINTER;
        if (!connectedPin_)
            return VFW_E_NOT_CONNECTED;
        AM_MEDIA_TYPE type = makeMediaType(kFormats[selectedFormat_]);
        if (!type.pbFormat)
            return E_OUTOFMEMORY;
        std::memset(pmt, 0, sizeof(*pmt));
        *pmt = type;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE QueryPinInfo(PIN_INFO *pInfo) override
    {
        if (!pInfo)
            return E_POINTER;
        pInfo->pFilter = filter_;
        if (filter_)
            filter_->AddRef();
        std::wcsncpy(pInfo->achName, kPinName, sizeof(pInfo->achName) / sizeof(wchar_t) - 1);
        pInfo->achName[sizeof(pInfo->achName) / sizeof(wchar_t) - 1] = 0;
        pInfo->dir = PINDIR_OUTPUT;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE QueryDirection(PIN_DIRECTION *pPinDir) override
    {
        if (!pPinDir)
            return E_POINTER;
        *pPinDir = PINDIR_OUTPUT;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE QueryId(LPWSTR *Id) override
    {
        if (!Id)
            return E_POINTER;
        const size_t bytes = (wcslen(kPinName) + 1) * sizeof(wchar_t);
        auto *copy = static_cast<LPWSTR>(CoTaskMemAlloc(bytes));
        if (!copy)
            return E_OUTOFMEMORY;
        std::memcpy(copy, kPinName, bytes);
        *Id = copy;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE QueryAccept(const AM_MEDIA_TYPE *pmt) override
    {
        return formatIndexFromMediaType(pmt) >= 0 ? S_OK : S_FALSE;
    }

    HRESULT STDMETHODCALLTYPE EnumMediaTypes(IEnumMediaTypes **ppEnum) override
    {
        if (!ppEnum)
            return E_POINTER;
        *ppEnum = new MediaTypeEnumerator();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE QueryInternalConnections(IPin **, ULONG *) override
    {
        return E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE EndOfStream() override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE BeginFlush() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE EndFlush() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE NewSegment(REFERENCE_TIME, REFERENCE_TIME, double) override
    {
        return S_OK;
    }

    // IAMStreamConfig
    HRESULT STDMETHODCALLTYPE SetFormat(AM_MEDIA_TYPE *pmt) override
    {
        const int index = formatIndexFromMediaType(pmt);
        if (index < 0)
            return VFW_E_INVALIDMEDIATYPE;
        if (connectedPin_ && index != selectedFormat_)
            return VFW_E_INVALIDMEDIATYPE;
        selectedFormat_ = index;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetFormat(AM_MEDIA_TYPE **ppmt) override
    {
        if (!ppmt)
            return E_POINTER;
        auto *copy = static_cast<AM_MEDIA_TYPE *>(CoTaskMemAlloc(sizeof(AM_MEDIA_TYPE)));
        if (!copy)
            return E_OUTOFMEMORY;
        AM_MEDIA_TYPE type = makeMediaType(kFormats[selectedFormat_]);
        if (!type.pbFormat) {
            CoTaskMemFree(copy);
            return E_OUTOFMEMORY;
        }
        *copy = type;
        *ppmt = copy;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetNumberOfCapabilities(int *piCount, int *piSize) override
    {
        if (!piCount || !piSize)
            return E_POINTER;
        *piCount = kFormatCount;
        *piSize = static_cast<int>(sizeof(VIDEO_STREAM_CONFIG_CAPS));
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetStreamCaps(int iIndex, AM_MEDIA_TYPE **ppmt,
                                            BYTE *pSCC) override
    {
        if (!ppmt || !pSCC)
            return E_POINTER;
        if (iIndex < 0 || iIndex >= kFormatCount)
            return E_INVALIDARG;
        auto *copy = static_cast<AM_MEDIA_TYPE *>(CoTaskMemAlloc(sizeof(AM_MEDIA_TYPE)));
        if (!copy)
            return E_OUTOFMEMORY;
        AM_MEDIA_TYPE type = makeMediaType(kFormats[iIndex]);
        if (!type.pbFormat) {
            CoTaskMemFree(copy);
            return E_OUTOFMEMORY;
        }
        *copy = type;
        *ppmt = copy;
        auto *caps = reinterpret_cast<VIDEO_STREAM_CONFIG_CAPS *>(pSCC);
        fillStreamConfigCaps(kFormats[iIndex], *caps);
        return S_OK;
    }

    // IKsPropertySet: required by many capture applications to recognize a
    // pin as a capture pin (PIN_CATEGORY_CAPTURE).
    HRESULT STDMETHODCALLTYPE Get(REFGUID rguidPropSet, ULONG ulId, LPVOID,
                                  ULONG, LPVOID pPropertyData, ULONG ulDataLength,
                                  PULONG pulBytesReturned) override
    {
        if (IsEqualGUID(rguidPropSet, AMPROPSETID_Pin) &&
            ulId == AMPROPERTY_PIN_CATEGORY) {
            if (pulBytesReturned)
                *pulBytesReturned = sizeof(GUID);
            if (!pPropertyData)
                return S_OK;
            if (ulDataLength < sizeof(GUID))
                return E_POINTER;
            std::memcpy(pPropertyData, &PIN_CATEGORY_CAPTURE, sizeof(GUID));
            return S_OK;
        }
        return E_PROP_ID_UNSUPPORTED;
    }

    HRESULT STDMETHODCALLTYPE Set(REFGUID, ULONG, LPVOID, ULONG, LPVOID, ULONG) override
    {
        return E_PROP_ID_UNSUPPORTED;
    }

    HRESULT STDMETHODCALLTYPE QuerySupported(REFGUID rguidPropSet, ULONG ulId,
                                             PULONG pulTypeSupport) override
    {
        if (!pulTypeSupport)
            return E_POINTER;
        if (IsEqualGUID(rguidPropSet, AMPROPSETID_Pin) &&
            ulId == AMPROPERTY_PIN_CATEGORY) {
            *pulTypeSupport = KSPROPERTY_SUPPORT_GET;
            return S_OK;
        }
        return E_PROP_ID_UNSUPPORTED;
    }

    // Streaming control used by the filter.
    HRESULT StartStreaming()
    {
        if (streaming_)
            return S_OK;
        if (!connectedPin_ || !inputPin_ || !allocator_)
            return VFW_E_NOT_CONNECTED;
        const FormatEntry fmt = kFormats[selectedFormat_];
        const Resolution resolution = fmt.width == 320 ? Resolution::QVGA : Resolution::VGA;
        if (!camera_.isOpen()) {
            if (!camera_.openIndex(0))
                return E_FAIL;
        }
        camera_.setAutoGain(true);
        camera_.setAutoWhiteBalance(true);
        if (!camera_.initialize(resolution, fmt.fps))
            return E_FAIL;
        if (!camera_.start())
            return E_FAIL;
        stopRequested_.store(false);
        streaming_ = true;
        try {
            worker_ = std::thread([this] { workerLoop(); });
        } catch (...) {
            camera_.stop();
            streaming_ = false;
            return E_FAIL;
        }
        return S_OK;
    }

    HRESULT StopStreaming()
    {
        if (!streaming_)
            return S_OK;
        stopRequested_.store(true);
        if (worker_.joinable())
            worker_.join();
        camera_.stop();
        streaming_ = false;
        return S_OK;
    }

private:
    static void rgbToYuy2(const uint8_t *rgb, uint8_t *yuy2, int width, int height)
    {
        for (int y = 0; y < height; y++) {
            const uint8_t *src = rgb + static_cast<size_t>(y) * width * 3;
            uint8_t *dst = yuy2 + static_cast<size_t>(y) * width * 2;
            for (int x = 0; x + 1 < width; x += 2) {
                const int r0 = src[x * 3 + 0];
                const int g0 = src[x * 3 + 1];
                const int b0 = src[x * 3 + 2];
                const int r1 = src[x * 3 + 3];
                const int g1 = src[x * 3 + 4];
                const int b1 = src[x * 3 + 5];
                const int y0 = ((66 * r0 + 129 * g0 + 25 * b0 + 128) >> 8) + 16;
                const int y1 = ((66 * r1 + 129 * g1 + 25 * b1 + 128) >> 8) + 16;
                const int u = ((-38 * r0 - 74 * g0 + 112 * b0 - 38 * r1 - 74 * g1 + 112 * b1 + 256) >> 9) + 128;
                const int v = ((112 * r0 - 94 * g0 - 18 * b0 + 112 * r1 - 94 * g1 - 18 * b1 + 256) >> 9) + 128;
                dst[x * 2 + 0] = static_cast<uint8_t>(std::clamp(y0, 16, 235));
                dst[x * 2 + 1] = static_cast<uint8_t>(std::clamp(u, 16, 240));
                dst[x * 2 + 2] = static_cast<uint8_t>(std::clamp(y1, 16, 235));
                dst[x * 2 + 3] = static_cast<uint8_t>(std::clamp(v, 16, 240));
            }
        }
    }

    void workerLoop()
    {
        const FormatEntry fmt = kFormats[selectedFormat_];
        const size_t outSize = frameBytes(fmt);
        const REFERENCE_TIME frameDuration = 10000000LL / fmt.fps;
        REFERENCE_TIME nextStart = 0;
        std::vector<uint8_t> converted(outSize);

        while (!stopRequested_.load()) {
            Frame frame;
            if (!camera_.getFrame(frame, Format::RGB, 100)) {
                if (camera_.lastErrorCode() != 0)
                    break; // capture failure
                continue;      // timeout while stopping or no data yet
            }
            if (stopRequested_.load())
                break;
            if (frame.width != fmt.width || frame.height != fmt.height)
                continue;

            if (fmt.yuy2) {
                rgbToYuy2(frame.data.data(), converted.data(), fmt.width, fmt.height);
            } else {
                // MEDIASUBTYPE_RGB24 is a Windows DIB: BGR byte order,
                // bottom-up rows (positive biHeight).
                const size_t rowBytes = static_cast<size_t>(fmt.width) * 3;
                for (int y = 0; y < fmt.height; y++) {
                    const uint8_t *src = frame.data.data() + static_cast<size_t>(y) * rowBytes;
                    uint8_t *dst = converted.data() +
                                   static_cast<size_t>(fmt.height - 1 - y) * rowBytes;
                    for (int x = 0; x < fmt.width; x++) {
                        dst[x * 3 + 0] = src[x * 3 + 2];
                        dst[x * 3 + 1] = src[x * 3 + 1];
                        dst[x * 3 + 2] = src[x * 3 + 0];
                    }
                }
            }

            IMediaSample *sample = nullptr;
            HRESULT hr = allocator_->GetBuffer(&sample, nullptr, nullptr, 0);
            if (FAILED(hr)) {
                if (hr == VFW_E_NOT_COMMITTED)
                    allocator_->Commit();
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                continue;
            }
            BYTE *buffer = nullptr;
            if (!sample || FAILED(sample->GetPointer(&buffer)) ||
                static_cast<size_t>(sample->GetSize()) < outSize) {
                if (sample)
                    sample->Release();
                break;
            }
            std::memcpy(buffer, converted.data(), outSize);
            sample->SetActualDataLength(static_cast<LONG>(outSize));
            REFERENCE_TIME start = nextStart;
            REFERENCE_TIME stop = start + frameDuration;
            sample->SetTime(&start, &stop);
            sample->SetSyncPoint(TRUE);
            sample->SetDiscontinuity(FALSE);
            sample->SetPreroll(FALSE);
            nextStart = stop;

            hr = inputPin_->Receive(sample);
            sample->Release();
            if (FAILED(hr))
                break;
        }
    }

    std::atomic<long> ref_;
    CPS3EyeFilter *filter_;
    IPin *connectedPin_ = nullptr;
    IMemInputPin *inputPin_ = nullptr;
    IMemAllocator *allocator_ = nullptr;
    int selectedFormat_ = 0;

    Camera camera_;
    std::thread worker_;
    std::atomic<bool> stopRequested_{false};
    bool streaming_ = false;
};

CPS3EyeFilter::CPS3EyeFilter()
{
    g_liveObjects.fetch_add(1);
    std::wcsncpy(name_, kFilterName, 127);
    pin_ = new CPS3EyePin(this);
}

CPS3EyeFilter::~CPS3EyeFilter()
{
    if (pin_) {
        pin_->Release();
        pin_ = nullptr;
    }
    if (clock_) {
        clock_->Release();
        clock_ = nullptr;
    }
    g_liveObjects.fetch_sub(1);
}

HRESULT STDMETHODCALLTYPE CPS3EyeFilter::Stop()
{
    if (pin_)
        pin_->StopStreaming();
    state_ = State_Stopped;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE CPS3EyeFilter::Pause()
{
    if (state_ == State_Running && pin_)
        pin_->StopStreaming();
    state_ = State_Paused;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE CPS3EyeFilter::Run(REFERENCE_TIME)
{
    if (state_ != State_Running && pin_) {
        const HRESULT hr = pin_->StartStreaming();
        if (FAILED(hr))
            return hr;
    }
    state_ = State_Running;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE CPS3EyeFilter::EnumPins(IEnumPins **ppEnum)
{
    if (!ppEnum)
        return E_POINTER;
    *ppEnum = new PinEnumerator(pin_);
    return S_OK;
}

HRESULT STDMETHODCALLTYPE CPS3EyeFilter::FindPin(LPCWSTR Id, IPin **ppPin)
{
    if (!ppPin)
        return E_POINTER;
    if (Id && (_wcsicmp(Id, L"Output") == 0 || _wcsicmp(Id, L"Capture") == 0)) {
        *ppPin = static_cast<IPin *>(pin_);
        pin_->AddRef();
        return S_OK;
    }
    *ppPin = nullptr;
    return VFW_E_NOT_FOUND;
}

// ---------------------------------------------------------------------------
// Class factory and DLL entry points
// ---------------------------------------------------------------------------

class ClassFactory final : public IClassFactory {
public:
    ClassFactory() : ref_(1) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override
    {
        if (!ppv)
            return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IClassFactory) {
            *ppv = static_cast<IClassFactory *>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(++ref_); }

    ULONG STDMETHODCALLTYPE Release() override
    {
        const long r = --ref_;
        if (r == 0) {
            delete this;
            return 0;
        }
        return static_cast<ULONG>(r);
    }

    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown *pUnkOuter, REFIID riid,
                                             void **ppvObject) override
    {
        if (pUnkOuter)
            return CLASS_E_NOAGGREGATION;
        if (!ppvObject)
            return E_POINTER;
        auto *filter = new CPS3EyeFilter();
        const HRESULT hr = filter->QueryInterface(riid, ppvObject);
        filter->Release();
        return hr;
    }

    HRESULT STDMETHODCALLTYPE LockServer(BOOL fLock) override
    {
        if (fLock)
            g_serverLocks.fetch_add(1);
        else
            g_serverLocks.fetch_sub(1);
        return S_OK;
    }

private:
    std::atomic<long> ref_;
};

HRESULT regSetString(HKEY root, const wchar_t *subKey, const wchar_t *valueName,
                     const wchar_t *data)
{
    HKEY key = nullptr;
    LONG result = RegCreateKeyExW(root, subKey, 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr);
    if (result != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(result);
    const DWORD bytes = static_cast<DWORD>((wcslen(data) + 1) * sizeof(wchar_t));
    result = RegSetValueExW(key, valueName, 0, REG_SZ, reinterpret_cast<const BYTE *>(data), bytes);
    RegCloseKey(key);
    return HRESULT_FROM_WIN32(result);
}

std::wstring clsidString(const CLSID &clsid)
{
    wchar_t buffer[64] = {};
    StringFromGUID2(clsid, buffer, 64);
    return buffer;
}

HRESULT registerFilter()
{
    wchar_t modulePath[MAX_PATH] = {};
    if (!GetModuleFileNameW(g_hInstance, modulePath, MAX_PATH))
        return HRESULT_FROM_WIN32(GetLastError());

    const std::wstring clsid = clsidString(CLSID_PS3EyeFilter);
    const std::wstring base = L"Software\\Classes\\CLSID\\" + clsid;
    HRESULT hr = regSetString(HKEY_LOCAL_MACHINE, base.c_str(), nullptr, kFilterName);
    if (FAILED(hr))
        return hr;
    hr = regSetString(HKEY_LOCAL_MACHINE, (base + L"\\InprocServer32").c_str(), nullptr,
                      modulePath);
    if (FAILED(hr))
        return hr;
    hr = regSetString(HKEY_LOCAL_MACHINE, (base + L"\\InprocServer32").c_str(),
                      L"ThreadingModel", L"Both");
    if (FAILED(hr))
        return hr;

    const HRESULT comInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IFilterMapper2 *mapper = nullptr;
    hr = CoCreateInstance(CLSID_FilterMapper2, nullptr, CLSCTX_INPROC_SERVER,
                          IID_IFilterMapper2, reinterpret_cast<void **>(&mapper));
    if (SUCCEEDED(hr) && mapper) {
        static const REGPINTYPES mediaTypes[] = {
            {&MEDIATYPE_Video, &MEDIASUBTYPE_YUY2},
            {&MEDIATYPE_Video, &MEDIASUBTYPE_RGB24},
        };
        REGFILTERPINS2 pin{};
        pin.dwFlags = REG_PINFLAG_B_OUTPUT;
        pin.cInstances = 1;
        pin.nMediaTypes = static_cast<UINT>(sizeof(mediaTypes) / sizeof(mediaTypes[0]));
        pin.lpMediaType = mediaTypes;
        pin.nMediums = 0;
        pin.lpMedium = nullptr;
        pin.clsPinCategory = &PIN_CATEGORY_CAPTURE;

        REGFILTER2 filter{};
        filter.dwVersion = 2;
        filter.dwMerit = MERIT_NORMAL;
        filter.cPins2 = 1;
        filter.rgPins2 = &pin;
        IMoniker *moniker = nullptr;
        hr = mapper->RegisterFilter(CLSID_PS3EyeFilter, kFilterName, &moniker,
                                    &CLSID_VideoInputDeviceCategory, nullptr, &filter);
        if (moniker)
            moniker->Release();
        mapper->Release();
    }
    if (SUCCEEDED(comInit))
        CoUninitialize();
    return hr;
}

HRESULT unregisterFilter()
{
    const HRESULT comInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IFilterMapper2 *mapper = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FilterMapper2, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_IFilterMapper2, reinterpret_cast<void **>(&mapper)))) {
        mapper->UnregisterFilter(&CLSID_VideoInputDeviceCategory, nullptr, CLSID_PS3EyeFilter);
        mapper->Release();
    }
    if (SUCCEEDED(comInit))
        CoUninitialize();
    const std::wstring clsid = clsidString(CLSID_PS3EyeFilter);
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, (L"Software\\Classes\\CLSID\\" + clsid).c_str());
    return S_OK;
}

} // namespace

extern "C" BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        g_hInstance = instance;
        DisableThreadLibraryCalls(instance);
    }
    return TRUE;
}

extern "C" __declspec(dllexport) HRESULT STDMETHODCALLTYPE
DllGetClassObject(REFCLSID rclsid, REFIID riid, void **ppv)
{
    if (!ppv)
        return E_POINTER;
    *ppv = nullptr;
    if (!IsEqualCLSID(rclsid, CLSID_PS3EyeFilter))
        return CLASS_E_CLASSNOTAVAILABLE;
    auto *factory = new ClassFactory();
    const HRESULT hr = factory->QueryInterface(riid, ppv);
    factory->Release();
    return hr;
}

extern "C" __declspec(dllexport) HRESULT STDMETHODCALLTYPE DllCanUnloadNow()
{
    return (g_liveObjects.load() == 0 && g_serverLocks.load() == 0) ? S_OK : S_FALSE;
}

extern "C" __declspec(dllexport) HRESULT STDMETHODCALLTYPE DllRegisterServer()
{
    return registerFilter();
}

extern "C" __declspec(dllexport) HRESULT STDMETHODCALLTYPE DllUnregisterServer()
{
    return unregisterFilter();
}
