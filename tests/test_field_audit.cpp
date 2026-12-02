// SPDX-License-Identifier: GPL-3.0-or-later
// Regression tests for the defects found in the field audit (docs/FIELD_AUDIT.md, AUD-01 ... AUD-16).
#include "test_util.hpp"

#include "aether/audio/file_backend.hpp"
#include "aether/audio/ring_buffer.hpp"
#include "aether/data/json_io.hpp"
#include "aether/dsp/delay.hpp"
#include "aether/dsp/generator.hpp"
#include "aether/dsp/ir.hpp"
#include "aether/dsp/random.hpp"
#include "aether/dsp/spl.hpp"
#include "aether/dsp/transfer.hpp"
#include "aether/dsp/truepeak.hpp"
#include "aether/engine/audio_engine.hpp"

#include <catch_amalgamated.hpp>

#include <chrono>
#include <mutex>
#include <thread>

using namespace aether;
using Catch::Approx;

namespace {

constexpr double kFs = 48000.0;
void waitSeconds(double s) { std::this_thread::sleep_for(std::chrono::duration<double>(s)); }

std::vector<double> whiteNoise(std::size_t n, std::uint64_t seed, double rms) {
    dsp::Random r(seed);
    std::vector<double> x(n);
    for (auto& v : x) v = r.gaussian() * rms;
    return x;
}

// Virtual-cable rig: output ch0 = generator, input ch0 = reference (can be cut), input ch1 = 0.5 * ch0 delayed.
struct FaultRig {
    std::unique_ptr<engine::AudioEngine> eng;
    audio::FileBackend* fb = nullptr;
    engine::ChannelId ref = -1, meas = -1;
    int generator = 0;
    std::shared_ptr<std::atomic<bool>> cutRef = std::make_shared<std::atomic<bool>>(false);
    explicit FaultRig(std::size_t delay = 48) {
        auto owned = std::make_unique<audio::FileBackend>();
        fb = owned.get();
        auto line = std::make_shared<std::vector<float>>(delay + 1, 0.0f);
        auto pos = std::make_shared<std::size_t>(0);
        auto cut = cutRef;
        fb->createLoopback("fault", 2, kFs, [=](float* b, std::size_t frames, int) {
            for (std::size_t i = 0; i < frames; ++i) {
                const float x = b[i * 2];
                (*line)[*pos] = x;
                const float y = (*line)[(*pos + 1) % (delay + 1)];
                *pos = (*pos + 1) % (delay + 1);
                b[i * 2 + 1] = 0.5f * y;
                if (cut->load()) b[i * 2] = 0.0f;
            }
        });
        auto sys = std::make_unique<audio::AudioSystem>();
        sys->addBackend(std::move(owned));
        eng = std::make_unique<engine::AudioEngine>(std::move(sys));
        audio::StreamConfig c;
        c.deviceId = "loopback:fault";
        c.sampleRate = kFs;
        c.bufferFrames = 256;
        std::string err;
        REQUIRE(eng->openOutput(c, &err));
        REQUIRE(eng->openInput(c, &err));
        ref = *eng->findChannel("loopback:fault#0");
        meas = *eng->findChannel("loopback:fault#1");
        engine::GeneratorSettings gs;
        gs.outputDeviceId = "loopback:fault";
        gs.routes = {{0, 0.0, true}};
        gs.signal.type = dsp::SignalType::PinkNoise;
        gs.signal.levelDbfs = -20.0;
        gs.fadeInMs = 20.0;
        generator = eng->addGenerator(gs);
        REQUIRE(eng->enableGenerator(generator, &err));
    }
};

double medianIn(const std::vector<double>& f, const std::vector<float>& v, double lo, double hi) {
    std::vector<float> s;
    for (std::size_t i = 0; i < f.size(); ++i)
        if (f[i] >= lo && f[i] <= hi) s.push_back(v[i]);
    if (s.empty()) return -999.0;
    std::nth_element(s.begin(), s.begin() + static_cast<std::ptrdiff_t>(s.size() / 2), s.end());
    return s[s.size() / 2];
}

}  // namespace

