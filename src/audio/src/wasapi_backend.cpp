// SPDX-License-Identifier: GPL-3.0-or-later
// Native WASAPI backend: shared, exclusive and loopback streams; device enumeration and notifications.
#ifdef _WIN32

#include "aether/audio/clock_monitor.hpp"
#include "internal.hpp"

#include <windows.h>
#include <audioclient.h>
#include <avrt.h>
#include <mmdeviceapi.h>
#include <mmreg.h>
#include <propidl.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <format>
#include <future>
#include <thread>

#ifndef AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
#define AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM 0x80000000
#endif
#ifndef AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY
#define AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY 0x08000000
#endif

namespace aether::audio {
namespace {

// GUIDs defined locally so the backend builds identically with MSVC and MinGW-w64 headers.
const CLSID kClsidEnumerator = {0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}};
const IID kIidEnumerator = {0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}};
const IID kIidAudioClient = {0x1CB9AD4C, 0xDBFA, 0x4C32, {0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2}};
const IID kIidCaptureClient = {0xC8ADBD64, 0xE71E, 0x48A0, {0xA4, 0xDE, 0x18, 0x5C, 0x39, 0x5C, 0xD3, 0x17}};
const IID kIidRenderClient = {0xF294ACFC, 0x3146, 0x4483, {0xA7, 0xBF, 0xAD, 0xDC, 0xA7, 0xC2, 0x60, 0xE2}};
const IID kIidAudioClock = {0xCD63314F, 0x3FBA, 0x4A1B, {0x81, 0x2C, 0xEF, 0x96, 0x35, 0x87, 0x28, 0xE7}};
const IID kIidNotificationClient = {0x7991EEC9, 0x7E89, 0x4D85, {0x83, 0x90, 0x6C, 0x70, 0x3C, 0xEC, 0x60, 0xC0}};
const GUID kSubtypePcm = {0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}};
const GUID kSubtypeFloat = {0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}};
const PROPERTYKEY kPkeyFriendlyName = {{0xA45C254E, 0xDF1C, 0x4EFD, {0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0}}, 14};
const PROPERTYKEY kPkeyDeviceFormat = {{0xF19F064D, 0x082C, 0x4E27, {0xBC, 0x73, 0x68, 0x82, 0xA1, 0xBB, 0x8E, 0x4C}}, 0};

constexpr std::string_view kPrefix = "wasapi:";
constexpr std::string_view kLoopPrefix = "wasapi-loopback:";

template <class T>
class ComPtr {
public:
    ComPtr() = default;
    ~ComPtr() { reset(); }
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    T* operator->() const { return p_; }
    T* get() const { return p_; }
    T** put() {
        reset();
        return &p_;
    }
    void** putVoid() { return reinterpret_cast<void**>(put()); }
    void reset() {
        if (p_) p_->Release();
        p_ = nullptr;
    }
    explicit operator bool() const { return p_ != nullptr; }

private:
    T* p_ = nullptr;
};

// CoInitializeEx in the multithreaded apartment when possible; tolerates threads that are already STA.
class ComScope {
public:
    ComScope() : hr_(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
    ~ComScope() {
        if (SUCCEEDED(hr_)) CoUninitialize();
    }

private:
    HRESULT hr_;
};

std::string utf8(const wchar_t* w) {
    if (!w) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<std::size_t>(std::max(0, n - 1)), '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring wide(std::string_view s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string describe(HRESULT hr) {
    switch (hr) {
        case E_ACCESSDENIED:
            return "Access denied. Check Windows Settings > Privacy & security > Microphone (allow desktop apps).";
        case AUDCLNT_E_DEVICE_INVALIDATED: return "The audio device was removed, disabled or changed its format.";
        case AUDCLNT_E_DEVICE_IN_USE: return "The device is in use by another application in exclusive mode.";
        case AUDCLNT_E_UNSUPPORTED_FORMAT: return "The device does not support the requested sample rate / format.";
        case AUDCLNT_E_EXCLUSIVE_MODE_NOT_ALLOWED:
            return "Exclusive mode is disabled for this device (Sound control panel > Advanced).";
        case AUDCLNT_E_BUFFER_SIZE_ERROR: return "The requested buffer size is not supported by the device.";
        case AUDCLNT_E_ENDPOINT_CREATE_FAILED: return "The audio endpoint could not be created.";
        case AUDCLNT_E_SERVICE_NOT_RUNNING: return "The Windows Audio service is not running.";
        case AUDCLNT_E_CPUUSAGE_EXCEEDED: return "Audio engine CPU usage exceeded.";
        default: break;
    }
    wchar_t* msg = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr,
                   static_cast<DWORD>(hr), 0, reinterpret_cast<LPWSTR>(&msg), 0, nullptr);
    std::string text = msg ? utf8(msg) : std::string();
    if (msg) LocalFree(msg);
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) text.pop_back();
    return std::format("HRESULT 0x{:08X}{}{}", static_cast<unsigned>(hr), text.empty() ? "" : ": ", text);
}

