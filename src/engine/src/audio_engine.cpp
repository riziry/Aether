// SPDX-License-Identifier: GPL-3.0-or-later
#include "aether/engine/audio_engine.hpp"

#include "aether/audio/audio_file.hpp"
#include "aether/audio/clock_monitor.hpp"
#include "aether/audio/ring_buffer.hpp"
#include "aether/dsp/resample.hpp"
#include "output_mixer.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <format>
#include <map>
#include <shared_mutex>
#include <utility>
#include <thread>

namespace aether::engine {

std::string_view engineEventName(EngineEvent::Kind k) {
    switch (k) {
        case EngineEvent::Kind::DeviceAdded: return "Device added";
        case EngineEvent::Kind::DeviceRemoved: return "Device removed";
        case EngineEvent::Kind::DeviceLost: return "Device lost";
        case EngineEvent::Kind::DeviceRecovered: return "Device recovered";
        case EngineEvent::Kind::DefaultDeviceChanged: return "Default device changed";
        case EngineEvent::Kind::DeviceFormatChanged: return "Device format changed";
        case EngineEvent::Kind::StreamError: return "Stream error";
        case EngineEvent::Kind::InputOverflow: return "Input overflow";
        case EngineEvent::Kind::EmergencyStop: return "Emergency stop";
        case EngineEvent::Kind::Info: return "Info";
    }
    return "Event";
}

namespace {

using Clock = std::chrono::steady_clock;

struct ChannelState {
    ChannelInfo info;
    std::unique_ptr<ChannelHistory> history;
    mutable std::mutex histMutex;  // guards history against non-analysis readers
    // timeline anchor: sample index `anchorIndex` was captured at system time `anchorTime` (100 ns)
    std::int64_t anchorIndex = 0;
    std::int64_t anchorTime = 0;
    std::string timeline;  // channels sharing a timeline map 1:1
    // meter accumulation (analysis thread)
    double msState = 0.0, peakWindow = 0.0, peakHold = 0.0;
    double peakWindowStart = 0.0, peakHoldTime = 0.0, lastClip = -1e9;
    std::uint64_t clips = 0;
    mutable std::mutex meterMutex;
    ChannelMeter meter;
};

struct InputSession final : audio::InputSink {
    audio::StreamConfig cfg;
    std::unique_ptr<audio::Stream> stream;
    std::atomic<int> channels{0};  // 0 until the session is registered with the analysis thread
    double rate = 0.0;
    std::unique_ptr<audio::SpscRingBuffer<float>> ring;
    std::vector<ChannelId> channelIds;
    std::atomic<std::uint32_t> anchorEpoch{0};
    std::atomic<std::int64_t> anchorQpc{0};
    std::atomic<std::uint64_t> overflows{0};
    std::atomic<bool> needAnchor{true};
    // analysis thread
    std::uint32_t seenEpoch = 0;
    std::int64_t written = 0;
    bool lost = false;
    double nextRetry = 0.0;
    std::vector<float> scratch;

    void onInput(const float* data, std::size_t frames, int ch, const audio::StreamTiming& t) noexcept override {
        const int expected = channels.load(std::memory_order_acquire);
        if (expected <= 0) return;  // not registered yet: discard silently, do not anchor
        if (needAnchor.load(std::memory_order_relaxed)) {
            anchorQpc.store(t.qpc100ns ? t.qpc100ns : audio::systemTime100ns(), std::memory_order_relaxed);
            anchorEpoch.fetch_add(1, std::memory_order_release);
            needAnchor.store(false, std::memory_order_relaxed);
        }
        const std::size_t n = frames * static_cast<std::size_t>(ch);
        if (ch != expected || ring->writable() < n) {
            overflows.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        ring->write(data, n);
    }
};

struct OutputSession final : audio::OutputSource {
    audio::StreamConfig cfg;
    std::unique_ptr<audio::Stream> stream;
    int channels = 0;
    double rate = 0.0;
    OutputMixer mixer;
    std::atomic<std::uint32_t> anchorEpoch{0};
    std::atomic<std::int64_t> anchorQpc{0};
    std::atomic<bool> needAnchor{true};
    // analysis thread: frames drained from every slot tap since the stream (re)started
    std::array<std::int64_t, OutputMixer::kSlots> tapDrained{};
    std::uint32_t seenEpoch = 0;
    bool lost = false;
    double nextRetry = 0.0;
    float lastPeak = 0.0f;
    double lastClipTime = -1e9;
    std::uint64_t lastClipCount = 0;
    std::vector<float> scratch;

    void onOutput(float* out, std::size_t frames, int ch, const audio::StreamTiming& t) noexcept override {
        if (needAnchor.load(std::memory_order_relaxed)) {
            anchorQpc.store(t.qpc100ns ? t.qpc100ns : audio::systemTime100ns(), std::memory_order_relaxed);
            anchorEpoch.fetch_add(1, std::memory_order_release);
            needAnchor.store(false, std::memory_order_relaxed);
        }
        mixer.render(out, frames, ch);
    }
};

struct GeneratorState {
    int id = 0;
    GeneratorSettings settings;
    bool enabled = false;
    int slot = -1;
    std::string session;  // output device id the voice lives on
    ChannelId refChannel = kNoChannel;
    std::string error;
};

}  // namespace

struct AudioEngine::Impl final : ProcessContext {
    std::unique_ptr<audio::AudioSystem> system;
    std::atomic<double> fs{0.0};
    Clock::time_point t0 = Clock::now();

    mutable std::shared_mutex chMutex;  // channel map and channel infos
    std::map<ChannelId, std::unique_ptr<ChannelState>> channels;
    std::map<std::string, Calibration> calibrationByKey;
    std::map<std::string, std::string> nameByKey;
    ChannelId nextChannel = 0;

    mutable std::mutex devMutex;  // sessions
    std::map<std::string, std::unique_ptr<InputSession>> inputs;
    std::map<std::string, std::unique_ptr<OutputSession>> outputs;
    std::vector<std::string> lostOutputs;  // analysis thread only: outputs lost in this cycle

    mutable std::mutex engMutex;
    std::vector<std::shared_ptr<MeasurementEngine>> engines;
    int nextEngine = 1;

    mutable std::mutex genMutex;
    std::map<int, GeneratorState> generators;
    int nextGenerator = 1;
    double safetyLimit = kDefaultSafetyLimitDbfs;
    bool emergency = false;

