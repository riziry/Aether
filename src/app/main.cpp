// SPDX-License-Identifier: GPL-3.0-or-later
#include "controllers.hpp"

#include "aether/audio/file_backend.hpp"
#include "aether/dsp/biquad.hpp"

#include <QCommandLineParser>
#include <QGuiApplication>
#include <QPalette>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSurfaceFormat>
#include <QTimer>

#include <atomic>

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

}  // namespace

int main(int argc, char** argv) {
    QQuickStyle::setStyle("Fusion");
    QSurfaceFormat fmt = QSurfaceFormat::defaultFormat();
    fmt.setSamples(4);  // anti-aliased plot geometry
    QSurfaceFormat::setDefaultFormat(fmt);

    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName("AETHER");
    QGuiApplication::setOrganizationName("AETHER");
    QGuiApplication::setApplicationVersion("0.1.0");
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
                                "(device lost), 'refcut@N' silences its reference channel.",
                                "kind@seconds");
    QCommandLineOption restoreOpt("restore", "Restore the last workspace even in test mode (testing aid; test runs keep their own copy).");
    parser.addOptions({sessionOpt, shotOpt, testCableOpt, scriptOpt, noRestoreOpt, faultOpt, restoreOpt});
    parser.process(app);

    // Test aids (virtual cable, screenshots) never touch the user's real workspace copy.
    const bool testMode = parser.isSet(testCableOpt) || parser.isSet(shotOpt);
    app::AppController controller(nullptr, testMode);
    TestCable cable;
    if (parser.isSet(testCableOpt)) cable = addTestCable(controller);
    if (parser.isSet(faultOpt) && cable.backend) {
        const QStringList f = parser.value(faultOpt).split('@');
        const int ms = static_cast<int>((f.size() > 1 ? f[1].toDouble() : 5.0) * 1000.0);
        const QString kind = f.value(0);
        QTimer::singleShot(ms, &controller, [cable, kind, &controller] {
            if (kind == "unplug") cable.backend->setLoopbackPlugged("AETHER test cable", false);
            if (kind == "refcut") cable.referenceCut->store(true);
            controller.logEvent("Test", "injected fault: " + kind);
        });
    }
    if (parser.isSet(sessionOpt))
        controller.openSession(QUrl::fromLocalFile(parser.value(sessionOpt)));
    else if (parser.isSet(restoreOpt) ||
             (!testMode && !parser.isSet(noRestoreOpt) && !controller.recoveryAvailable() && controller.restoreOnStart()))
        controller.restoreLastWorkspace();  // after a crash the recovery dialog asks instead

    QQmlApplicationEngine engine;
    qmlRegisterSingletonInstance("AetherBackend", 1, 0, "App", &controller);
    // Screenshot mode renders without showing (or focusing) a window.
    engine.rootContext()->setContextProperty("shotMode", parser.isSet(shotOpt));
    engine.loadFromModule("Aether", "Main");
    if (engine.rootObjects().isEmpty()) return 1;
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());

    if (parser.isSet(scriptOpt) && parser.isSet(testCableOpt)) {
        // Testing aid: open the virtual cable, play pink noise into it and run one engine of each kind.
        controller.openInput("loopback:AETHER test cable", 48000, 512, false, false);
        controller.openOutput("loopback:AETHER test cable", 48000, 512, false, false);
        const int ref = controller.channelByKey("loopback:AETHER test cable#0");
        const int meas = controller.channelByKey("loopback:AETHER test cable#1");
        controller.rtaController()->addEngine(meas);
        QVariantMap cfg;
        cfg["bandFraction"] = 0;
        controller.rtaController()->setConfig(controller.rtaController()->list().front()->id(), cfg);
        const int tf = controller.tfController()->addEngine(ref, meas);
        controller.splController()->addMeter(meas);
        QVariantMap gen;
        gen["outputDeviceId"] = "loopback:AETHER test cable";
        gen["routes"] = QVariantList{QVariantMap{{"channel", 0}, {"trimDb", 0.0}, {"enabled", true}}};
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
