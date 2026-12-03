// SPDX-License-Identifier: GPL-3.0-or-later
#include "controllers.hpp"

#include "aether/audio/file_backend.hpp"
#include "aether/dsp/assist.hpp"
#include "aether/dsp/biquad.hpp"
#include "aether/dsp/random.hpp"

#include <QCommandLineParser>
#include <QGuiApplication>
#include <QIcon>
#include <QPalette>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QScreen>
#include <QSurfaceFormat>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <cstdio>

using namespace aether;

namespace {

void applyDarkPalette(QGuiApplication& app) {
    QPalette p;
    const QColor window(30, 33, 38), base(22, 25, 29), text(225, 228, 232), button(42, 46, 52), accent(79, 195, 247);
    p.setColor(QPalette::Window, window);
    p.setColor(QPalette::WindowText, text);
    p.setColor(QPalette::Base, base);
    p.setColor(QPalette::AlternateBase, window);
    p.setColor(QPalette::Text, text);
    p.setColor(QPalette::Button, button);
    p.setColor(QPalette::ButtonText, text);
    p.setColor(QPalette::Highlight, accent);
    p.setColor(QPalette::HighlightedText, QColor(10, 10, 10));
    p.setColor(QPalette::ToolTipBase, button);
    p.setColor(QPalette::ToolTipText, text);
    p.setColor(QPalette::PlaceholderText, QColor(130, 136, 145));
    p.setColor(QPalette::Mid, QColor(60, 64, 72));
    p.setColor(QPalette::Dark, QColor(16, 18, 21));
    p.setColor(QPalette::Light, QColor(70, 75, 84));
    p.setColor(QPalette::Disabled, QPalette::Text, QColor(110, 115, 122));
    p.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(110, 115, 122));
    p.setColor(QPalette::Disabled, QPalette::WindowText, QColor(110, 115, 122));
    app.setPalette(p);
}

// A clearly labelled virtual device for exercising the UI and engines without hardware or sound:
// whatever is played to "AETHER test cable" output channel 1 comes back on input channel 1 directly and on
// input channel 2 through a known test network (band-pass, 1.5 ms delay, one -10 dB reflection).
struct TestCable {
    audio::FileBackend* backend = nullptr;
    std::shared_ptr<std::atomic<bool>> referenceCut = std::make_shared<std::atomic<bool>>(false);
};

TestCable addTestCable(app::AppController& c) {
    TestCable tc;
    auto* fb = dynamic_cast<audio::FileBackend*>(c.engine().audioSystem().backend("File"));
    if (!fb) return tc;
    tc.backend = fb;
    struct State {
        dsp::BiquadCascade hp = dsp::butterworthHighpass(2, 60.0, 48000.0);
        dsp::BiquadCascade lp = dsp::butterworthLowpass(2, 14000.0, 48000.0);
        std::vector<float> line = std::vector<float>(1024, 0.0f);
        std::size_t pos = 0;
    };
    auto st = std::make_shared<State>();
    auto cut = tc.referenceCut;
    fb->createLoopback("AETHER test cable", 2, 48000.0, [st, cut](float* buf, std::size_t frames, int ch) {
        for (std::size_t i = 0; i < frames; ++i) {
            const float x = buf[i * static_cast<std::size_t>(ch)];
            const double y = st->lp.process(st->hp.process(x));
            st->line[st->pos] = static_cast<float>(y);
            const float direct = st->line[(st->pos + 1024 - 72) % 1024];         // 1.5 ms
            const float refl = st->line[(st->pos + 1024 - 72 - 240) % 1024];     // +5 ms
            st->pos = (st->pos + 1) % 1024;
            buf[i * static_cast<std::size_t>(ch) + 1] = 0.7f * direct + 0.22f * refl;
            if (cut->load()) buf[i * static_cast<std::size_t>(ch)] = 0.0f;  // fault injection: reference cable pulled
        }
    });
    c.logEvent("Test", "virtual 'AETHER test cable' device added (command line --test-cable)");
    return tc;
}