SampleFormat formatOf(const WAVEFORMATEX* w) {
    if (!w) return SampleFormat::Unknown;
    bool isFloat = w->wFormatTag == WAVE_FORMAT_IEEE_FLOAT;
    int valid = w->wBitsPerSample;
    if (w->wFormatTag == WAVE_FORMAT_EXTENSIBLE && w->cbSize >= 22) {
        const auto* x = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(w);
        isFloat = IsEqualGUID(x->SubFormat, kSubtypeFloat);
        if (!isFloat && !IsEqualGUID(x->SubFormat, kSubtypePcm)) return SampleFormat::Unknown;
        valid = x->Samples.wValidBitsPerSample ? x->Samples.wValidBitsPerSample : w->wBitsPerSample;
    } else if (w->wFormatTag != WAVE_FORMAT_PCM && !isFloat) {
        return SampleFormat::Unknown;
    }
    if (isFloat) return w->wBitsPerSample == 64 ? SampleFormat::Float64 : SampleFormat::Float32;
    switch (w->wBitsPerSample) {
        case 16: return SampleFormat::Int16;
        case 24: return SampleFormat::Int24;
        case 32: return valid == 24 ? SampleFormat::Int24In32 : SampleFormat::Int32;
        default: return SampleFormat::Unknown;
    }
}

DWORD channelMaskOf(const WAVEFORMATEX* w) {
    if (w && w->wFormatTag == WAVE_FORMAT_EXTENSIBLE && w->cbSize >= 22)
        return reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(w)->dwChannelMask;
    return 0;
}

WAVEFORMATEXTENSIBLE makeFormat(SampleFormat f, int channels, DWORD rate, DWORD mask) {
    WAVEFORMATEXTENSIBLE x{};
    const int container = f == SampleFormat::Int16 ? 16 : f == SampleFormat::Int24 ? 24 : f == SampleFormat::Float64 ? 64 : 32;
    const int valid = f == SampleFormat::Int24In32 ? 24 : container;
    x.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    x.Format.nChannels = static_cast<WORD>(channels);
    x.Format.nSamplesPerSec = rate;
    x.Format.wBitsPerSample = static_cast<WORD>(container);
    x.Format.nBlockAlign = static_cast<WORD>(channels * container / 8);
    x.Format.nAvgBytesPerSec = rate * x.Format.nBlockAlign;
    x.Format.cbSize = 22;
    x.Samples.wValidBitsPerSample = static_cast<WORD>(valid);
    x.dwChannelMask = mask;
    x.SubFormat = (f == SampleFormat::Float32 || f == SampleFormat::Float64) ? kSubtypeFloat : kSubtypePcm;
    return x;
}