// ------------------------------------------------------------------------------------------------ DSP / data
TEST_CASE("AUD-07 peak levels are inter-sample (true) peaks", "[audit][dsp]") {
    for (double f : {1000.0, 8000.0, 12000.0}) {
        double worst = 1e9, best = -1e9;
        for (int ph = 0; ph < 32; ++ph) {
            dsp::SplMeter m;
            dsp::SplConfig cfg;
            cfg.sampleRate = kFs;
            cfg.octaveBands = false;
            m.configure(cfg);
            std::vector<double> s(12000);
            const double phase = dsp::kTwoPi * f / kFs * (ph / 32.0);
            for (std::size_t i = 0; i < s.size(); ++i) s[i] = std::cos(dsp::kTwoPi * f * static_cast<double>(i) / kFs + phase);
            m.process(s.data(), s.size());
            worst = std::min(worst, m.levels().lzpkMax);
            best = std::max(best, m.levels().lzpkMax);
        }
        INFO("tone " << f << " Hz");
        CHECK(worst > 3.0103 - 0.25);  // sample peaks read 3.01 dB low at 12 kHz
        CHECK(best < 3.0103 + 0.05);   // and the interpolator must not over-read
    }
    // The detector itself on DC and a full-scale step: no overshoot beyond the step after the warm-up.
    dsp::TruePeakDetector d;
    double pk = 0.0;
    for (int i = 0; i < 100; ++i) pk = std::max(pk, d.process(0.5));
    CHECK(pk == Approx(0.5).margin(1e-9));
}

TEST_CASE("AUD-08 decay times are flagged against the ISO 3382 dynamic range", "[audit][dsp]") {
    auto analyse = [](double inrDb) {
        const auto n = static_cast<std::size_t>(kFs * 3);
        const auto c = whiteNoise(n, 10, 1.0);
        const auto bg = whiteNoise(n + 1000, 11, dsp::dbToAmplitude(-inrDb));
        std::vector<double> h(n + 1000, 0.0);
        for (std::size_t i = 0; i < n; ++i) h[1000 + i] = c[i] * std::exp(-3.0 * std::log(10.0) * static_cast<double>(i) / kFs);  // RT 1 s
        for (std::size_t i = 0; i < h.size(); ++i) h[i] += bg[i];
        dsp::IrAnalysisConfig cfg;
        cfg.bandFraction = 0;
        cfg.computeSti = false;
        return dsp::analyzeImpulseResponse(h, kFs, cfg, 0).broadbandZ;
    };
    const auto a = analyse(60.0);
    CHECK(a.t30RangeOk);
    CHECK(a.rtSource == "T30");
    CHECK(a.rtRangeOk);
    const auto b = analyse(41.0);  // INR ~40 dB: T20 meets the rule, T30 does not
    REQUIRE(b.t20.valid);
    CHECK(b.t20RangeOk);
    CHECK_FALSE(b.t30RangeOk);
    CHECK(b.rtSource == "T20");
    CHECK(b.rtRangeOk);
    CHECK(b.rt == Approx(1.0).margin(0.06));
    const auto c = analyse(31.0);  // INR ~30 dB: nothing meets the rule; still reported, flagged
    CHECK_FALSE(c.t20RangeOk);
    CHECK_FALSE(c.rtRangeOk);
}

TEST_CASE("AUD-11 a delay outside the search range is not valid", "[audit][dsp]") {
    dsp::SignalSpec s;
    s.type = dsp::SignalType::PinkNoise;
    s.levelDbfs = -20.0;
    auto src = dsp::makeSignalSource(s, kFs, 1);
    std::vector<float> x(static_cast<std::size_t>(kFs * 4));
    src->render(x.data(), x.size());
    auto delayed = [&](std::size_t d) {
        std::vector<float> y(x.size(), 0.0f);
        for (std::size_t i = 0; i + d < x.size(); ++i) y[i + d] = x[i];
        return y;
    };
    const auto in = dsp::findDelay(std::span<const float>(x), std::span<const float>(delayed(14400)), kFs);  // 300 ms
    CHECK(in.valid);
    CHECK(in.delaySeconds == Approx(0.3).margin(1e-4));
    const auto out = dsp::findDelay(std::span<const float>(x), std::span<const float>(delayed(57600)), kFs);  // 1.2 s > 1 s range
    CHECK_FALSE(out.valid);
}