    mutable std::mutex evMutex;
    std::function<void(const EngineEvent&)> handler;
    std::atomic<bool> deviceChange{false};

    std::thread thread;
    std::atomic<bool> stop{false};
    std::atomic<double> load{0.0};

    // ProcessContext ---------------------------------------------------------------------------
    double sampleRate() const override { return fs.load(); }
    const ChannelHistory* history(ChannelId id) const override {
        auto it = channels.find(id);
        return it == channels.end() ? nullptr : it->second->history.get();
    }
    const ChannelInfo* info(ChannelId id) const override {
        auto it = channels.find(id);
        return it == channels.end() ? nullptr : &it->second->info;
    }
    std::int64_t mapIndex(ChannelId from, std::int64_t idx, ChannelId to) const override {
        auto a = channels.find(from), b = channels.find(to);
        if (a == channels.end() || b == channels.end() || a->second->timeline == b->second->timeline) return idx;
        const double rate = fs.load();
        if (rate <= 0.0) return idx;
        const ChannelState& f = *a->second;
        const ChannelState& t = *b->second;
        const double time = static_cast<double>(f.anchorTime) + static_cast<double>(idx - f.anchorIndex) * 1e7 / rate;
        return t.anchorIndex + static_cast<std::int64_t>(std::llround((time - static_cast<double>(t.anchorTime)) * rate / 1e7));
    }
    double timeSeconds() const override { return std::chrono::duration<double>(Clock::now() - t0).count(); }
    bool sameClock(ChannelId a, ChannelId b) const override {
        auto x = channels.find(a), y = channels.find(b);
        if (x == channels.end() || y == channels.end()) return true;
        return x->second->timeline == y->second->timeline;
    }

    // ------------------------------------------------------------------------------------------
    void emit(EngineEvent::Kind k, std::string device, std::string msg) {
        std::function<void(const EngineEvent&)> h;
        {
            std::lock_guard lock(evMutex);
            h = handler;
        }
        if (h) h(EngineEvent{k, std::move(device), std::move(msg)});
    }

    std::size_t historyCapacity() const {
        const double rate = std::max(fs.load(), 48000.0);
        return dsp::nextPowerOfTwo(static_cast<std::size_t>(rate * 20.0));
    }

    // Requires chMutex held exclusively.
    ChannelId attachChannel(const std::string& key, const std::string& deviceId, const std::string& deviceName, int index,
                            const std::string& defaultName, bool isVirtual) {
        for (auto& [id, c] : channels) {
            if (c->info.key == key) {
                c->info.connected = true;
                c->info.deviceName = deviceName;
                c->info.sampleRate = fs.load();
                return id;
            }
        }
        auto c = std::make_unique<ChannelState>();
        c->info.id = nextChannel++;
        c->info.key = key;
        c->info.deviceId = deviceId;
        c->info.deviceName = deviceName;
        c->info.index = index;
        c->info.name = nameByKey.contains(key) ? nameByKey[key] : defaultName;
        c->info.sampleRate = fs.load();
        c->info.connected = true;
        c->info.virtualChannel = isVirtual;
        if (auto it = calibrationByKey.find(key); it != calibrationByKey.end()) c->info.calibration = it->second;
        c->history = std::make_unique<ChannelHistory>(historyCapacity());
        c->timeline = deviceId;
        const ChannelId id = c->info.id;
        channels[id] = std::move(c);
        return id;
    }

    void updateMeters(ChannelState& c, const float* data, std::size_t n, std::size_t stride, double now) {
        double peak = 0.0, ss = 0.0;
        std::uint64_t clip = 0;
        for (std::size_t i = 0; i < n; ++i) {
            const double v = data[i * stride];
            const double a = std::abs(v);
            peak = std::max(peak, a);
            ss += v * v;
            if (a >= 0.9999) ++clip;
        }
        const double rate = fs.load();
        const double dur = rate > 0.0 ? static_cast<double>(n) / rate : 0.0;
        const double alpha = 1.0 - std::exp(-dur / 0.3);
        c.msState += alpha * ((n ? ss / static_cast<double>(n) : 0.0) - c.msState);
        if (now - c.peakWindowStart >= 0.1) {
            c.peakWindowStart = now;
            c.peakWindow = 0.0;
        }
        c.peakWindow = std::max(c.peakWindow, peak);
        if (peak >= c.peakHold || now - c.peakHoldTime > 2.0) {
            c.peakHold = peak;
            c.peakHoldTime = now;
        }
        if (clip) {
            c.clips += clip;
            c.lastClip = now;
        }
        std::lock_guard lock(c.meterMutex);
        c.meter.peakDbfs = dsp::peakToDbfs(c.peakWindow);
        c.meter.rmsDbfs = dsp::meanSquareToDbfs(c.msState);
        c.meter.peakHoldDbfs = dsp::peakToDbfs(c.peakHold);
        c.meter.clipCount = c.clips;
        c.meter.clipping = now - c.lastClip < 2.0;
        c.meter.connected = c.info.connected;
    }

    // Analysis thread, with chMutex (shared) and devMutex held.
    void drainInputs(double now) {
        for (auto& [id, s] : inputs) {
            if (s->lost) continue;
            const std::uint32_t epoch = s->anchorEpoch.load(std::memory_order_acquire);
            if (epoch != s->seenEpoch) {
                // A (re)started stream: its first frame lands at index `written` on our timeline.
                s->seenEpoch = epoch;
                const std::int64_t q = s->anchorQpc.load(std::memory_order_relaxed);
                for (ChannelId c : s->channelIds) {
                    auto it = channels.find(c);
                    if (it == channels.end()) continue;
                    it->second->anchorIndex = s->written;
                    it->second->anchorTime = q;
                }
            }
            const auto ch = static_cast<std::size_t>(s->channels.load());
            if (ch == 0) continue;
            while (true) {
                const std::size_t frames = std::min(s->ring->readable() / ch, s->scratch.size() / ch);
                if (frames == 0) break;
                s->ring->read(s->scratch.data(), frames * ch);
                for (std::size_t c = 0; c < s->channelIds.size(); ++c) {
                    auto it = channels.find(s->channelIds[c]);
                    if (it == channels.end()) continue;
                    ChannelState& cs = *it->second;
                    {
                        std::lock_guard lock(cs.histMutex);
                        cs.history->write(s->scratch.data() + c, frames, ch);
                    }
                    updateMeters(cs, s->scratch.data() + c, frames, ch, now);
                }
                s->written += static_cast<std::int64_t>(frames);
            }
        }
    }