std::vector<std::string> channelNames(DWORD mask, int channels, bool input) {
    static constexpr std::pair<DWORD, const char*> kSpk[] = {
        {0x1, "L"},     {0x2, "R"},      {0x4, "C"},       {0x8, "LFE"},     {0x10, "Ls (back)"}, {0x20, "Rs (back)"},
        {0x40, "Lc"},   {0x80, "Rc"},    {0x100, "Cs"},    {0x200, "Ls"},    {0x400, "Rs"},       {0x800, "Top C"},
        {0x1000, "TFL"}, {0x2000, "TFC"}, {0x4000, "TFR"}, {0x8000, "TBL"}, {0x10000, "TBC"},    {0x20000, "TBR"},
    };
    std::vector<std::string> names;
    for (const auto& [bit, n] : kSpk)
        if ((mask & bit) && static_cast<int>(names.size()) < channels) names.emplace_back(n);
    for (int c = static_cast<int>(names.size()); c < channels; ++c) names.push_back(std::format("{} {}", input ? "In" : "Out", c + 1));
    if (input && mask == 0)
        for (int c = 0; c < channels; ++c) names[static_cast<std::size_t>(c)] = std::format("In {}", c + 1);
    return names;
}

std::string friendlyName(IMMDevice* dev) {
    ComPtr<IPropertyStore> props;
    if (FAILED(dev->OpenPropertyStore(STGM_READ, props.put()))) return "Unknown device";
    PROPVARIANT pv;
    PropVariantInit(&pv);
    std::string name = "Unknown device";
    if (SUCCEEDED(props->GetValue(kPkeyFriendlyName, &pv)) && pv.vt == VT_LPWSTR) name = utf8(pv.pwszVal);
    PropVariantClear(&pv);
    return name;
}

std::wstring defaultId(IMMDeviceEnumerator* en, EDataFlow flow) {
    ComPtr<IMMDevice> d;
    if (FAILED(en->GetDefaultAudioEndpoint(flow, eConsole, d.put()))) return {};
    LPWSTR id = nullptr;
    std::wstring r;
    if (SUCCEEDED(d->GetId(&id))) r = id;
    CoTaskMemFree(id);
    return r;
}

// ------------------------------------------------------------------------------------------------
class WasapiStream final : public Stream {
public:
    WasapiStream(StreamConfig cfg, Direction dir, bool loopback, InputSink* sink, OutputSource* src)
        : cfg_(std::move(cfg)), dir_(dir), loopback_(loopback), sink_(sink), src_(src) {
        const std::string_view id = cfg_.deviceId;
        endpoint_ = wide(id.substr(loopback ? kLoopPrefix.size() : kPrefix.size()));
        status_.deviceId = cfg_.deviceId;
        status_.direction = dir;
        status_.mode = loopback ? ShareMode::Shared : cfg_.mode;
    }
    ~WasapiStream() override { stop(); }

    bool start(std::string* error) override {
        if (thread_.joinable()) return true;
        stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        std::promise<std::string> init;
        auto fut = init.get_future();
        thread_ = std::thread([this, p = std::move(init)]() mutable { run(p); });
        const std::string err = fut.get();
        if (!err.empty()) {
            thread_.join();
            CloseHandle(stopEvent_);
            stopEvent_ = nullptr;
            if (error) *error = err;
            return false;
        }
        return true;
    }

    void stop() override {
        if (!thread_.joinable()) return;
        SetEvent(stopEvent_);
        thread_.join();
        CloseHandle(stopEvent_);
        stopEvent_ = nullptr;
    }

    StreamStatus status() const override {
        std::lock_guard lock(mutex_);
        StreamStatus s = status_;
        s.frames = frames_.load();
        s.callbacks = callbacks_.load();
        s.glitches = glitches_.load();
        s.xruns = xruns_.load();
        s.measuredRate = clock_.rate();
        s.clockPpm = clock_.ppm();
        return s;
    }

private:
    void setState(StreamState st, std::string err = {}) {
        std::lock_guard lock(mutex_);
        status_.state = st;
        status_.error = std::move(err);
    }