// Testing aid (--demo-align): a main (LR4 high-pass 90 Hz, arriving at 20 ms) and a sub (LR4 low-pass 90 Hz,
// arriving 8 ms later) captured the way an engineer would - each with its own delay compensation - then aligned.
// Like a real H1 capture with 16 averages, each sees an output noise floor 48 dB below its passband: where the
// source has no output the estimate is averaged-down noise (random phase) and coherence falls to about 1/16.
void demoAlignment(app::AppController& c, bool difference) {
    const double fs = 48000.0;
    auto lp = dsp::butterworthLowpass(2, 90.0, fs), hp = dsp::butterworthHighpass(2, 90.0, fs);
    dsp::Random noise(2026);
    auto make = [&](bool sub, double captureMs, const char* name, const char* color) {
        data::Trace t;
        t.id = data::newId();
        t.name = name;
        t.kind = data::TraceKind::Transfer;
        t.color = color;
        t.createdUtc = data::nowUtc();
        t.sampleRate = fs;
        t.delayMs = captureMs;
        t.source = "demo (synthetic)";
        for (double f = 20.0; f <= 20000.0; f *= std::pow(2.0, 1.0 / 48.0)) {
            const auto l = lp.response(f, fs), h = hp.response(f, fs);
            const dsp::Complex s = (sub ? l * l * std::polar(1.0, -dsp::kTwoPi * f * 0.028) : h * h * std::polar(1.0, -dsp::kTwoPi * f * 0.020)) *
                                   std::polar(1.0, dsp::kTwoPi * f * captureMs * 1e-3);
            constexpr double averages = 16.0;
            const double floorPower = std::pow(10.0, -48.0 / 10.0);
            const double residual = std::sqrt(floorPower / (2.0 * averages));  // noise left in the averaged cross-spectrum
            const dsp::Complex v = s + dsp::Complex(noise.gaussian() * residual, noise.gaussian() * residual);
            const double gamma2 = std::norm(s) / (std::norm(s) + floorPower);
            t.freq.push_back(f);
            t.magnitudeDb.push_back(static_cast<float>(dsp::amplitudeToDb(std::abs(v))));
            t.phaseDeg.push_back(static_cast<float>(dsp::radToDeg(std::arg(v))));
            t.coherence.push_back(static_cast<float>(gamma2 + (1.0 - gamma2) / averages));  // estimator bias ~1/averages
            t.groupDelayMs.push_back(0.0f);
        }
        const auto id = QString::fromStdString(t.id);
        c.tracesController()->add(std::move(t));
        return id;
    };
    const QString main = make(false, 20.0, "Main L (demo)", "#4FC3F7"), sub = make(true, 33.0, "Sub (demo)", "#FF8A65");
    const auto r = c.tracesController()->align(main, sub, 64.0, 127.0, 20.0, true);
    c.logEvent("Align", r.value("text").toString());
    if (r.value("ok").toBool()) c.tracesController()->setAlignment(sub, r.value("delayMs").toDouble(), 0.0, r.value("invert").toBool());
    c.tracesController()->combine(main, sub, difference);
}

// Testing aid (--demo-eq): a system measured against a -1 dB/octave house curve, with a room mode (+6 dB at 160 Hz),
// a harsh horn region (+4 dB at 2.8 kHz), a floor-bounce cancellation (-14 dB at 450 Hz, narrow) and an HF
// roll-off (-4 dB at 12 kHz, broad). Then the EQ suggestion runs on it, as its button does.
void demoEq(app::AppController& c) {
    data::Trace t;
    t.id = data::newId();
    t.name = "Main L at FOH (demo)";
    t.kind = data::TraceKind::Transfer;
    t.color = "#4FC3F7";
    t.createdUtc = data::nowUtc();
    t.sampleRate = 48000.0;
    t.source = "demo (synthetic)";
    const auto targets = data::builtinTargets();
    const auto& tilt = *std::find_if(targets.begin(), targets.end(), [](const auto& x) { return x.id == "tilt1"; });
    for (double f = 20.0; f <= 20000.0; f *= std::pow(2.0, 1.0 / 48.0)) {
        const double db = tilt.at(f) + dsp::peakingResponseDb(f, 160.0, 6.0, 2.5) + dsp::peakingResponseDb(f, 2800.0, 4.0, 3.0) +
                          dsp::peakingResponseDb(f, 450.0, -14.0, 10.0) + dsp::peakingResponseDb(f, 12000.0, -4.0, 0.8);
        t.freq.push_back(f);
        t.magnitudeDb.push_back(static_cast<float>(db));
        t.phaseDeg.push_back(0.0f);
        t.coherence.push_back(0.98f);
        t.groupDelayMs.push_back(0.0f);
    }
    const auto id = QString::fromStdString(t.id);
    c.tracesController()->add(std::move(t));
    c.tracesController()->setTargetVisible("tilt1", true);
    const auto r = c.tracesController()->suggestEq(id, "tilt1", 6, 3.0);
    c.logEvent("EQ", r.value("text").toString().section('\n', 0, 0));
    QStringList bands;
    for (const auto& b : r.value("bands").toList()) {
        const auto m = b.toMap();
        bands << QString("%1 Hz %2 dB Q %3").arg(m["frequency"].toDouble(), 0, 'f', 0).arg(m["gain"].toDouble(), 0, 'f', 1).arg(m["q"].toDouble(), 0, 'f', 2);
    }
    c.logEvent("EQ", bands.join("; "));
}

}  // namespace