    using TapRefs = std::map<std::pair<std::string, int>, ChannelId>;

    // (session, slot) -> generator reference channel. Taken under genMutex only (never nested in devMutex).
    TapRefs tapRefs() {
        TapRefs refs;
        std::lock_guard lock(genMutex);
        for (const auto& [gid, g] : generators)
            if (g.slot >= 0 && g.refChannel != kNoChannel) refs[{g.session, g.slot}] = g.refChannel;
        return refs;
    }

    void drainTaps(double now, const TapRefs& refs) {
        for (auto& [devId, s] : outputs) {
            if (s->lost) continue;
            const std::uint32_t epoch = s->anchorEpoch.load(std::memory_order_acquire);
            bool restarted = epoch != s->seenEpoch;
            if (restarted) {
                s->seenEpoch = epoch;
                s->tapDrained.fill(0);
            }
            for (int slot = 0; slot < OutputMixer::kSlots; ++slot) {
                auto& tap = s->mixer.tap(slot);
                auto ref = refs.find({devId, slot});
                ChannelState* cs = nullptr;
                if (ref != refs.end()) {
                    auto it = channels.find(ref->second);
                    if (it != channels.end()) cs = it->second.get();
                }
                while (true) {
                    const std::size_t n = std::min(tap.readable(), s->scratch.size());
                    if (n == 0) break;
                    tap.read(s->scratch.data(), n);
                    if (cs) {
                        if (cs->timeline != devId + "#tap" + std::to_string(slot) || restarted) {
                            // (Re)anchor the reference channel to this output stream's timeline.
                            cs->timeline = devId + "#tap" + std::to_string(slot);
                            cs->anchorIndex = cs->history->end();
                            cs->anchorTime = s->anchorQpc.load() + static_cast<std::int64_t>(std::llround(
                                                                       static_cast<double>(s->tapDrained[static_cast<std::size_t>(slot)]) * 1e7 / s->rate));
                            cs->info.connected = true;
                            restarted = false;
                        }
                        {
                            std::lock_guard lock(cs->histMutex);
                            cs->history->write(s->scratch.data(), n);
                        }
                        updateMeters(*cs, s->scratch.data(), n, 1, now);
                    }
                    s->tapDrained[static_cast<std::size_t>(slot)] += static_cast<std::int64_t>(n);
                }
            }
            // output clip / peak bookkeeping
            s->lastPeak = std::max(s->lastPeak * 0.8f, s->mixer.takePeak());
            const auto clips = s->mixer.clipCount();
            if (clips != s->lastClipCount) {
                s->lastClipCount = clips;
                s->lastClipTime = now;
            }
            s->mixer.collectGarbage();
        }
    }

    void checkSessions(double now) {
        const bool change = deviceChange.exchange(false);
        for (auto& [id, s] : inputs) {
            const auto st = s->stream ? s->stream->status() : audio::StreamStatus{};
            if (!s->lost && (st.state == audio::StreamState::DeviceLost || st.state == audio::StreamState::Error)) {
                s->lost = true;
                s->nextRetry = now + 1.0;
                markConnected(s->channelIds, false);
                emit(EngineEvent::Kind::DeviceLost, id, st.error);
            }
            if (s->lost && (change || now >= s->nextRetry)) {
                s->nextRetry = now + 2.0;
                if (s->stream) s->stream->stop();
                std::string err;
                auto stream = system->createInput(s->cfg, s.get(), &err);
                s->ring->skip(s->ring->readable());
                s->needAnchor.store(true);
                if (stream && stream->start(&err)) {
                    s->stream = std::move(stream);
                    s->lost = false;
                    markConnected(s->channelIds, true);
                    emit(EngineEvent::Kind::DeviceRecovered, id, "input stream restarted");
                }
            }
        }
        for (auto& [id, s] : outputs) {
            const auto st = s->stream ? s->stream->status() : audio::StreamStatus{};
            if (!s->lost && (st.state == audio::StreamState::DeviceLost || st.state == audio::StreamState::Error)) {
                s->lost = true;
                s->nextRetry = now + 1.0;
                // Silence the mixer now; the generators themselves are disabled after devMutex is released
                // (lock order genMutex -> devMutex). A reconnected device must never resume test signals on
                // its own.
                s->mixer.emergency();
                lostOutputs.push_back(id);
                emit(EngineEvent::Kind::DeviceLost, id, st.error);
            }
            if (s->lost && (change || now >= s->nextRetry)) {
                s->nextRetry = now + 2.0;
                if (s->stream) s->stream->stop();
                std::string err;
                auto stream = system->createOutput(s->cfg, s.get(), &err);
                s->needAnchor.store(true);
                if (stream && stream->start(&err)) {
                    s->stream = std::move(stream);
                    s->lost = false;
                    emit(EngineEvent::Kind::DeviceRecovered, id, "output stream restarted");
                }
            }
        }
    }

    // Disables every enabled generator on the given (lost) output devices. Called by the analysis thread with
    // chMutex held shared and devMutex released.
    void muteGeneratorsOf(const std::vector<std::string>& devices) {
        std::vector<int> muted;
        {
            std::lock_guard genLock(genMutex);
            std::lock_guard devLock(devMutex);
            for (auto& [gid, g] : generators) {
                if (std::find(devices.begin(), devices.end(), g.session) == devices.end()) continue;
                // The internal reference of a lost output is no longer live (re-marked when its tap restarts).
                if (g.refChannel != kNoChannel)
                    if (auto ch = channels.find(g.refChannel); ch != channels.end()) ch->second->info.connected = false;
                if (!g.enabled) continue;
                g.enabled = false;
                g.error = "muted: its output device was lost; re-enable it when the device is back";
                if (auto out = outputs.find(g.session); out != outputs.end() && g.slot >= 0) out->second->mixer.setTarget(g.slot, 0.0f, 0);
                muted.push_back(gid);
            }
            // The mixer was put into emergency mode when the loss was detected; with every voice on these
            // devices now at zero it can accept new voices again once the user re-enables a generator.
            for (const auto& d : devices)
                if (auto out = outputs.find(d); out != outputs.end()) out->second->mixer.clearEmergency();
        }
        for (int gid : muted) emit(EngineEvent::Kind::Info, {}, std::format("generator {} muted: output device lost", gid));
    }