    std::string open() {
        ComPtr<IMMDeviceEnumerator> en;
        HRESULT hr = CoCreateInstance(kClsidEnumerator, nullptr, CLSCTX_ALL, kIidEnumerator, en.putVoid());
        if (FAILED(hr)) return "Cannot create the WASAPI device enumerator: " + describe(hr);
        hr = en->GetDevice(endpoint_.c_str(), device_.put());
        if (FAILED(hr)) return "Audio device not found (unplugged?): " + describe(hr);
        {
            std::lock_guard lock(mutex_);
            status_.deviceName = friendlyName(device_.get());
        }
        hr = device_->Activate(kIidAudioClient, CLSCTX_ALL, nullptr, client_.putVoid());
        if (FAILED(hr)) return describe(hr);

        WAVEFORMATEX* mix = nullptr;
        hr = client_->GetMixFormat(&mix);
        if (FAILED(hr)) return describe(hr);
        const int mixChannels = mix->nChannels;
        const double mixRate = mix->nSamplesPerSec;
        const DWORD mask = channelMaskOf(mix);
        WAVEFORMATEXTENSIBLE fmt{};
        std::memcpy(&fmt, mix, std::min<std::size_t>(sizeof(fmt), sizeof(WAVEFORMATEX) + mix->cbSize));
        CoTaskMemFree(mix);

        REFERENCE_TIME defPeriod = 0, minPeriod = 0;
        client_->GetDevicePeriod(&defPeriod, &minPeriod);
        const double rate = cfg_.sampleRate > 0 ? cfg_.sampleRate : mixRate;
        auto framesToHns = [&](double frames) { return static_cast<REFERENCE_TIME>(std::llround(frames * 1e7 / rate)); };

        if (loopback_ || cfg_.mode == ShareMode::Shared) {
            DWORD flags = loopback_ ? AUDCLNT_STREAMFLAGS_LOOPBACK : AUDCLNT_STREAMFLAGS_EVENTCALLBACK;
            if (std::abs(rate - mixRate) > 0.5) {
                if (!cfg_.allowResampling || loopback_)
                    return std::format(
                        "The device runs at {} Hz in shared mode, {} Hz was requested. Change the device format in the "
                        "Windows Sound settings, use exclusive mode, or allow resampling.",
                        mixRate, rate);
                fmt = makeFormat(SampleFormat::Float32, mixChannels, static_cast<DWORD>(rate), mask);
                flags |= AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
            }
            const REFERENCE_TIME dur = cfg_.bufferFrames > 0 ? std::max(framesToHns(cfg_.bufferFrames), defPeriod) : 0;
            hr = client_->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, dur, 0, &fmt.Format, nullptr);
            if (FAILED(hr)) return describe(hr);
        } else {
            const int channels = cfg_.channels > 0 ? cfg_.channels : mixChannels;
            std::vector<SampleFormat> order = {cfg_.preferredFormat, SampleFormat::Float32, SampleFormat::Int32,
                                               SampleFormat::Int24In32, SampleFormat::Int24, SampleFormat::Int16};
            bool found = false;
            for (SampleFormat f : order) {
                if (f == SampleFormat::Unknown || f == SampleFormat::Float64) continue;
                auto cand = makeFormat(f, channels, static_cast<DWORD>(rate), channels == mixChannels ? mask : 0);
                if (client_->IsFormatSupported(AUDCLNT_SHAREMODE_EXCLUSIVE, &cand.Format, nullptr) == S_OK) {
                    fmt = cand;
                    found = true;
                    break;
                }
            }
            if (!found) return std::format("The device does not accept {} Hz / {} channels in exclusive mode.", rate, channels);
            REFERENCE_TIME period = cfg_.bufferFrames > 0 ? std::max(framesToHns(cfg_.bufferFrames), minPeriod) : defPeriod;
            hr = client_->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, period, period, &fmt.Format, nullptr);
            if (hr == AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED) {
                UINT32 aligned = 0;
                client_->GetBufferSize(&aligned);
                period = framesToHns(aligned);
                client_.reset();
                hr = device_->Activate(kIidAudioClient, CLSCTX_ALL, nullptr, client_.putVoid());
                if (SUCCEEDED(hr))
                    hr = client_->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, period, period, &fmt.Format, nullptr);
            }
            if (FAILED(hr)) return describe(hr);
        }

        format_ = formatOf(&fmt.Format);
        if (format_ == SampleFormat::Unknown) return "Unsupported device sample format";
        channels_ = fmt.Format.nChannels;
        rate_ = fmt.Format.nSamplesPerSec;
        UINT32 bufFrames = 0;
        client_->GetBufferSize(&bufFrames);
        bufferFrames_ = bufFrames;
        REFERENCE_TIME latency = 0;
        client_->GetStreamLatency(&latency);
        periodMs_ = static_cast<double>(cfg_.mode == ShareMode::Exclusive && !loopback_ ? 1e3 * bufFrames / rate_ : defPeriod / 1e4);

        audioEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!loopback_) {
            hr = client_->SetEventHandle(audioEvent_);
            if (FAILED(hr)) return describe(hr);
        }
        if (dir_ == Direction::Input)
            hr = client_->GetService(kIidCaptureClient, capture_.putVoid());
        else
            hr = client_->GetService(kIidRenderClient, render_.putVoid());
        if (FAILED(hr)) return describe(hr);
        if (dir_ == Direction::Output && SUCCEEDED(client_->GetService(kIidAudioClock, audioClock_.putVoid())))
            audioClock_->GetFrequency(&clockFreq_);

        buffer_.assign(static_cast<std::size_t>(bufFrames) * static_cast<std::size_t>(channels_) * 2, 0.0f);
        clock_.reset(rate_);
        std::lock_guard lock(mutex_);
        status_.format = format_;
        status_.sampleRate = rate_;
        status_.channels = channels_;
        status_.bufferFrames = static_cast<int>(bufFrames);
        status_.latencyMs = latency / 1e4 + periodMs_;
        return {};
    }

    void run(std::promise<std::string>& init) {
        ComScope com;
        std::string err = open();
        if (!err.empty()) {
            release();
            setState(StreamState::Error, err);
            init.set_value(err);
            return;
        }
        DWORD taskIndex = 0;
        HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIndex);
        if (dir_ == Direction::Output) {
            BYTE* data = nullptr;
            if (SUCCEEDED(render_->GetBuffer(bufferFrames_, &data))) render_->ReleaseBuffer(bufferFrames_, AUDCLNT_BUFFERFLAGS_SILENT);
        }
        HRESULT hr = client_->Start();
        if (FAILED(hr)) {
            err = describe(hr);
            if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
            release();
            setState(StreamState::Error, err);
            init.set_value(err);
            return;
        }
        setState(StreamState::Running);
        init.set_value({});

        const HANDLE waits[2] = {stopEvent_, audioEvent_};
        const DWORD pollMs = static_cast<DWORD>(std::clamp(periodMs_ / 2.0, 1.0, 20.0));
        while (true) {
            const DWORD w = loopback_ ? WaitForSingleObject(stopEvent_, pollMs) : WaitForMultipleObjects(2, waits, FALSE, 2000);
            if (w == WAIT_OBJECT_0) break;
            if (!loopback_ && w == WAIT_TIMEOUT) {
                ++glitches_;  // the device stopped delivering events
                continue;
            }
            hr = dir_ == Direction::Input ? serviceCapture() : serviceRender();
            if (FAILED(hr)) {
                if (hr == AUDCLNT_E_DEVICE_INVALIDATED || hr == AUDCLNT_E_SERVICE_NOT_RUNNING)
                    setState(StreamState::DeviceLost, describe(hr));
                else
                    setState(StreamState::Error, describe(hr));
                break;
            }
        }
        client_->Stop();
        if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
        release();
        std::lock_guard lock(mutex_);
        if (status_.state == StreamState::Running) status_.state = StreamState::Stopped;
    }

    HRESULT serviceCapture() {
        UINT32 packet = 0;
        HRESULT hr = capture_->GetNextPacketSize(&packet);
        while (SUCCEEDED(hr) && packet > 0) {
            BYTE* data = nullptr;
            UINT32 frames = 0;
            DWORD flags = 0;
            UINT64 devPos = 0, qpc = 0;
            hr = capture_->GetBuffer(&data, &frames, &flags, &devPos, &qpc);
            if (FAILED(hr)) return hr;
            if (hr == AUDCLNT_S_BUFFER_EMPTY || frames == 0) break;
            const bool disc = (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) != 0;
            if (disc && callbacks_ > 0) ++glitches_;
            const std::size_t samples = static_cast<std::size_t>(frames) * static_cast<std::size_t>(channels_);
            if (samples <= buffer_.size()) {
                if (flags & AUDCLNT_BUFFERFLAGS_SILENT)
                    std::fill_n(buffer_.begin(), samples, 0.0f);
                else
                    convertToFloat(data, format_, buffer_.data(), samples);
                StreamTiming t;
                t.framePosition = static_cast<std::int64_t>(devPos);
                t.qpc100ns = static_cast<std::int64_t>(qpc);
                t.discontinuity = disc;
                if (!(flags & AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR)) clock_.update(t.framePosition, t.qpc100ns);
                sink_->onInput(buffer_.data(), frames, channels_, t);
            } else {
                ++xruns_;  // packet larger than the preallocated buffer; cannot happen with sane drivers
            }
            hr = capture_->ReleaseBuffer(frames);
            if (FAILED(hr)) return hr;
            frames_ += frames;
            ++callbacks_;
            hr = capture_->GetNextPacketSize(&packet);
        }
        return hr;
    }

    HRESULT serviceRender() {
        UINT32 avail = bufferFrames_;
        if (cfg_.mode == ShareMode::Shared) {
            UINT32 pad = 0;
            HRESULT hr = client_->GetCurrentPadding(&pad);
            if (FAILED(hr)) return hr;
            if (pad == 0 && callbacks_ > 2) ++xruns_;  // the engine drained the whole buffer: underrun
            avail = bufferFrames_ - pad;
        }
        if (avail == 0) return S_OK;
        BYTE* data = nullptr;
        HRESULT hr = render_->GetBuffer(avail, &data);
        if (FAILED(hr)) return hr;
        StreamTiming t;
        t.framePosition = renderPos_;
        t.qpc100ns = systemTime100ns();
        const std::size_t samples = static_cast<std::size_t>(avail) * static_cast<std::size_t>(channels_);
        src_->onOutput(buffer_.data(), avail, channels_, t);
        convertFromFloat(buffer_.data(), format_, data, samples);
        hr = render_->ReleaseBuffer(avail, 0);
        if (FAILED(hr)) return hr;
        renderPos_ += avail;
        frames_ += avail;
        ++callbacks_;
        if (audioClock_ && clockFreq_ > 0) {
            UINT64 pos = 0, qpc = 0;
            if (SUCCEEDED(audioClock_->GetPosition(&pos, &qpc)))
                clock_.update(static_cast<std::int64_t>(static_cast<double>(pos) * rate_ / static_cast<double>(clockFreq_)),
                              static_cast<std::int64_t>(qpc));
        }
        return S_OK;
    }

    void release() {
        capture_.reset();
        render_.reset();
        audioClock_.reset();
        client_.reset();
        device_.reset();
        if (audioEvent_) CloseHandle(audioEvent_);
        audioEvent_ = nullptr;
    }

    StreamConfig cfg_;
    Direction dir_;
    bool loopback_;
    InputSink* sink_;
    OutputSource* src_;
    std::wstring endpoint_;

    ComPtr<IMMDevice> device_;
    ComPtr<IAudioClient> client_;
    ComPtr<IAudioCaptureClient> capture_;
    ComPtr<IAudioRenderClient> render_;
    ComPtr<IAudioClock> audioClock_;
    UINT64 clockFreq_ = 0;
    HANDLE audioEvent_ = nullptr;
    HANDLE stopEvent_ = nullptr;
    SampleFormat format_ = SampleFormat::Unknown;
    int channels_ = 0;
    double rate_ = 0.0;
    UINT32 bufferFrames_ = 0;
    double periodMs_ = 10.0;
    std::int64_t renderPos_ = 0;
    std::vector<float> buffer_;

    mutable std::mutex mutex_;
    StreamStatus status_;
    std::atomic<std::uint64_t> frames_{0}, callbacks_{0}, glitches_{0}, xruns_{0};
    ClockMonitor clock_;
    std::thread thread_;
};

