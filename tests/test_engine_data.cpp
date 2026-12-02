// SPDX-License-Identifier: GPL-3.0-or-later
#include "test_util.hpp"

#include "aether/audio/audio_file.hpp"
#include "aether/audio/file_backend.hpp"
#include "aether/audio/ring_buffer.hpp"
#include "aether/data/json_io.hpp"
#include "aether/data/library.hpp"
#include "aether/data/model.hpp"
#include "aether/data/sha256.hpp"
#include "aether/engine/audio_engine.hpp"
#include "aether/engine/ir_measurement.hpp"

#include <catch_amalgamated.hpp>
#include <sqlite3.h>

#include <chrono>
#include <filesystem>
#include <thread>

using namespace aether;
using Catch::Approx;
namespace fs = std::filesystem;

namespace {

fs::path tempDir(const std::string& name) {
    auto p = fs::temp_directory_path() / ("aether-test-" + name + "-" + data::newId());
    fs::create_directories(p);
    return p;
}

// Engine wired to a virtual cable: output ch0 carries the generator, the cable writes ch1 = 0.5 * ch0 delayed by
// `delay` samples, so the input sees (reference, system output).
struct LoopbackRig {
    std::unique_ptr<engine::AudioEngine> eng;
    engine::ChannelId ref = -1, meas = -1;
    int generator = 0;
    explicit LoopbackRig(std::size_t delay = 37, double gain = 0.5) {
        auto fb = std::make_unique<audio::FileBackend>();
        auto line = std::make_shared<std::vector<float>>(delay + 1, 0.0f);
        auto pos = std::make_shared<std::size_t>(0);
        fb->createLoopback("dut", 2, 48000.0, [line, pos, delay, gain](float* buf, std::size_t frames, int ch) {
            for (std::size_t i = 0; i < frames; ++i) {
                const float x = buf[i * static_cast<std::size_t>(ch)];
                auto& l = *line;
                l[*pos] = x;
                const float y = l[(*pos + 1) % (delay + 1)];  // value written `delay` samples ago
                *pos = (*pos + 1) % (delay + 1);
                buf[i * static_cast<std::size_t>(ch) + 1] = static_cast<float>(gain) * y;
            }
        });
        auto sys = std::make_unique<audio::AudioSystem>();
        sys->addBackend(std::move(fb));
        eng = std::make_unique<engine::AudioEngine>(std::move(sys));
        std::string err;
        audio::StreamConfig out;
        out.deviceId = "loopback:dut";
        out.sampleRate = 48000.0;
        out.bufferFrames = 256;
        REQUIRE(eng->openOutput(out, &err));
        audio::StreamConfig in = out;
        REQUIRE(eng->openInput(in, &err));
        ref = *eng->findChannel("loopback:dut#0");
        meas = *eng->findChannel("loopback:dut#1");
        engine::GeneratorSettings gs;
        gs.outputDeviceId = "loopback:dut";
        gs.routes = {{0, 0.0, true}};
        gs.signal.type = dsp::SignalType::PinkNoise;
        gs.signal.levelDbfs = -20.0;
        gs.fadeInMs = 50.0;
        generator = eng->addGenerator(gs);
    }
};

void waitSeconds(double s) { std::this_thread::sleep_for(std::chrono::duration<double>(s)); }

}  // namespace

TEST_CASE("Generator starts disabled and enforces safety rules", "[engine][generator]") {
    LoopbackRig rig;
    auto st = rig.eng->generatorStatus(rig.generator);
    CHECK_FALSE(st.enabled);
    std::string err;
    CHECK_FALSE(rig.eng->setGeneratorLevel(rig.generator, 0.0, true, &err));  // above the -6 dBFS safety limit
    REQUIRE(rig.eng->enableGenerator(rig.generator, &err));
    CHECK_FALSE(rig.eng->setGeneratorLevel(rig.generator, -8.0, false, &err));  // +12 dB step without confirmation
    CHECK(rig.eng->setGeneratorLevel(rig.generator, -8.0, true, &err));
    waitSeconds(0.6);
    CHECK(rig.eng->meter(rig.ref).rmsDbfs > -20.0);
    rig.eng->emergencyStop();
    CHECK_FALSE(rig.eng->generatorStatus(rig.generator).enabled);
    CHECK(rig.eng->emergencyStopped());
    waitSeconds(0.3);
    // The output itself is silent (the RMS meter only decays with its 300 ms time constant).
    std::vector<float> recent;
    REQUIRE(rig.eng->recentSamples(rig.ref, 4800, recent));
    float peak = 0.0f;
    for (float v : recent) peak = std::max(peak, std::abs(v));
    CHECK(peak == 0.0f);
    // Re-enabling requires an explicit call and fades in again.
    REQUIRE(rig.eng->enableGenerator(rig.generator, &err));
    CHECK_FALSE(rig.eng->emergencyStopped());
}