TEST_CASE("AUD-06 per-frame fractional reference delay in the accumulator", "[audit][dsp]") {
    // y = x delayed by 10 samples; reading the reference only 9 samples back leaves 1 sample to the per-frame
    // rotation, which must give the same flat phase as reading it 10 samples back.
    const auto xd = whiteNoise(static_cast<std::size_t>(kFs * 4), 3, 0.1);
    std::vector<float> x(xd.begin(), xd.end()), y(x.size(), 0.0f);
    for (std::size_t i = 10; i < x.size(); ++i) y[i] = x[i - 10];
    const std::size_t n = 8192;
    for (double rot : {0.0, 1.0}) {
        dsp::TransferAccumulator acc;
        acc.configure(n, dsp::WindowType::Hann, dsp::AverageMode::Infinite, 1, 1.0, dsp::TfAveraging::Vector);
        for (std::size_t e = n + 20; e <= x.size(); e += n / 2) acc.addFrame(x.data() + e - n - 9, y.data() + e - n, rot);
        dsp::TransferSpectra s;
        acc.appendSpectra(1, n / 2 + 1, kFs, s);
        dsp::TransferCurves c;
        dsp::deriveTransfer(s, {0.0, 0.0, false}, c);
        double maxPh = 0.0;
        for (std::size_t i = 0; i < c.freq.size(); ++i)
            if (c.freq[i] > 100 && c.freq[i] < 10000) maxPh = std::max(maxPh, std::abs(c.phaseDeg[i]));
        if (rot == 0.0)
            CHECK(maxPh > 30.0);  // one sample of uncompensated delay: 75 degrees at 10 kHz
        else
            CHECK(maxPh < 1.0);
    }
}

TEST_CASE("AUD-15/16 partial settings updates keep the other settings", "[audit][data]") {
    engine::TransferConfig t;
    t.averagingType = dsp::TfAveraging::Polar;
    data::fromJson(nlohmann::json{{"smoothingFraction", 12}}, t);
    CHECK(t.averagingType == dsp::TfAveraging::Polar);
    CHECK(t.smoothingFraction == 12.0);
    data::fromJson(nlohmann::json{{"averagingType", "Complex"}}, t);
    CHECK(t.averagingType == dsp::TfAveraging::Vector);

    engine::GeneratorSettings g;
    g.mode = engine::GeneratorMode::MultiMono;
    g.routes = {{0, 0.0, true}, {1, -3.0, true}};
    data::fromJson(nlohmann::json{{"fadeInMs", 100.0}}, g);
    CHECK(g.routes.size() == 2);
    CHECK(g.mode == engine::GeneratorMode::MultiMono);
    CHECK(g.fadeInMs == 100.0);
    data::fromJson(nlohmann::json{{"signal", {{"type", "White noise"}}}}, g);
    CHECK(g.routes.size() == 2);
    data::fromJson(nlohmann::json{{"routes", nlohmann::json::array({{{"channel", 3}, {"trimDb", 0.0}, {"enabled", true}}})}}, g);
    REQUIRE(g.routes.size() == 1);
    CHECK(g.routes[0].channel == 3);

    audio::StreamConfig sc;
    sc.mode = audio::ShareMode::Exclusive;
    sc.preferredFormat = audio::SampleFormat::Int24;
    data::fromJson(nlohmann::json{{"bufferFrames", 480}}, sc);
    CHECK(sc.mode == audio::ShareMode::Exclusive);
    CHECK(sc.preferredFormat == audio::SampleFormat::Int24);
}

// ------------------------------------------------------------------------------------------------ engine (real time)
TEST_CASE("AUD-01 a generator is muted when its output device is lost and stays off after reconnection", "[engine][audit]") {
    FaultRig rig;
    waitSeconds(1.0);
    CHECK(rig.eng->meter(rig.ref).rmsDbfs > -30.0);
    rig.fb->setLoopbackPlugged("fault", false);
    waitSeconds(1.5);
    const auto st = rig.eng->generatorStatus(rig.generator);
    CHECK_FALSE(st.enabled);
    CHECK(st.error.rfind("muted:", 0) == 0);
    rig.fb->setLoopbackPlugged("fault", true);
    waitSeconds(3.5);  // the engine reconnects within ~2 s
    CHECK(rig.eng->outputs().front().lost == false);
    std::vector<float> recent;
    REQUIRE(rig.eng->recentSamples(rig.ref, 9600, recent));
    float peak = 0.0f;
    for (float v : recent) peak = std::max(peak, std::abs(v));
    CHECK(peak == 0.0f);  // nothing comes back on its own
    std::string err;
    REQUIRE(rig.eng->enableGenerator(rig.generator, &err));  // explicit re-enable works
    waitSeconds(0.8);
    CHECK(rig.eng->meter(rig.ref).rmsDbfs > -30.0);
}