// ------------------------------------------------------------------------------------------------
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wnon-virtual-dtor"  // COM objects are destroyed by Release(), never via the base
#endif
class NotificationClient final : public IMMNotificationClient {
public:
    explicit NotificationClient(std::function<void(const DeviceEvent&)> h) : handler_(std::move(h)) {}
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&ref_)); }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG r = InterlockedDecrement(&ref_);
        if (r == 0) delete this;
        return static_cast<ULONG>(r);
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, kIidNotificationClient)) {
            *out = static_cast<IMMNotificationClient*>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR id, DWORD) override {
        emit(DeviceEvent::Kind::StateChanged, id);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR id) override {
        emit(DeviceEvent::Kind::Added, id);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR id) override {
        emit(DeviceEvent::Kind::Removed, id);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow, ERole role, LPCWSTR id) override {
        if (role == eConsole) emit(DeviceEvent::Kind::DefaultChanged, id);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR id, const PROPERTYKEY key) override {
        if (IsEqualGUID(key.fmtid, kPkeyDeviceFormat.fmtid) && key.pid == kPkeyDeviceFormat.pid)
            emit(DeviceEvent::Kind::FormatChanged, id);
        return S_OK;
    }

private:
    void emit(DeviceEvent::Kind k, LPCWSTR id) {
        DeviceEvent e;
        e.kind = k;
        e.deviceId = std::string(kPrefix) + utf8(id);
        if (handler_) handler_(e);
    }
    LONG ref_ = 1;
    std::function<void(const DeviceEvent&)> handler_;
};