int main(int argc, char** argv) {
    QQuickStyle::setStyle("Fusion");
    QSurfaceFormat fmt = QSurfaceFormat::defaultFormat();
    fmt.setSamples(4);  // anti-aliased plot geometry
    QSurfaceFormat::setDefaultFormat(fmt);

    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName("AETHER");
    QGuiApplication::setOrganizationName("AETHER");
    QGuiApplication::setApplicationVersion("1.0.0");
    {
        QIcon icon;  // window and taskbar icon (the exe's own icon comes from aether.rc)
        for (int s : {16, 24, 32, 48, 64, 128, 256}) icon.addFile(QString(":/logo/aether-%1.png").arg(s), QSize(s, s));
        QGuiApplication::setWindowIcon(icon);
    }
    applyDarkPalette(app);

    QCommandLineParser parser;
    parser.setApplicationDescription("AETHER acoustic measurement and analysis platform");
    parser.addHelpOption();
    parser.addVersionOption();
    QCommandLineOption sessionOpt("session", "Open a session folder.", "folder");
    QCommandLineOption shotOpt("shot", "Render a page to a PNG and exit (automation/testing).", "page:file");
    QCommandLineOption testCableOpt("test-cable", "Add the virtual 'AETHER test cable' device (testing aid).");
    QCommandLineOption scriptOpt("demo-script", "With --test-cable: open the cable and start engines (testing aid).");
    QCommandLineOption noRestoreOpt("no-restore", "Start with an empty workspace instead of restoring the last one.");
    QCommandLineOption faultOpt("demo-fault",
                                "With --test-cable: inject a fault after N seconds (testing aid): 'unplug@N' removes the cable "
                                "(device lost), 'refcut@N' silences its reference channel, 'flap@N' removes it for 3 s, "
                                "'misdelay@N' sets a wrong 60 ms delay on the first TF engine (coherence collapses).",
                                "kind@seconds");
    QCommandLineOption restoreOpt("restore", "Restore the last workspace even in test mode (testing aid; test runs keep their own copy).");
    QCommandLineOption calOpt("demo-cal", "With --demo-script: apply a manual calibration offset (dB) to the cable's input 2 (testing aid).", "dB");
    QCommandLineOption alignOpt("demo-align", "Load a synthetic main and sub trace and align them (testing aid).");
    QCommandLineOption logOpt("demo-log", "With --demo-script: record a short SPL log, then open it in the stored-log viewer (testing aid).");
    QCommandLineOption unwrapOpt("demo-unwrap", "Show transfer-function phase unwrapped (testing aid).");
    QCommandLineOption diffOpt("demo-diff", "With --demo-align: add the difference A/B trace instead of the predicted sum (testing aid).");
    QCommandLineOption presetOpt("demo-preset", "With --demo-script: apply this TF preset to the demo engine, as its button does (testing aid).", "name");
    QCommandLineOption captureOpt("demo-capture", "With --demo-script: capture the demo TF engine after N seconds, as Space does, and log the result (testing aid).",
                                  "seconds");
    QCommandLineOption extractGuideOpt("extract-guide", "Write the built-in user guide to the data folder, print its path and exit (testing aid).");
    QCommandLineOption ringOpt("demo-ring", "Turn on the RTA ring-out finder (testing aid).");
    QCommandLineOption eqOpt("demo-eq", "Load a synthetic system response with known problems and suggest EQ against the -1 dB/oct target (testing aid).");
    QCommandLineOption lineCheckOpt("demo-linecheck", "With --demo-script: run a line check over the cable's two outputs, 4 s each, from 3 s (testing aid).");
    QCommandLineOption toneOpt("demo-tone",
                               "With --demo-script: play a sine at this frequency instead of pink noise and analyse the cable's "
                               "input 1 with harmonic analysis (testing aid).",
                               "Hz");
    parser.addOptions({sessionOpt, shotOpt, testCableOpt, scriptOpt, noRestoreOpt, faultOpt, restoreOpt, calOpt, alignOpt, logOpt, unwrapOpt, diffOpt, presetOpt,
                       captureOpt, toneOpt, ringOpt, eqOpt, lineCheckOpt, extractGuideOpt});
    parser.process(app);

    // Test aids (virtual cable, screenshots) never touch the user's real workspace copy.
    const bool testMode = parser.isSet(testCableOpt) || parser.isSet(shotOpt) || parser.isSet(alignOpt) || parser.isSet(eqOpt) || parser.isSet(extractGuideOpt);
    app::AppController controller(nullptr, testMode);
    if (parser.isSet(extractGuideOpt)) {
        QString err;
        const QString path = controller.extractGuide(&err);
        std::fputs(((path.isEmpty() ? "error: " + err : path) + "\n").toLocal8Bit().constData(), stdout);
        return path.isEmpty() ? 1 : 0;
    }
    TestCable cable;
    if (parser.isSet(testCableOpt)) cable = addTestCable(controller);
    if (parser.isSet(faultOpt) && cable.backend) {
        const QStringList f = parser.value(faultOpt).split('@');
        const int ms = static_cast<int>((f.size() > 1 ? f[1].toDouble() : 5.0) * 1000.0);
        const QString kind = f.value(0);
        QTimer::singleShot(ms, &controller, [cable, kind, &controller] {
            if (kind == "unplug" || kind == "flap") cable.backend->setLoopbackPlugged("AETHER test cable", false);
            if (kind == "refcut") cable.referenceCut->store(true);
            if (kind == "misdelay" && !controller.tfController()->list().empty())  // a wrong delay: coherence collapses
                controller.tfController()->setDelay(controller.tfController()->list().front()->id(), 60.0);
            controller.logEvent("Test", "injected fault: " + kind);
        });
        if (kind == "flap")  // a 3 s outage: the device comes back on its own
            QTimer::singleShot(ms + 3000, &controller, [cable, &controller] {
                cable.backend->setLoopbackPlugged("AETHER test cable", true);
                controller.logEvent("Test", "virtual cable plugged in again");
            });
    }
    if (parser.isSet(logOpt) && parser.isSet(scriptOpt)) {
        // Testing aid: record a short SPL log (through any injected fault), then open it in the stored-log viewer.
        QTimer::singleShot(1000, &controller, [&controller] { controller.splController()->startLogging("demo log (virtual cable)"); });
        QTimer::singleShot(9000, &controller, [&controller] {
            controller.splController()->stopLogging();
            const auto logs = controller.library().splLogs();
            if (!logs.empty()) controller.splController()->viewLog(logs.front().id);
        });
    }
    if (parser.isSet(sessionOpt))
        controller.openSession(QUrl::fromLocalFile(parser.value(sessionOpt)));
    else if (parser.isSet(restoreOpt) ||
             (!testMode && !parser.isSet(noRestoreOpt) && !controller.recoveryAvailable() && controller.restoreOnStart()))
        controller.restoreLastWorkspace();  // after a crash the recovery dialog asks instead

    if (parser.isSet(alignOpt)) demoAlignment(controller, parser.isSet(diffOpt));
    if (parser.isSet(eqOpt)) demoEq(controller);
    if (parser.isSet(ringOpt)) controller.rtaController()->setRingOut(true);
    if (parser.isSet(lineCheckOpt) && parser.isSet(scriptOpt))
        QTimer::singleShot(3000, &controller, [&controller] {
            const QString err = controller.genController()->startLineCheck({0, 1}, 4.0);
            if (!err.isEmpty()) controller.logEvent("Test", "line check not started: " + err);
        });
    if (parser.isSet(unwrapOpt)) controller.tfController()->setUnwrapPhase(true);

    QQmlApplicationEngine engine;
    qmlRegisterSingletonInstance("AetherBackend", 1, 0, "App", &controller);
    // Screenshot mode renders without showing (or focusing) a window.
    engine.rootContext()->setContextProperty("shotMode", parser.isSet(shotOpt));
    engine.loadFromModule("Aether", "Main");
    if (engine.rootObjects().isEmpty()) return 1;
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    if (window && !parser.isSet(shotOpt)) {
        // Fit the window to the screen it opens on (its available area, without the taskbar). At 125-150 % display
        // scaling a laptop screen is only about 1536 x 816 logical pixels: a fixed 1600 x 980 window with a
        // 1100 x 700 minimum started taller than the screen and could not be made smaller.
        if (QScreen* screen = window->screen()) {
            const QRect a = screen->availableGeometry();
            const int w = std::min(1600, static_cast<int>(a.width() * 0.92));
            const int h = std::min(980, static_cast<int>(a.height() * 0.88));
            window->setMinimumSize(QSize(std::min(window->minimumWidth(), static_cast<int>(a.width() * 0.6)),
                                         std::min(window->minimumHeight(), static_cast<int>(a.height() * 0.6))));
            window->resize(w, h);
            window->setPosition(a.x() + (a.width() - w) / 2, a.y() + std::max(0, (a.height() - h) / 2 - 10));
        }
        window->show();
    }

    if (parser.isSet(scriptOpt) && parser.isSet(testCableOpt)) {
        // Testing aid: open the virtual cable, play pink noise into it and run one engine of each kind.
        controller.openInput("loopback:AETHER test cable", 48000, 512, false, false);
        controller.openOutput("loopback:AETHER test cable", 48000, 512, false, false);
        const int ref = controller.channelByKey("loopback:AETHER test cable#0");
        const int meas = controller.channelByKey("loopback:AETHER test cable#1");
        const bool tone = parser.isSet(toneOpt);
        controller.rtaController()->addEngine(tone ? ref : meas);  // input 1 carries the generator signal unaltered
        QVariantMap cfg;
        cfg["bandFraction"] = 0;
        if (tone) cfg["harmonicAnalysis"] = true;
        controller.rtaController()->setConfig(controller.rtaController()->list().front()->id(), cfg);
        const int tf = controller.tfController()->addEngine(ref, meas);
        if (parser.isSet(presetOpt)) {
            const QString err = controller.tfController()->applyPreset(tf, parser.value(presetOpt));
            controller.logEvent("Test", err.isEmpty() ? "preset applied: " + parser.value(presetOpt) : "preset not applied: " + err);
        }
        if (parser.isSet(captureOpt))
            QTimer::singleShot(static_cast<int>(parser.value(captureOpt).toDouble() * 1000.0), &controller, [&controller, tf] {
                const QString warning = controller.tfController()->capture(tf);
                controller.logEvent("Capture", warning.isEmpty() ? QString("captured, no quality warning") : warning);
            });
        if (parser.isSet(calOpt)) controller.applyManual(meas, parser.value(calOpt).toDouble(), {{"microphone", "test (virtual)"}});
        controller.splController()->addMeter(meas);
        QVariantMap gen;
        gen["outputDeviceId"] = "loopback:AETHER test cable";
        gen["routes"] = QVariantList{QVariantMap{{"channel", 0}, {"trimDb", 0.0}, {"enabled", true}}};
        if (tone)
            gen["signal"] = QVariantMap{{"type", "Sine"}, {"frequency", parser.value(toneOpt).toDouble()}, {"levelDbfs", engine::kDefaultGeneratorLevelDbfs}};
        controller.genController()->apply(gen);
        controller.genController()->enable();
        QTimer::singleShot(2500, &controller, [&controller, tf] { controller.tfController()->findDelay(tf); });
        QTimer::singleShot(3000, &controller, [&controller, ref, meas] {
            auto* ir = qobject_cast<app::ImpulseController*>(controller.ir());
            ir->measure({{"method", "dual"}, {"reference", ref}, {"measurement", meas}, {"length", 32768}, {"averages", 4}});
        });
    }

    if (parser.isSet(shotOpt)) {
        // "page:file[,page:file...]" - each page is shown, given time to update, then grabbed offscreen.
        auto shots = std::make_shared<QStringList>(parser.value(shotOpt).split(','));
        auto next = std::make_shared<std::function<void()>>();
        *next = [window, shots, next, &app] {
            if (shots->isEmpty()) {
                app.quit();
                return;
            }
            const QString spec = shots->takeFirst();
            const auto colon = spec.indexOf(':');
            window->setProperty("currentPage", spec.left(colon));
            QTimer::singleShot(2000, &app, [window, file = spec.mid(colon + 1), next] {
                window->grabWindow().save(file);
                (*next)();
            });
        };
        QTimer::singleShot(parser.isSet(scriptOpt) ? 8000 : 1500, &app, [next] { (*next)(); });
    }
    return app.exec();
}