TEST_CASE("AUD-03 reference loss is flagged and does not corrupt the average", "[engine][audit]") {
    for (auto mode : {dsp::AverageMode::Fifo, dsp::AverageMode::Exponential, dsp::AverageMode::Infinite}) {
        FaultRig rig;
        engine::TransferConfig tc;
        tc.reference = rig.ref;
        tc.measurement = rig.meas;
        tc.multiTimeWindow = false;
        tc.fftSize = 16384;
        tc.averaging = mode;
        tc.delayMs = 1.0;
        auto tf = rig.eng->addTransferEngine("TF", tc);
        waitSeconds(3.0);
        auto before = tf->result();
        REQUIRE(before);
        CHECK_FALSE(before->referenceLost);
        rig.cutRef->store(true);
        waitSeconds(2.5);
        auto after = tf->result();
        REQUIRE(after);
        INFO("averaging " << dsp::averageModeName(mode));
        CHECK(after->referenceLost);
        CHECK_FALSE(after->stale);
        CHECK(medianIn(after->freq, after->magnitudeDb, 200, 5000) == Approx(-6.02).margin(0.05));
        CHECK(medianIn(after->freq, after->coherence, 200, 5000) > 0.99);
        rig.cutRef->store(false);
        waitSeconds(1.5);
        CHECK_FALSE(tf->result()->referenceLost);
    }
}

TEST_CASE("AUD-04/05 input loss: stale readings and an explicit gap in the SPL log", "[engine][audit]") {
    FaultRig rig;
    engine::SplMeterConfig sc;
    sc.channel = rig.meas;
    sc.logIntervalSeconds = 1.0;
    auto spl = rig.eng->addSplEngine("SPL", sc);
    auto recs = std::make_shared<std::vector<engine::SplIntervalRecord>>();
    auto mx = std::make_shared<std::mutex>();
    spl->setIntervalHandler([recs, mx](const engine::SplIntervalRecord& r) {
        std::lock_guard l(*mx);
        recs->push_back(r);
    });
    engine::TransferConfig tc;
    tc.reference = rig.ref;
    tc.measurement = rig.meas;
    auto tf = rig.eng->addTransferEngine("TF", tc);
    waitSeconds(3.3);
    CHECK_FALSE(spl->readings()->stale);
    rig.fb->setLoopbackPlugged("fault", false);
    waitSeconds(2.5);
    CHECK(spl->readings()->stale);
    CHECK_FALSE(spl->readings()->inputConnected);
    CHECK(tf->result()->stale);
    rig.fb->setLoopbackPlugged("fault", true);
    waitSeconds(4.0);
    CHECK_FALSE(spl->readings()->stale);
    std::lock_guard l(*mx);
    int starts = 0, ends = 0;
    double gap = 0.0, prev = -1.0;
    for (const auto& r : *recs) {
        using K = engine::SplIntervalRecord::Kind;
        if (r.kind == K::GapStart) {
            ++starts;
            prev = -1.0;
        } else if (r.kind == K::GapEnd) {
            ++ends;
            gap = r.gapSeconds;
        } else {
            CHECK(r.interval.seconds <= 1.0 + 1e-6);
            if (prev >= 0.0) CHECK(r.endTimeSeconds - prev < 1.3);  // no interval silently spans the outage
            prev = r.endTimeSeconds;
        }
    }
    CHECK(starts == 1);
    CHECK(ends == 1);
    CHECK(gap == Approx(2.5).margin(0.7));
}