#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

class WasapiBackend final : public AudioBackend {
public:
    ~WasapiBackend() override { stopNotifications(); }

    std::string_view name() const override { return "WASAPI"; }
    bool owns(std::string_view id) const override { return id.starts_with(kPrefix) || id.starts_with(kLoopPrefix); }

    std::vector<DeviceInfo> enumerate(bool detailed) override {
        ComScope com;
        std::vector<DeviceInfo> out;
        ComPtr<IMMDeviceEnumerator> en;
        if (FAILED(CoCreateInstance(kClsidEnumerator, nullptr, CLSCTX_ALL, kIidEnumerator, en.putVoid()))) return out;
        const std::wstring defIn = defaultId(en.get(), eCapture), defOut = defaultId(en.get(), eRender);
        for (EDataFlow flow : {eCapture, eRender}) {
            ComPtr<IMMDeviceCollection> col;
            if (FAILED(en->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, col.put()))) continue;
            UINT count = 0;
            col->GetCount(&count);
            for (UINT i = 0; i < count; ++i) {
                ComPtr<IMMDevice> dev;
                if (FAILED(col->Item(i, dev.put()))) continue;
                LPWSTR wid = nullptr;
                if (FAILED(dev->GetId(&wid))) continue;
                const std::wstring idw = wid;
                CoTaskMemFree(wid);
                DeviceInfo d;
                if (!describeDevice(dev.get(), flow == eCapture, detailed, d)) continue;
                d.id = std::string(kPrefix) + utf8(idw.c_str());
                d.isDefault = idw == (flow == eCapture ? defIn : defOut);
                out.push_back(d);
                if (flow == eRender) {
                    DeviceInfo lb = d;
                    lb.id = std::string(kLoopPrefix) + utf8(idw.c_str());
                    lb.name = d.name + " (loopback)";
                    lb.backend = "WASAPI loopback";
                    lb.isInput = true;
                    lb.isOutput = false;
                    lb.inputChannels = d.outputChannels;
                    lb.outputChannels = 0;
                    lb.sampleRates = {d.defaultSampleRate};
                    lb.formats = {d.defaultFormat};
                    lb.supportsExclusive = false;
                    lb.isDefault = false;
                    out.push_back(lb);
                }
            }
        }
        return out;
    }

    std::unique_ptr<Stream> createInput(const StreamConfig& cfg, InputSink* sink) override {
        return std::make_unique<WasapiStream>(cfg, Direction::Input, cfg.deviceId.starts_with(kLoopPrefix), sink, nullptr);
    }
    std::unique_ptr<Stream> createOutput(const StreamConfig& cfg, OutputSource* src) override {
        if (cfg.deviceId.starts_with(kLoopPrefix)) return nullptr;
        return std::make_unique<WasapiStream>(cfg, Direction::Output, false, nullptr, src);
    }

    void setDeviceEventHandler(std::function<void(const DeviceEvent&)> handler) override {
        stopNotifications();
        if (!handler) return;
        stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        notifyThread_ = std::thread([this, h = std::move(handler)]() mutable {
            ComScope com;
            ComPtr<IMMDeviceEnumerator> en;
            if (FAILED(CoCreateInstance(kClsidEnumerator, nullptr, CLSCTX_ALL, kIidEnumerator, en.putVoid()))) return;
            auto* client = new NotificationClient(std::move(h));
            if (SUCCEEDED(en->RegisterEndpointNotificationCallback(client))) {
                WaitForSingleObject(stopEvent_, INFINITE);
                en->UnregisterEndpointNotificationCallback(client);
            }
            client->Release();
        });
    }