TEST_CASE("End-to-end transfer function through a virtual cable", "[engine][transfer]") {
    LoopbackRig rig(37, 0.5);
    std::string err;
    REQUIRE(rig.eng->enableGenerator(rig.generator, &err));
    engine::TransferConfig tc;
    tc.reference = rig.ref;
    tc.measurement = rig.meas;
    tc.multiTimeWindow = false;
    tc.fftSize = 8192;
    tc.averaging = dsp::AverageMode::Fifo;
    tc.averageFrames = 16;
    tc.applyFoundDelay = true;
    auto tf = rig.eng->addTransferEngine("TF", tc);
    waitSeconds(3.0);
    tf->findDelay();
    for (int i = 0; i < 50 && (!tf->delayStatus().last || tf->delayStatus().searching); ++i) waitSeconds(0.1);
    const auto ds = tf->delayStatus();
    REQUIRE(ds.last.has_value());
    CHECK(ds.last->delaySamples == Approx(37.0).margin(0.2));
    CHECK(ds.last->confidence > 0.8);
    waitSeconds(3.0);  // averages rebuild after the delay change
    auto r = tf->result();
    REQUIRE(r);
    CHECK(r->delayMs == Approx(37.0 / 48.0).margin(0.01));
    std::size_t checked = 0;
    for (std::size_t i = 0; i < r->freq.size(); ++i) {
        if (r->freq[i] < 100.0 || r->freq[i] > 10000.0) continue;
        ++checked;
        CHECK(r->magnitudeDb[i] == Approx(-6.02).margin(0.1));
        CHECK(r->phaseDeg[i] == Approx(0.0).margin(2.0));
        CHECK(r->coherence[i] > 0.99);
    }
    CHECK(checked > 100);
    // Live IR peak at t = 0 after compensation
    const auto pk = std::distance(r->ir.begin(), std::max_element(r->ir.begin(), r->ir.end()));
    CHECK(r->irTimeMs[static_cast<std::size_t>(pk)] == Approx(0.0).margin(0.05));
}

TEST_CASE("Generator internal reference and MTW engine", "[engine][transfer]") {
    LoopbackRig rig(100, 0.25);
    std::string err;
    REQUIRE(rig.eng->enableGenerator(rig.generator, &err));
    const auto gref = rig.eng->generatorStatus(rig.generator).referenceChannel;
    REQUIRE(gref != engine::kNoChannel);
    engine::TransferConfig tc;
    tc.reference = gref;  // loopback routing: the generator's own signal as reference
    tc.measurement = rig.meas;
    tc.multiTimeWindow = true;
    auto tf = rig.eng->addTransferEngine("TF internal ref", tc);
    waitSeconds(2.5);
    tf->findDelay();
    for (int i = 0; i < 50 && (!tf->delayStatus().last || tf->delayStatus().searching); ++i) waitSeconds(0.1);
    REQUIRE(tf->delayStatus().last.has_value());
    CHECK(tf->delayStatus().last->confidence > 0.8);
    waitSeconds(4.0);
    auto r = tf->result();
    REQUIRE(r);
    double sum = 0.0;
    int n = 0;
    for (std::size_t i = 0; i < r->freq.size(); ++i)
        if (r->freq[i] > 200.0 && r->freq[i] < 8000.0) {
            sum += r->magnitudeDb[i];
            ++n;
        }
    REQUIRE(n > 50);
    CHECK(sum / n == Approx(-12.04).margin(0.3));
}

TEST_CASE("Spectrum and SPL engines read a calibrated input", "[engine][spectrum][spl]") {
    LoopbackRig rig;
    std::string err;
    REQUIRE(rig.eng->enableGenerator(rig.generator, &err));
    engine::Calibration cal;
    cal.valid = true;
    cal.offsetDb = 120.0;  // -20 dBFS pink noise -> 100 dB SPL
    rig.eng->setCalibration(rig.ref, cal);
    engine::SpectrumConfig sc;
    sc.channel = rig.ref;
    sc.bandFraction = 3;
    auto rta = rig.eng->addSpectrumEngine("RTA", sc);
    engine::SplMeterConfig mc;
    mc.channel = rig.ref;
    mc.leqWindowSeconds = 2;
    auto spl = rig.eng->addSplEngine("SPL", mc);
    waitSeconds(3.0);
    auto r = rta->result();
    REQUIRE(r);
    CHECK(r->calibrated);
    CHECK(r->levelZ == Approx(100.0).margin(0.7));
    CHECK(r->bandDb.size() > 25);
    CHECK(rta->spectrographRowCount() >= 12);  // one row per FFT frame: 16K FFT, 50% overlap -> ~5.9 rows/s
    auto s = spl->readings();
    REQUIRE(s);
    CHECK(s->calibrated);
    CHECK(s->levels.lzeq == Approx(100.0).margin(0.7));
}