    void markConnected(const std::vector<ChannelId>& ids, bool on) {
        // Called with chMutex held shared: `connected` is only read for display.
        for (ChannelId c : ids)
            if (auto it = channels.find(c); it != channels.end()) it->second->info.connected = on;
    }

    void loop() {
        auto last = Clock::now();
        double busy = 0.0;
        while (!stop.load()) {
            const auto start = Clock::now();
            const double now = timeSeconds();
            {
                std::shared_lock chLock(chMutex);
                const TapRefs refs = tapRefs();  // lock order: chMutex -> genMutex (released) -> devMutex
                {
                    std::lock_guard devLock(devMutex);
                    drainInputs(now);
                    drainTaps(now, refs);
                    checkSessions(now);
                }
                if (!lostOutputs.empty()) muteGeneratorsOf(std::exchange(lostOutputs, {}));
                std::vector<std::shared_ptr<MeasurementEngine>> list;
                {
                    std::lock_guard lock(engMutex);
                    list = engines;
                }
                // Source engines first, live averages last.
                for (auto& e : list)
                    if (e->kind() != EngineKind::LiveAverage) e->process(*this);
                for (auto& e : list)
                    if (e->kind() == EngineKind::LiveAverage) e->process(*this);
            }
            const auto end = Clock::now();
            busy += std::chrono::duration<double>(end - start).count();
            const double span = std::chrono::duration<double>(end - last).count();
            if (span >= 1.0) {
                load.store(busy / span);
                busy = 0.0;
                last = end;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
        }
    }

    // Generators -------------------------------------------------------------------------------
    std::unique_ptr<Voice> buildVoice(const GeneratorSettings& gs, int deviceChannels, std::string& err) {
        const double rate = fs.load();
        auto v = std::make_unique<Voice>();
        dsp::SignalSpec spec = gs.signal;
        spec.levelDbfs = 0.0;  // sources are built at 0 dBFS; the level is applied as voice gain
        std::vector<int> routeChannels;
        std::vector<float> trims;
        for (const auto& r : gs.routes) {
            if (!r.enabled) continue;
            if (r.channel < 0 || r.channel >= deviceChannels) {
                err = std::format("output channel {} does not exist on this device ({} channels)", r.channel + 1, deviceChannels);
                return nullptr;
            }
            routeChannels.push_back(r.channel);
            trims.push_back(static_cast<float>(dsp::dbToAmplitude(r.trimDb)));
        }
        if (routeChannels.empty()) {
            err = "no output channels are routed";
            return nullptr;
        }
        try {
            if (gs.mode == GeneratorMode::File) {
                if (gs.files.empty()) {
                    err = "no playback files selected";
                    return nullptr;
                }
                std::vector<std::vector<float>> tables;
                for (const auto& path : gs.files) {
                    auto data = audio::readAudioFile(path, &err);
                    if (!data) {
                        err = path + ": " + err;
                        return nullptr;
                    }
                    if (tables.size() < static_cast<std::size_t>(data->channels)) tables.resize(static_cast<std::size_t>(data->channels));
                    const std::size_t prevLen = tables.empty() ? 0 : tables[0].size();
                    for (auto& t : tables) t.resize(prevLen, 0.0f);
                    for (int c = 0; c < data->channels; ++c) {
                        auto ch = data->channel(c);
                        if (std::abs(data->sampleRate - rate) > 0.5) ch = dsp::resample(ch, data->sampleRate, rate);
                        auto& t = tables[static_cast<std::size_t>(c)];
                        t.insert(t.end(), ch.begin(), ch.end());
                    }
                    const std::size_t len = std::max_element(tables.begin(), tables.end(), [](auto& a, auto& b) { return a.size() < b.size(); })->size();
                    for (auto& t : tables) t.resize(len, 0.0f);
                    if (len > static_cast<std::size_t>(rate * 1800.0)) {
                        err = "playlist longer than 30 minutes";
                        return nullptr;
                    }
                }
                for (auto& t : tables)
                    v->sources.push_back(dsp::makeTableSource(std::make_shared<const std::vector<float>>(std::move(t)), gs.loopFiles));
            } else if (gs.mode == GeneratorMode::MultiMono) {
                for (std::size_t r = 0; r < routeChannels.size(); ++r) v->sources.push_back(dsp::makeSignalSource(spec, rate, r));
            } else {
                v->sources.push_back(dsp::makeSignalSource(spec, rate, 0));
            }
        } catch (const std::exception& e) {
            err = e.what();
            return nullptr;
        }
        for (std::size_t r = 0; r < routeChannels.size(); ++r)
            v->routes.push_back({routeChannels[r], static_cast<int>(r % v->sources.size()), trims[r]});
        v->scratch.assign(v->sources.size(), std::vector<float>(kMixBlock, 0.0f));
        v->gains.assign(kMixBlock, 0.0f);
        return v;
    }

    std::uint32_t msToSamples(double ms) const { return static_cast<std::uint32_t>(std::max(0.0, ms) * fs.load() / 1000.0); }

    // Requires genMutex and devMutex.
    bool installVoice(GeneratorState& g, float gain, double rampMs, std::string& err) {
        auto it = outputs.find(g.settings.outputDeviceId);
        if (it == outputs.end()) {
            err = "the output device is not open";
            return false;
        }
        OutputSession& s = *it->second;
        if (g.session != it->first || g.slot < 0) {
            if (g.slot >= 0) releaseSlot(g);
            std::array<bool, OutputMixer::kSlots> used{};
            for (const auto& [id, o] : generators)
                if (o.session == it->first && o.slot >= 0) used[static_cast<std::size_t>(o.slot)] = true;
            int slot = -1;
            for (int i = 0; i < OutputMixer::kSlots; ++i)
                if (!used[static_cast<std::size_t>(i)]) {
                    slot = i;
                    break;
                }
            if (slot < 0) {
                err = "too many generators on this output device";
                return false;
            }
            g.slot = slot;
            g.session = it->first;
        }
        auto voice = buildVoice(g.settings, s.channels, err);
        if (!voice) return false;
        if (!s.mixer.install(g.slot, std::move(voice), gain, msToSamples(rampMs))) {
            err = "output command queue full";
            return false;
        }
        return true;
    }

    void releaseSlot(GeneratorState& g) {
        if (auto it = outputs.find(g.session); it != outputs.end() && g.slot >= 0) it->second->mixer.remove(g.slot);
        g.slot = -1;
        g.session.clear();
    }
};

// ================================================================================================
AudioEngine::AudioEngine(std::unique_ptr<audio::AudioSystem> system) : d_(std::make_unique<Impl>()) {
    d_->system = system ? std::move(system) : audio::createDefaultAudioSystem();
    Impl* d = d_.get();
    d_->system->setDeviceEventHandler([d](const audio::DeviceEvent& e) {
        d->deviceChange.store(true);
        EngineEvent::Kind k = EngineEvent::Kind::Info;
        switch (e.kind) {
            case audio::DeviceEvent::Kind::Added: k = EngineEvent::Kind::DeviceAdded; break;
            case audio::DeviceEvent::Kind::Removed: k = EngineEvent::Kind::DeviceRemoved; break;
            case audio::DeviceEvent::Kind::StateChanged: k = EngineEvent::Kind::DeviceAdded; break;
            case audio::DeviceEvent::Kind::DefaultChanged: k = EngineEvent::Kind::DefaultDeviceChanged; break;
            case audio::DeviceEvent::Kind::FormatChanged: k = EngineEvent::Kind::DeviceFormatChanged; break;
        }
        d->emit(k, e.deviceId, {});
    });
    d_->thread = std::thread([d] { d->loop(); });
}

AudioEngine::~AudioEngine() {
    d_->system->setDeviceEventHandler({});
    d_->stop.store(true);
    if (d_->thread.joinable()) d_->thread.join();
    closeAll();
}

audio::AudioSystem& AudioEngine::audioSystem() { return *d_->system; }
std::vector<audio::DeviceInfo> AudioEngine::devices(bool detailed) { return d_->system->enumerate(detailed); }
double AudioEngine::sampleRate() const { return d_->fs.load(); }
double AudioEngine::timeSeconds() const { return d_->timeSeconds(); }

bool AudioEngine::setSampleRate(double rate, std::string* error) {
    if (rate <= 0.0) {
        if (error) *error = "invalid sample rate";
        return false;
    }
    std::vector<audio::StreamConfig> ins, outs;
    {
        std::lock_guard lock(d_->devMutex);
        for (auto& [id, s] : d_->inputs) ins.push_back(s->cfg);
        for (auto& [id, s] : d_->outputs) outs.push_back(s->cfg);
    }
    std::vector<std::pair<int, bool>> enabledGens;
    {
        std::lock_guard lock(d_->genMutex);
        for (auto& [id, g] : d_->generators) enabledGens.emplace_back(id, g.enabled);
    }
    closeAll();
    {
        std::unique_lock lock(d_->chMutex);
        d_->fs.store(rate);
        for (auto& [id, c] : d_->channels) {
            c->history = std::make_unique<ChannelHistory>(d_->historyCapacity());
            c->info.sampleRate = rate;
        }
    }
    std::string errs;
    for (auto cfg : ins) {
        cfg.sampleRate = rate;
        std::string e;
        if (!openInput(cfg, &e)) errs += cfg.deviceId + ": " + e + "\n";
    }
    for (auto cfg : outs) {
        cfg.sampleRate = rate;
        std::string e;
        if (!openOutput(cfg, &e)) errs += cfg.deviceId + ": " + e + "\n";
    }
    if (error) *error = errs;
    return errs.empty();
}

bool AudioEngine::openInput(audio::StreamConfig cfg, std::string* error) {
    closeInput(cfg.deviceId);
    const double rate = d_->fs.load();
    if (rate > 0.0) cfg.sampleRate = rate;
    auto s = std::make_unique<InputSession>();
    s->cfg = cfg;
    std::string err;
    s->stream = d_->system->createInput(cfg, s.get(), &err);
    if (!s->stream) {
        if (error) *error = err.empty() ? "cannot create input stream" : err;
        return false;
    }
    // Channel count and rate are known only after start; size the ring generously (~4M samples). Until the
    // session is registered below (channels > 0) the sink discards incoming blocks.
    s->ring = std::make_unique<audio::SpscRingBuffer<float>>(1u << 22);
    if (!s->stream->start(&err)) {
        if (error) *error = err;
        return false;
    }
    const auto st = s->stream->status();
    if (rate > 0.0 && std::abs(st.sampleRate - rate) > 0.5) {
        s->stream->stop();
        if (error) *error = std::format("device runs at {} Hz but the session runs at {} Hz", st.sampleRate, rate);
        return false;
    }
    s->rate = st.sampleRate;
    s->ring->skip(s->ring->readable());
    s->scratch.assign(static_cast<std::size_t>(std::max(1, st.channels)) * 4096, 0.0f);
    {
        std::unique_lock chLock(d_->chMutex);
        if (d_->fs.load() <= 0.0) d_->fs.store(st.sampleRate);
        for (int c = 0; c < st.channels; ++c) {
            const std::string key = cfg.deviceId + "#" + std::to_string(c);
            s->channelIds.push_back(d_->attachChannel(key, cfg.deviceId, st.deviceName, c, std::format("{} {}", st.deviceName, c + 1), false));
        }
        std::lock_guard devLock(d_->devMutex);
        s->needAnchor.store(true);
        s->channels = st.channels;  // from now on blocks are accepted
        d_->inputs[cfg.deviceId] = std::move(s);
    }
    return true;
}

void AudioEngine::closeInput(const std::string& deviceId) {
    std::unique_ptr<InputSession> s;
    {
        std::unique_lock chLock(d_->chMutex);
        std::lock_guard devLock(d_->devMutex);
        auto it = d_->inputs.find(deviceId);
        if (it == d_->inputs.end()) return;
        s = std::move(it->second);
        d_->inputs.erase(it);
        for (ChannelId c : s->channelIds)
            if (auto ch = d_->channels.find(c); ch != d_->channels.end()) ch->second->info.connected = false;
    }
    if (s->stream) s->stream->stop();
}

bool AudioEngine::openOutput(audio::StreamConfig cfg, std::string* error) {
    closeOutput(cfg.deviceId);
    const double rate = d_->fs.load();
    if (rate > 0.0) cfg.sampleRate = rate;
    auto s = std::make_unique<OutputSession>();
    s->cfg = cfg;
    std::string err;
    s->stream = d_->system->createOutput(cfg, s.get(), &err);
    if (!s->stream) {
        if (error) *error = err.empty() ? "cannot create output stream" : err;
        return false;
    }
    if (!s->stream->start(&err)) {
        if (error) *error = err;
        return false;
    }
    const auto st = s->stream->status();
    if (rate > 0.0 && std::abs(st.sampleRate - rate) > 0.5) {
        s->stream->stop();
        if (error) *error = std::format("device runs at {} Hz but the session runs at {} Hz", st.sampleRate, rate);
        return false;
    }
    s->channels = st.channels;
    s->rate = st.sampleRate;
    s->scratch.assign(8192, 0.0f);
    {
        std::unique_lock chLock(d_->chMutex);
        if (d_->fs.load() <= 0.0) d_->fs.store(st.sampleRate);
        std::lock_guard devLock(d_->devMutex);
        d_->outputs[cfg.deviceId] = std::move(s);
    }
    // Generators assigned to this device get their (silent or enabled) voice back.
    std::lock_guard genLock(d_->genMutex);
    std::lock_guard devLock(d_->devMutex);
    for (auto& [id, g] : d_->generators) {
        if (g.settings.outputDeviceId != cfg.deviceId) continue;
        g.slot = -1;
        g.session.clear();
        std::string e;
        g.enabled = false;  // re-opening a device never resumes output on its own
        if (!d_->installVoice(g, 0.0f, 0.0, e)) g.error = e;
    }
    return true;
}

void AudioEngine::closeOutput(const std::string& deviceId) {
    std::unique_ptr<OutputSession> s;
    {
        std::lock_guard genLock(d_->genMutex);
        std::lock_guard devLock(d_->devMutex);
        auto it = d_->outputs.find(deviceId);
        if (it == d_->outputs.end()) return;
        s = std::move(it->second);
        d_->outputs.erase(it);
        for (auto& [id, g] : d_->generators)
            if (g.session == deviceId) {
                g.slot = -1;
                g.session.clear();
                g.enabled = false;
            }
    }
    if (s->stream) s->stream->stop();
}

void AudioEngine::closeAll() {
    std::vector<std::string> ins, outs;
    {
        std::lock_guard lock(d_->devMutex);
        for (auto& [id, s] : d_->inputs) ins.push_back(id);
        for (auto& [id, s] : d_->outputs) outs.push_back(id);
    }
    for (auto& id : ins) closeInput(id);
    for (auto& id : outs) closeOutput(id);
}

std::vector<DeviceSessionStatus> AudioEngine::inputs() const {
    std::lock_guard lock(d_->devMutex);
    std::vector<DeviceSessionStatus> r;
    for (auto& [id, s] : d_->inputs) {
        DeviceSessionStatus st;
        st.stream = s->stream ? s->stream->status() : audio::StreamStatus{};
        st.config = s->cfg;
        st.overflows = s->overflows.load();
        st.lost = s->lost;
        st.channels = s->channelIds;
        r.push_back(std::move(st));
    }
    return r;
}

std::vector<DeviceSessionStatus> AudioEngine::outputs() const {
    std::lock_guard lock(d_->devMutex);
    std::vector<DeviceSessionStatus> r;
    for (auto& [id, s] : d_->outputs) {
        DeviceSessionStatus st;
        st.stream = s->stream ? s->stream->status() : audio::StreamStatus{};
        st.config = s->cfg;
        st.lost = s->lost;
        r.push_back(std::move(st));
    }
    return r;
}

bool AudioEngine::isOutputOpen(const std::string& deviceId) const {
    std::lock_guard lock(d_->devMutex);
    return d_->outputs.contains(deviceId);
}

// Channels ----------------------------------------------------------------------------------------
std::vector<ChannelInfo> AudioEngine::channels() const {
    std::shared_lock lock(d_->chMutex);
    std::vector<ChannelInfo> r;
    for (auto& [id, c] : d_->channels) r.push_back(c->info);
    return r;
}

std::optional<ChannelInfo> AudioEngine::channel(ChannelId id) const {
    std::shared_lock lock(d_->chMutex);
    auto it = d_->channels.find(id);
    if (it == d_->channels.end()) return std::nullopt;
    return it->second->info;
}

std::optional<ChannelId> AudioEngine::findChannel(const std::string& key) const {
    std::shared_lock lock(d_->chMutex);
    for (auto& [id, c] : d_->channels)
        if (c->info.key == key) return id;
    return std::nullopt;
}

void AudioEngine::setChannelName(ChannelId id, std::string name) {
    std::unique_lock lock(d_->chMutex);
    auto it = d_->channels.find(id);
    if (it == d_->channels.end()) return;
    it->second->info.name = name;
    d_->nameByKey[it->second->info.key] = std::move(name);
}

void AudioEngine::setCalibration(ChannelId id, const Calibration& cal) {
    std::unique_lock lock(d_->chMutex);
    auto it = d_->channels.find(id);
    if (it == d_->channels.end()) return;
    it->second->info.calibration = cal;
    d_->calibrationByKey[it->second->info.key] = cal;
}

void AudioEngine::setCalibrationForKey(const std::string& key, const Calibration& cal) {
    std::unique_lock lock(d_->chMutex);
    d_->calibrationByKey[key] = cal;
    for (auto& [id, c] : d_->channels)
        if (c->info.key == key) c->info.calibration = cal;
}

ChannelMeter AudioEngine::meter(ChannelId id) const {
    std::shared_lock lock(d_->chMutex);
    auto it = d_->channels.find(id);
    if (it == d_->channels.end()) return {};
    std::lock_guard m(it->second->meterMutex);
    ChannelMeter r = it->second->meter;
    r.connected = it->second->info.connected;
    return r;
}

void AudioEngine::resetClipIndicators() {
    std::shared_lock lock(d_->chMutex);
    for (auto& [id, c] : d_->channels) {
        std::lock_guard m(c->meterMutex);
        c->meter.clipCount = 0;
        c->meter.clipping = false;
        c->clips = 0;  // benign race with the analysis thread: indicator only
        c->lastClip = -1e9;
    }
}

bool AudioEngine::recentSamples(ChannelId id, std::size_t n, std::vector<float>& out) const {
    std::shared_lock lock(d_->chMutex);
    auto it = d_->channels.find(id);
    if (it == d_->channels.end()) return false;
    std::lock_guard h(it->second->histMutex);
    const auto& hist = *it->second->history;
    out.resize(n);
    return hist.read(hist.end() - static_cast<std::int64_t>(n), n, out.data());
}

bool AudioEngine::record(std::span<const ChannelId> ids, std::size_t n, std::vector<std::vector<float>>& out, double timeout,
                         const std::function<bool()>& cancelled) {
    if (ids.empty() || n == 0) return false;
    std::vector<std::int64_t> start(ids.size());
    {
        std::shared_lock lock(d_->chMutex);
        for (std::size_t i = 0; i < ids.size(); ++i) {
            auto it = d_->channels.find(ids[i]);
            if (it == d_->channels.end()) return false;
            if (it->second->history->capacity() < n) return false;
            std::lock_guard h(it->second->histMutex);
            const std::int64_t base = it->second->history->end();
            start[i] = i == 0 ? base : d_->mapIndex(ids[0], start[0], ids[i]);
        }
    }
    const auto deadline = Clock::now() + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(timeout));
    out.assign(ids.size(), std::vector<float>(n));
    std::vector<bool> done(ids.size(), false);
    while (true) {
        bool all = true;
        {
            std::shared_lock lock(d_->chMutex);
            for (std::size_t i = 0; i < ids.size(); ++i) {
                if (done[i]) continue;
                auto it = d_->channels.find(ids[i]);
                if (it == d_->channels.end()) return false;
                std::lock_guard h(it->second->histMutex);
                const auto& hist = *it->second->history;
                if (hist.end() >= start[i] + static_cast<std::int64_t>(n)) {
                    if (!hist.read(start[i], n, out[i].data())) return false;  // overwritten: too slow
                    done[i] = true;
                } else {
                    all = false;
                }
            }
        }
        if (all) return true;
        if (Clock::now() > deadline || (cancelled && cancelled())) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

// Engines -----------------------------------------------------------------------------------------
std::shared_ptr<SpectrumEngine> AudioEngine::addSpectrumEngine(std::string name, SpectrumConfig cfg) {
    std::lock_guard lock(d_->engMutex);
    auto e = std::make_shared<SpectrumEngine>(d_->nextEngine++, std::move(name), std::move(cfg));
    d_->engines.push_back(e);
    return e;
}

std::shared_ptr<TransferEngine> AudioEngine::addTransferEngine(std::string name, TransferConfig cfg) {
    std::lock_guard lock(d_->engMutex);
    auto e = std::make_shared<TransferEngine>(d_->nextEngine++, std::move(name), std::move(cfg));
    d_->engines.push_back(e);
    return e;
}

std::shared_ptr<SplEngine> AudioEngine::addSplEngine(std::string name, SplMeterConfig cfg) {
    std::lock_guard lock(d_->engMutex);
    auto e = std::make_shared<SplEngine>(d_->nextEngine++, std::move(name), std::move(cfg));
    d_->engines.push_back(e);
    return e;
}

std::shared_ptr<LiveAverageEngine> AudioEngine::addLiveAverageEngine(std::string name, LiveAverageConfig cfg) {
    std::lock_guard lock(d_->engMutex);
    auto e = std::make_shared<LiveAverageEngine>(d_->nextEngine++, std::move(name), std::move(cfg));
    d_->engines.push_back(e);
    return e;
}

void AudioEngine::removeEngine(int id) {
    std::lock_guard lock(d_->engMutex);
    std::erase_if(d_->engines, [id](const auto& e) { return e->id() == id; });
}

std::vector<std::shared_ptr<MeasurementEngine>> AudioEngine::engines() const {
    std::lock_guard lock(d_->engMutex);
    return d_->engines;
}

std::shared_ptr<MeasurementEngine> AudioEngine::engine(int id) const {
    std::lock_guard lock(d_->engMutex);
    for (const auto& e : d_->engines)
        if (e->id() == id) return e;
    return nullptr;
}

// Generators --------------------------------------------------------------------------------------
int AudioEngine::addGenerator(const GeneratorSettings& s) {
    GeneratorState g;
    g.settings = s;
    g.enabled = false;
    {
        std::lock_guard lock(d_->genMutex);
        g.id = d_->nextGenerator++;
    }
    if (s.internalReference) {
        std::unique_lock chLock(d_->chMutex);
        const std::string dev = "generator:" + std::to_string(g.id);
        g.refChannel = d_->attachChannel(dev + "#0", dev, s.name, 0, s.name + " (reference)", true);
        d_->channels[g.refChannel]->info.connected = false;  // until a stream feeds it
    }
    std::lock_guard genLock(d_->genMutex);
    std::lock_guard devLock(d_->devMutex);
    if (d_->outputs.contains(s.outputDeviceId)) {
        std::string e;
        if (!d_->installVoice(g, 0.0f, 0.0, e)) g.error = e;
    }
    const int id = g.id;
    d_->generators[id] = std::move(g);
    return id;
}

bool AudioEngine::updateGenerator(int id, const GeneratorSettings& s, std::string* error) {
    std::lock_guard genLock(d_->genMutex);
    auto it = d_->generators.find(id);
    if (it == d_->generators.end()) {
        if (error) *error = "unknown generator";
        return false;
    }
    GeneratorState& g = it->second;
    if (s.signal.levelDbfs > d_->safetyLimit) {
        if (error) *error = std::format("level {:.1f} dBFS exceeds the safety limit of {:.1f} dBFS", s.signal.levelDbfs, d_->safetyLimit);
        return false;
    }
    if (g.enabled && s.signal.levelDbfs > g.settings.signal.levelDbfs + kLargeLevelStepDb) {
        if (error) *error = "level increase of more than 10 dB while playing: use the level control and confirm";
        return false;
    }
    const bool deviceChanged = s.outputDeviceId != g.settings.outputDeviceId;
    g.settings = s;
    g.error.clear();
    std::lock_guard devLock(d_->devMutex);
    if (deviceChanged) {
        d_->releaseSlot(g);
        g.enabled = false;  // never start sound on a newly selected device implicitly
    }
    if (!d_->outputs.contains(s.outputDeviceId)) return true;  // applied when the device opens
    std::string e;
    const float gain = g.enabled ? static_cast<float>(dsp::dbToAmplitude(s.signal.levelDbfs)) : 0.0f;
    if (!d_->installVoice(g, gain, 30.0, e)) {
        g.error = e;
        g.enabled = false;
        if (error) *error = e;
        return false;
    }
    return true;
}

void AudioEngine::removeGenerator(int id) {
    std::lock_guard genLock(d_->genMutex);
    auto it = d_->generators.find(id);
    if (it == d_->generators.end()) return;
    {
        std::lock_guard devLock(d_->devMutex);
        d_->releaseSlot(it->second);
    }
    d_->generators.erase(it);
}

bool AudioEngine::enableGenerator(int id, std::string* error) {
    std::lock_guard genLock(d_->genMutex);
    auto it = d_->generators.find(id);
    if (it == d_->generators.end()) {
        if (error) *error = "unknown generator";
        return false;
    }
    GeneratorState& g = it->second;
    if (g.settings.signal.levelDbfs > d_->safetyLimit) {
        if (error) *error = std::format("level exceeds the safety limit of {:.1f} dBFS", d_->safetyLimit);
        return false;
    }
    std::lock_guard devLock(d_->devMutex);
    auto out = d_->outputs.find(g.settings.outputDeviceId);
    if (out == d_->outputs.end()) {
        if (error) *error = "select and open an output device first";
        return false;
    }
    std::string e;
    // Fresh voice: restarts one-shot sweeps/files and picks up the current settings.
    const float gain = static_cast<float>(dsp::dbToAmplitude(g.settings.signal.levelDbfs));
    out->second->mixer.clearEmergency();
    d_->emergency = false;
    if (!d_->installVoice(g, gain, g.settings.fadeInMs, e)) {
        g.error = e;
        if (error) *error = e;
        return false;
    }
    g.enabled = true;
    g.error.clear();
    return true;
}

void AudioEngine::disableGenerator(int id) {
    std::lock_guard genLock(d_->genMutex);
    auto it = d_->generators.find(id);
    if (it == d_->generators.end()) return;
    GeneratorState& g = it->second;
    g.enabled = false;
    std::lock_guard devLock(d_->devMutex);
    if (auto out = d_->outputs.find(g.session); out != d_->outputs.end() && g.slot >= 0)
        out->second->mixer.setTarget(g.slot, 0.0f, d_->msToSamples(g.settings.fadeOutMs));
}

bool AudioEngine::setGeneratorLevel(int id, double dbfs, bool confirm, std::string* error) {
    std::lock_guard genLock(d_->genMutex);
    auto it = d_->generators.find(id);
    if (it == d_->generators.end()) {
        if (error) *error = "unknown generator";
        return false;
    }
    GeneratorState& g = it->second;
    if (dbfs > d_->safetyLimit) {
        if (error) *error = std::format("{:.1f} dBFS exceeds the safety limit of {:.1f} dBFS", dbfs, d_->safetyLimit);
        return false;
    }
    if (g.enabled && dbfs > g.settings.signal.levelDbfs + kLargeLevelStepDb && !confirm) {
        if (error) *error = std::format("raising the level by {:.1f} dB needs confirmation", dbfs - g.settings.signal.levelDbfs);
        return false;
    }
    g.settings.signal.levelDbfs = dbfs;
    if (g.enabled) {
        std::lock_guard devLock(d_->devMutex);
        if (auto out = d_->outputs.find(g.session); out != d_->outputs.end() && g.slot >= 0)
            out->second->mixer.setTarget(g.slot, static_cast<float>(dsp::dbToAmplitude(dbfs)), d_->msToSamples(50.0));
    }
    return true;
}

std::vector<int> AudioEngine::generatorIds() const {
    std::lock_guard lock(d_->genMutex);
    std::vector<int> r;
    for (auto& [id, g] : d_->generators) r.push_back(id);
    return r;
}

std::optional<GeneratorSettings> AudioEngine::generatorSettings(int id) const {
    std::lock_guard lock(d_->genMutex);
    auto it = d_->generators.find(id);
    if (it == d_->generators.end()) return std::nullopt;
    return it->second.settings;
}

GeneratorStatus AudioEngine::generatorStatus(int id) const {
    GeneratorStatus st;
    st.id = id;
    std::lock_guard genLock(d_->genMutex);
    auto it = d_->generators.find(id);
    if (it == d_->generators.end()) return st;
    const GeneratorState& g = it->second;
    st.enabled = g.enabled;
    st.emergencyStopped = d_->emergency;
    st.levelDbfs = g.settings.signal.levelDbfs;
    st.estimatedPeakDbfs = g.settings.signal.levelDbfs + typicalCrestDb(g.settings.signal.type) +
                           (g.settings.mode == GeneratorMode::File ? 12.0 : 0.0);
    st.headroomWarning = st.estimatedPeakDbfs >= 0.0;
    st.referenceChannel = g.refChannel;
    st.error = g.error;
    for (const auto& r : g.settings.routes)
        if (r.enabled) st.channels.push_back(r.channel);
    std::lock_guard devLock(d_->devMutex);
    if (auto out = d_->outputs.find(g.settings.outputDeviceId); out != d_->outputs.end()) {
        const OutputSession& s = *out->second;
        st.deviceOpen = true;
        st.deviceName = s.stream ? s.stream->status().deviceName : g.settings.outputDeviceId;
        st.outputClipCount = s.mixer.clipCount();
        st.clipping = d_->timeSeconds() - s.lastClipTime < 2.0;
        st.outputPeakDbfs = dsp::peakToDbfs(s.lastPeak);
        st.finished = g.slot >= 0 && s.mixer.finished(g.slot);
    }
    return st;
}

void AudioEngine::emergencyStop() {
    {
        std::lock_guard genLock(d_->genMutex);
        std::lock_guard devLock(d_->devMutex);
        for (auto& [id, s] : d_->outputs) s->mixer.emergency();
        for (auto& [id, g] : d_->generators) g.enabled = false;
        d_->emergency = true;
    }
    d_->emit(EngineEvent::Kind::EmergencyStop, {}, "all outputs muted");
}

bool AudioEngine::emergencyStopped() const {
    std::lock_guard lock(d_->genMutex);
    return d_->emergency;
}

double AudioEngine::safetyLimitDbfs() const {
    std::lock_guard lock(d_->genMutex);
    return d_->safetyLimit;
}

void AudioEngine::setSafetyLimitDbfs(double dbfs) {
    std::lock_guard lock(d_->genMutex);
    d_->safetyLimit = std::clamp(dbfs, -60.0, 0.0);
}

void AudioEngine::setEventHandler(std::function<void(const EngineEvent&)> handler) {
    std::lock_guard lock(d_->evMutex);
    d_->handler = std::move(handler);
}

EngineStats AudioEngine::stats() const {
    EngineStats s;
    s.analysisLoad = d_->load.load();
    s.sampleRate = d_->fs.load();
    {
        std::lock_guard lock(d_->engMutex);
        s.engines = d_->engines.size();
    }
    std::lock_guard lock(d_->devMutex);
    s.inputs = d_->inputs.size();
    s.outputs = d_->outputs.size();
    return s;
}

}  // namespace aether::engine