private:
    static bool describeDevice(IMMDevice* dev, bool input, bool detailed, DeviceInfo& d) {
        d.name = friendlyName(dev);
        d.backend = "WASAPI";
        d.isInput = input;
        d.isOutput = !input;
        ComPtr<IAudioClient> ac;
        if (FAILED(dev->Activate(kIidAudioClient, CLSCTX_ALL, nullptr, ac.putVoid()))) return false;
        WAVEFORMATEX* mix = nullptr;
        if (FAILED(ac->GetMixFormat(&mix))) return false;
        const int ch = mix->nChannels;
        const DWORD mask = channelMaskOf(mix);
        d.defaultSampleRate = mix->nSamplesPerSec;
        d.defaultFormat = formatOf(mix);
        CoTaskMemFree(mix);
        (input ? d.inputChannels : d.outputChannels) = ch;
        d.channelNames = channelNames(mask, ch, input);
        REFERENCE_TIME def = 0, mn = 0;
        if (SUCCEEDED(ac->GetDevicePeriod(&def, &mn))) {
            d.defaultPeriodMs = def / 1e4;
            d.minimumPeriodMs = mn / 1e4;
        }
        d.sampleRates = {d.defaultSampleRate};
        d.formats = {d.defaultFormat};
        if (detailed) {
            d.detailed = true;
            for (double r : kStandardSampleRates) {
                for (SampleFormat f : {SampleFormat::Float32, SampleFormat::Int32, SampleFormat::Int24In32, SampleFormat::Int24,
                                       SampleFormat::Int16}) {
                    auto fmt = makeFormat(f, ch, static_cast<DWORD>(r), mask);
                    if (ac->IsFormatSupported(AUDCLNT_SHAREMODE_EXCLUSIVE, &fmt.Format, nullptr) == S_OK) {
                        d.supportsExclusive = true;
                        if (std::find(d.sampleRates.begin(), d.sampleRates.end(), r) == d.sampleRates.end()) d.sampleRates.push_back(r);
                        if (std::find(d.formats.begin(), d.formats.end(), f) == d.formats.end()) d.formats.push_back(f);
                    }
                }
            }
            std::sort(d.sampleRates.begin(), d.sampleRates.end());
        }
        const int minFrames = static_cast<int>(std::ceil(d.minimumPeriodMs * d.defaultSampleRate / 1000.0));
        const int defFrames = static_cast<int>(std::lround(d.defaultPeriodMs * d.defaultSampleRate / 1000.0));
        for (int b : {64, 128, 256, 512, 1024, 2048, 4096})
            if (b >= minFrames) d.bufferSizes.push_back(b);
        if (defFrames > 0 && std::find(d.bufferSizes.begin(), d.bufferSizes.end(), defFrames) == d.bufferSizes.end()) {
            d.bufferSizes.push_back(defFrames);
            std::sort(d.bufferSizes.begin(), d.bufferSizes.end());
        }
        return true;
    }

    void stopNotifications() {
        if (notifyThread_.joinable()) {
            SetEvent(stopEvent_);
            notifyThread_.join();
        }
        if (stopEvent_) CloseHandle(stopEvent_);
        stopEvent_ = nullptr;
    }

    std::thread notifyThread_;
    HANDLE stopEvent_ = nullptr;
};

}  // namespace

std::unique_ptr<AudioBackend> createWasapiBackend() { return std::make_unique<WasapiBackend>(); }

}  // namespace aether::audio

#endif  // _WIN32