TEST_CASE("IR measurement (dual channel) through the virtual cable", "[engine][ir]") {
    LoopbackRig rig(240, 0.5);
    std::string err;
    REQUIRE(rig.eng->enableGenerator(rig.generator, &err));
    waitSeconds(0.5);
    engine::IrMeasurementConfig c;
    c.method = engine::IrMethod::DualChannel;
    c.reference = rig.ref;
    c.measurement = rig.meas;
    c.irLength = 16384;
    c.averages = 4;
    engine::IrMeasurement m(*rig.eng, c);
    m.start();
    for (int i = 0; i < 200 && m.running(); ++i) waitSeconds(0.05);
    auto res = m.result();
    REQUIRE(res);
    REQUIRE(res->ok);
    const auto pk = std::distance(res->ir.begin(), std::max_element(res->ir.begin(), res->ir.end()));
    CHECK(static_cast<std::size_t>(pk) == res->zeroIndex + 240);
    CHECK(res->ir[static_cast<std::size_t>(pk)] == Approx(0.5).margin(0.03));
}

TEST_CASE("SHA-256 test vectors", "[data]") {
    CHECK(data::Sha256::hex("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(data::Sha256::hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(data::Sha256::hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
          "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
}

TEST_CASE("SPL log hash chain detects tampering", "[data]") {
    const auto dir = tempDir("spl");
    {
        data::DataLibrary lib(dir / "library.db");
        REQUIRE(lib.ok());
        data::SplLogInfo info;
        info.name = "test";
        info.startedUtc = data::nowUtc();
        info.channel = "in#0";
        info.calibrated = true;
        const auto id = lib.createSplLog(info);
        REQUIRE(id > 0);
        for (int i = 0; i < 5; ++i) {
            engine::SplIntervalRecord r;
            r.interval.seconds = 1.0;
            r.interval.laeq = 90.0 + i;
            r.interval.octaveLeq = {80.0, 81.0};
            REQUIRE(lib.appendSplRecord(id, r, data::nowUtc()));
        }
        lib.appendSplEvent(id, "note", "band soundcheck", 0.0, data::nowUtc());
        auto rep = lib.verifySplLog(id);
        CHECK(rep.ok);
        CHECK(rep.entries == 6);
        CHECK(lib.exportSplLogCsv(id, dir / "log.csv"));
        CHECK(lib.exportSplLogJson(id, dir / "log.json"));
    }
    sqlite3* db = nullptr;
    REQUIRE(sqlite3_open((dir / "library.db").string().c_str(), &db) == SQLITE_OK);
    sqlite3_exec(db, "UPDATE spl_entries SET laeq = 85.0 WHERE seq = 2;", nullptr, nullptr, nullptr);
    sqlite3_close(db);
    data::DataLibrary lib(dir / "library.db");
    auto rep = lib.verifySplLog(lib.splLogs().front().id);
    CHECK_FALSE(rep.ok);
    CHECK(rep.firstBadSeq == 2);
}

TEST_CASE("Session save/load round trip with traces and targets", "[data]") {
    const auto dir = tempDir("session");
    data::SessionDocument s;
    s.name = "Venue A";
    s.sampleRate = 48000.0;
    engine::TransferConfig tc;
    tc.delayMs = 12.5;
    s.engines.push_back({engine::EngineKind::Transfer, "Main L", "#FF0000", true, true, data::toJson(tc), {}, {}});
    data::Trace t;
    t.id = data::newId();
    t.name = "Mic 1";
    t.kind = data::TraceKind::Transfer;
    t.freq = {100.0, 1000.0, 10000.0};
    t.magnitudeDb = {0.0f, -1.0f, -3.0f};
    t.phaseDeg = {0.0f, -10.0f, -45.0f};
    t.coherence = {1.0f, 0.9f, 0.8f};
    s.traces.push_back(t);
    data::Trace ir;
    ir.id = data::newId();
    ir.kind = data::TraceKind::Impulse;
    ir.sampleRate = 48000.0;
    ir.ir = {0.0f, 1.0f, 0.5f, 0.25f};
    s.traces.push_back(ir);
    s.generatorPresets = data::defaultGeneratorPresets();
    engine::Calibration cal;
    cal.valid = true;
    cal.offsetDb = 123.4;
    s.calibrations["in#0"] = cal;
    REQUIRE(data::saveSession(s, dir / "venue.aether"));
    auto l = data::loadSession(dir / "venue.aether");
    REQUIRE(l);
    CHECK(l->name == "Venue A");
    REQUIRE(l->engines.size() == 1);
    engine::TransferConfig back;
    data::fromJson(l->engines[0].config, back);
    CHECK(back.delayMs == 12.5);
    REQUIRE(l->traces.size() == 2);
    CHECK(l->traces[0].magnitudeDb[2] == -3.0f);
    CHECK(l->traces[1].ir.size() == 4);
    CHECK(l->traces[1].ir[2] == 0.5f);
    CHECK(l->calibrations["in#0"].offsetDb == 123.4);
    CHECK(l->generatorPresets.size() >= 10);
    // Text export / import
    REQUIRE(data::exportTraceText(t, dir / "mic1.csv"));
    auto imp = data::importTraceText(dir / "mic1.csv");
    REQUIRE(imp);
    CHECK(imp->kind == data::TraceKind::Transfer);
    CHECK(imp->magnitudeDb[1] == Approx(-1.0));
    // Trace averaging
    data::Trace t2 = t;
    for (auto& m : t2.magnitudeDb) m -= 6.0f;
    auto avg = data::averageTraces({&t, &t2}, dsp::TraceAverageType::Polar, "avg");
    REQUIRE(avg);
    CHECK(avg->magnitudeDb[0] == Approx(-3.0).margin(1e-4));
}

TEST_CASE("Target curves", "[data]") {
    auto targets = data::builtinTargets();
    REQUIRE(targets.size() >= 4);
    const auto& tilt = targets[2];
    CHECK(tilt.at(1000.0) == Approx(0.0).margin(1e-9));
    CHECK(tilt.at(2000.0) == Approx(-3.0).margin(0.01));
    std::vector<double> f = {100.0, 1000.0, 5000.0};
    std::vector<float> db = {10.0f + static_cast<float>(tilt.at(100.0)), 10.0f, 10.0f + static_cast<float>(tilt.at(5000.0))};
    CHECK(data::fitTargetOffset(tilt, f, db) == Approx(10.0).margin(1e-5));
    auto aligned = tilt;
    aligned.offsetDb = 10.0;
    CHECK(data::toleranceCompliance(aligned, f, db) == Approx(1.0));
}

TEST_CASE("WAV round trip in all formats", "[audio]") {
    const auto dir = tempDir("wav");
    audio::AudioData d;
    d.sampleRate = 96000.0;
    d.channels = 3;
    auto x = test::whiteNoise(3000, 1, 0.1);  // 10 sigma below full scale: no clipping in integer formats
    d.samples.assign(x.begin(), x.end());
    for (auto [fmt, tol] : {std::pair{audio::SampleFormat::Float32, 1e-9}, std::pair{audio::SampleFormat::Int24, 2e-7},
                            std::pair{audio::SampleFormat::Int16, 4e-5}, std::pair{audio::SampleFormat::Int32, 1e-9}}) {
        const auto p = dir / "t.wav";
        REQUIRE(audio::writeWavFile(p, d, fmt));
        auto r = audio::readAudioFile(p);
        REQUIRE(r);
        CHECK(r->channels == 3);
        CHECK(r->sampleRate == 96000.0);
        REQUIRE(r->samples.size() == d.samples.size());
        double err = 0.0;
        for (std::size_t i = 0; i < d.samples.size(); ++i) err = std::max(err, static_cast<double>(std::abs(r->samples[i] - d.samples[i])));
        INFO(audio::sampleFormatName(fmt));
        CHECK(err < tol);
    }
}

TEST_CASE("SPSC ring buffer under concurrency", "[audio]") {
    audio::SpscRingBuffer<std::uint32_t> ring(1000);
    constexpr std::uint32_t kCount = 2'000'000;
    std::thread producer([&] {
        std::uint32_t next = 0;
        std::uint32_t buf[64];
        while (next < kCount) {
            const std::uint32_t n = std::min<std::uint32_t>(64, kCount - next);
            for (std::uint32_t i = 0; i < n; ++i) buf[i] = next + i;
            next += static_cast<std::uint32_t>(ring.write(buf, n));
        }
    });
    std::uint32_t expect = 0;
    bool inOrder = true;
    std::uint32_t buf[100];
    while (expect < kCount) {
        const auto n = ring.read(buf, 100);
        for (std::size_t i = 0; i < n; ++i) inOrder &= buf[i] == expect++;
    }
    producer.join();
    CHECK(inOrder);
}