TEST_CASE("AUD-06 drift between two device clocks is measured and compensated", "[engine][audit]") {
    const double ppm = 50.0;
    auto owned = std::make_unique<audio::FileBackend>();
    auto* fb = owned.get();
    auto bridge = std::make_shared<audio::SpscRingBuffer<float>>(1u << 18);
    {
        std::vector<float> z(2400, 0.0f);
        bridge->write(z.data(), z.size());
    }
    fb->createLoopback("A", 2, kFs, [bridge](float* b, std::size_t frames, int) {
        std::vector<float> tmp(frames);
        for (std::size_t i = 0; i < frames; ++i) tmp[i] = b[i * 2];
        bridge->write(tmp.data(), frames);
    });
    // Device B samples the same continuous signal with its own clock: windowed-sinc fractional resampling.
    struct State {
        std::vector<float> hist;
        std::int64_t base = 0;
        double pos = 32.0, step = 1.0;
    };
    auto st = std::make_shared<State>();
    st->step = 1.0 / (1.0 + ppm * 1e-6);
    fb->createLoopback("B", 2, kFs, [bridge, st](float* b, std::size_t frames, int) {
        for (std::size_t i = 0; i < frames; ++i) {
            const auto ip = static_cast<std::int64_t>(std::floor(st->pos));
            const std::int64_t need = ip + 33 - st->base;
            while (static_cast<std::int64_t>(st->hist.size()) < need) {
                float v = 0.0f;
                if (bridge->read(&v, 1) == 0) break;
                st->hist.push_back(v);
            }
            double y = 0.0;
            if (static_cast<std::int64_t>(st->hist.size()) >= need) {
                const double frac = st->pos - static_cast<double>(ip);
                for (int j = 0; j < 64; ++j) {
                    const double xx = static_cast<double>(j - 31) - frac;
                    const double r = xx / 32.0;
                    const double w = std::abs(r) >= 1.0 ? 0.0 : 0.5 * (1.0 + std::cos(dsp::kPi * r));
                    const double s = xx == 0.0 ? 1.0 : std::sin(dsp::kPi * 0.95 * xx) / (dsp::kPi * 0.95 * xx);
                    y += 0.95 * s * w * st->hist[static_cast<std::size_t>(ip - 31 + j - st->base)];
                }
                st->pos += st->step;
            }
            b[i * 2] = static_cast<float>(0.5 * y);
            b[i * 2 + 1] = 0.0f;
            const std::int64_t keep = static_cast<std::int64_t>(std::floor(st->pos)) - 40 - st->base;
            if (keep > 4096) {
                st->hist.erase(st->hist.begin(), st->hist.begin() + keep);
                st->base += keep;
            }
        }
    });
    fb->setLoopbackClockPpm("B", ppm);
    auto sys = std::make_unique<audio::AudioSystem>();
    sys->addBackend(std::move(owned));
    engine::AudioEngine eng(std::move(sys));
    std::string err;
    for (const char* dev : {"loopback:A", "loopback:B"}) {
        audio::StreamConfig c;
        c.deviceId = dev;
        c.sampleRate = kFs;
        c.bufferFrames = 256;
        REQUIRE(eng.openOutput(c, &err));
        REQUIRE(eng.openInput(c, &err));
    }
    engine::GeneratorSettings gs;
    gs.outputDeviceId = "loopback:A";
    gs.routes = {{0, 0.0, true}};
    gs.signal.type = dsp::SignalType::PinkNoise;
    gs.signal.levelDbfs = -20.0;
    const int g = eng.addGenerator(gs);
    REQUIRE(eng.enableGenerator(g, &err));
    engine::TransferConfig tc;
    tc.reference = *eng.findChannel("loopback:A#0");
    tc.measurement = *eng.findChannel("loopback:B#0");
    auto tf = eng.addTransferEngine("x", tc);
    waitSeconds(2.0);
    tf->findDelay();
    waitSeconds(14.0);
    auto r = tf->result();
    REQUIRE(r);
    CHECK(r->crossClock);
    CHECK(r->driftCompensated);
    CHECK(r->driftPpm == Approx(ppm).margin(2.0));
    // Without compensation 5-10 kHz reads several dB low with coherence < 0.6 within seconds at this drift.
    CHECK(medianIn(r->freq, r->magnitudeDb, 5000, 10000) == Approx(-6.02).margin(0.3));
    CHECK(medianIn(r->freq, r->coherence, 5000, 10000) > 0.97);
}
