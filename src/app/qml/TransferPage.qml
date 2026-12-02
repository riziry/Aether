// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AetherBackend
import Aether

Item {
    id: page
    readonly property var tf: App.tf
    property var cfg: tf.selected >= 0 ? tf.config(tf.selected) : ({})
    property var averageSelection: ({})

    Connections { target: page.tf; function onEnginesChanged() { page.cfg = page.tf.selected >= 0 ? page.tf.config(page.tf.selected) : ({}) } }
    function set(key, value) { var m = {}; m[key] = value; tf.setConfig(tf.selected, m); cfg = tf.config(tf.selected) }
    function channelIndex(id) { for (var i = 0; i < App.channels.length; ++i) if (App.channels[i].id === id) return i; return -1 }

    RowLayout {
        anchors.fill: parent
        anchors.margins: 8
        spacing: 8

        ScrollView {
            Layout.preferredWidth: 310
            Layout.fillHeight: true
            contentWidth: availableWidth
            ColumnLayout {
                width: parent.width
                spacing: 8

                Panel {
                    title: "Transfer function engines"
                    Layout.fillWidth: true
                    GridLayout {
                        columns: 2
                        Text { text: "Reference"; color: Theme.muted }
                        ComboBox { id: refCombo; Layout.fillWidth: true; model: App.channels; textRole: "name"; valueRole: "id" }
                        Text { text: "Measurement"; color: Theme.muted }
                        ComboBox { id: measCombo; Layout.fillWidth: true; model: App.channels; textRole: "name"; valueRole: "id"; currentIndex: Math.min(1, App.channels.length - 1) }
                    }
                    Button { text: "Add engine"; enabled: refCombo.currentIndex >= 0 && measCombo.currentIndex >= 0; onClicked: page.tf.addEngine(refCombo.currentValue, measCombo.currentValue) }
                    Repeater {
                        model: page.tf.engines
                        delegate: ColumnLayout {
                            required property var modelData
                            Layout.fillWidth: true
                            spacing: 0
                            RowLayout {
                                Layout.fillWidth: true
                                CheckBox { checked: modelData.visible; onToggled: page.tf.setEngineVisible(modelData.id, checked) }
                                Rectangle { width: 10; height: 10; radius: 5; color: modelData.color }
                                Text {
                                    Layout.fillWidth: true; elide: Text.ElideRight; text: modelData.name; font.pixelSize: 12
                                    color: page.tf.selected === modelData.id ? Theme.accent : Theme.text
                                    MouseArea { anchors.fill: parent; onClicked: if (!modelData.liveAverage) page.tf.selected = modelData.id }
                                }
                                Text { visible: (modelData.state || "") !== ""; text: (modelData.state || "").toUpperCase(); color: modelData.state === "paused" ? Theme.muted : modelData.state === "waiting for signal" ? Theme.warn : Theme.alarm; font.pixelSize: 10; font.bold: true }
                                CheckBox {
                                    visible: !modelData.liveAverage
                                    text: "avg"; font.pixelSize: 10
                                    onToggled: { var s = page.averageSelection; s[modelData.id] = checked; page.averageSelection = s }
                                    ToolTip.text: "Include in a live average"; ToolTip.visible: hovered
                                }
                                ToolButton { text: modelData.active ? "❚❚" : "▶"; onClicked: page.tf.setEngineActive(modelData.id, !modelData.active) }
                                ToolButton { text: "✕"; onClicked: page.tf.removeEngine(modelData.id) }
                            }
                            Text {
                                text: modelData.liveAverage ? modelData.referenceName + " · " + modelData.measurementName
                                                            : "Ref " + modelData.referenceName + " → " + modelData.measurementName + " · " + Theme.num(modelData.delayMs, 3) + " ms"
                                color: Theme.muted; font.pixelSize: 10; leftPadding: 44
                            }
                        }
                    }
                    RowLayout {
                        ComboBox { id: avgType; Layout.fillWidth: true; model: ["Polar (dB)", "Complex", "Power", "Linear", "Coherence-weighted"] }
                        Button {
                            text: "Live average"
                            onClicked: {
                                var ids = []
                                for (var k in page.averageSelection) if (page.averageSelection[k]) ids.push(parseInt(k))
                                if (page.tf.addLiveAverage(ids, avgType.currentText.split(" ")[0]) < 0) win.notify("Tick 'avg' on at least two engines first")
                            }
                        }
                    }
                }

                Panel {
                    title: "Selected engine"
                    Layout.fillWidth: true
                    visible: page.tf.selected >= 0
                    GridLayout {
                        columns: 2
                        columnSpacing: 8
                        Layout.fillWidth: true
                        Text { text: "Reference"; color: Theme.muted }
                        ComboBox { Layout.fillWidth: true; model: App.channels; textRole: "name"; valueRole: "id"; currentIndex: page.channelIndex(page.cfg.reference); onActivated: page.set("reference", currentValue) }
                        Text { text: "Measurement"; color: Theme.muted }
                        ComboBox { Layout.fillWidth: true; model: App.channels; textRole: "name"; valueRole: "id"; currentIndex: page.channelIndex(page.cfg.measurement); onActivated: page.set("measurement", currentValue) }
                        Text { text: "FFT"; color: Theme.muted }
                        ComboBox {
                            Layout.fillWidth: true
                            model: ["MTW (multi-time-window)", "1024", "2048", "4096", "8192", "16384", "32768", "65536", "131072"]
                            currentIndex: page.cfg.multiTimeWindow ? 0 : Math.max(0, model.indexOf(String(page.cfg.fftSize)))
                            onActivated: { if (currentIndex === 0) page.set("multiTimeWindow", true); else { page.set("multiTimeWindow", false); page.set("fftSize", parseInt(model[currentIndex])) } }
                        }
                        Text { text: "Averaging"; color: Theme.muted }
                        RowLayout {
                            ComboBox { Layout.fillWidth: true; model: ["None", "FIFO", "Exponential", "Infinite"]; currentIndex: model.indexOf(page.cfg.averaging); onActivated: page.set("averaging", model[currentIndex]) }
                            SpinBox { visible: page.cfg.averaging === "FIFO"; from: 1; to: 128; editable: true; value: page.cfg.averageFrames || 8; onValueModified: page.set("averageFrames", value) }
                        }
                        Text { text: "Avg type"; color: Theme.muted }
                        ComboBox { Layout.fillWidth: true; model: ["Complex", "Polar"]; currentIndex: model.indexOf(page.cfg.averagingType); onActivated: page.set("averagingType", model[currentIndex]) }
                        Text { text: "Smoothing"; color: Theme.muted }
                        ComboBox {
                            Layout.fillWidth: true
                            model: ["None", "1/48 oct", "1/24 oct", "1/12 oct", "1/6 oct", "1/3 oct", "1/1 oct"]
                            property var v: [0, 48, 24, 12, 6, 3, 1]
                            currentIndex: v.indexOf(page.cfg.smoothingFraction)
                            onActivated: page.set("smoothingFraction", v[currentIndex])
                        }
                        Text { text: "Polarity"; color: Theme.muted }
                        CheckBox { text: "invert"; checked: page.cfg.invertPolarity === true; onToggled: page.set("invertPolarity", checked) }
                        Text { text: "Coherence blank"; color: Theme.muted }
                        RowLayout {
                            Slider { id: blank; Layout.fillWidth: true; from: 0; to: 0.9; value: page.tf.coherenceBlank; onMoved: page.tf.coherenceBlank = value }
                            Text { text: (blank.value * 100).toFixed(0) + " %"; color: Theme.text; font.pixelSize: 11 }
                        }
                        Text { text: "Signal gate"; color: Theme.muted }
                        RowLayout {
                            CheckBox {
                                id: gateOn; text: "on"; checked: (page.cfg.signalGateDbfs || -90) > -299
                                onToggled: page.set("signalGateDbfs", checked ? gateLevel.value : -300)
                                ToolTip.text: "Frames whose reference or measurement is below this level are not averaged (pulled cable, muted source); the trace keeps the last valid data and is flagged"
                                ToolTip.visible: hovered
                            }
                            SpinBox {
                                id: gateLevel; enabled: gateOn.checked; from: -140; to: -40; stepSize: 5; editable: true
                                value: (page.cfg.signalGateDbfs || -90) > -299 ? page.cfg.signalGateDbfs : -90
                                onValueModified: page.set("signalGateDbfs", value)
                            }
                            Text { text: "dBFS"; color: Theme.muted; font.pixelSize: 11 }
                        }
                    }
                    RowLayout {
                        Button { text: "Capture"; onClicked: win.notify(page.tf.capture(page.tf.selected)) }
                        Button { text: "Capture all"; onClicked: win.notify(page.tf.captureAll()) }
                        Button { text: "Reset avg"; onClicked: page.tf.resetAverages(page.tf.selected) }
                    }
                }

                Panel {
                    title: "Delay"
                    Layout.fillWidth: true
                    visible: page.tf.selected >= 0
                    RowLayout {
                        TextField {
                            id: delayField
                            Layout.preferredWidth: 100
                            text: Theme.num(page.tf.status.delayMs, 3)
                            validator: DoubleValidator {}
                            onEditingFinished: page.tf.setDelay(page.tf.selected, parseFloat(text))
                        }
                        Text {
                            text: "ms  (" + Theme.num((page.tf.status.delayMs || 0) / 1000 * App.speedOfSound, 2) + " m)"
                                  + (page.tf.status.driftCompensated ? "  + drift " + Theme.num(page.tf.status.driftOffsetMs || 0, 3) + " ms" : "")
                            color: Theme.muted
                        }
                    }
                    // Clock domains: reference and measurement from different devices drift apart.
                    Text {
                        visible: page.tf.status.crossClock === true
                        Layout.fillWidth: true; wrapMode: Text.Wrap; font.pixelSize: 11
                        text: page.tf.status.driftCompensated
                              ? "Reference and measurement are on different device clocks: drift " + Theme.num(page.tf.status.driftPpm || 0, 2) + " ppm, compensated frame by frame."
                              : "Reference and measurement are on different device clocks: measuring the drift (needs about 8 s of steady signal). High-frequency results are unreliable until it is compensated."
                        color: page.tf.status.driftCompensated ? Theme.muted : Theme.warn
                    }
                    RowLayout {
                        Repeater {
                            model: [-1, -0.1, -0.01, 0.01, 0.1, 1]
                            Button { required property var modelData; text: (modelData > 0 ? "+" : "") + modelData; implicitWidth: 44; onClicked: page.tf.nudgeDelay(page.tf.selected, modelData) }
                        }
                    }
                    RowLayout {
                        Button { text: page.tf.status.searching ? "Searching…" : "Find delay"; enabled: !page.tf.status.searching; onClicked: page.tf.findDelay(page.tf.selected) }
                        Switch { text: "Track"; checked: page.tf.status.tracking === true; onToggled: page.tf.setTracking(page.tf.selected, checked) }
                    }
                    Text {
                        visible: page.tf.status.foundMs !== undefined
                        text: page.tf.status.foundValid === false
                              ? "not found: " + (page.tf.status.atSearchLimit ? "the peak is at the edge of the ±" + Theme.num(page.tf.status.finderRangeMs || 0, 0) + " ms range (delay probably longer — widen the range)"
                                                                               : "confidence too low (" + Theme.num((page.tf.status.confidence || 0) * 100, 0) + " %) — check the signal, band and range")
                              : "found " + Theme.num(page.tf.status.foundMs, 3) + " ms · confidence " + Theme.num((page.tf.status.confidence || 0) * 100, 0) + " %"
                                + (page.tf.status.inverted ? " · POLARITY INVERTED" : "") + (page.tf.status.stable ? " · stable" : "")
                        color: page.tf.status.foundValid !== false && (page.tf.status.confidence || 0) > 0.6 ? Theme.ok : Theme.warn
                        font.pixelSize: 11; wrapMode: Text.Wrap; Layout.fillWidth: true
                    }
                    // Delay finder band and search range (sub, long throw, full range)
                    RowLayout {
                        Layout.fillWidth: true
                        ComboBox {
                            id: finderPreset
                            Layout.fillWidth: true
                            model: ["Full range: 100 Hz–10 kHz, ±1 s", "Subwoofer: 20–150 Hz, ±1 s", "Long throw: 500 Hz–4 kHz, ±2 s", "Custom"]
                            readonly property var presets: [[100, 10000, 1000], [20, 150, 1000], [500, 4000, 2000]]
                            currentIndex: {
                                const lo = page.tf.status.finderLowHz, hi = page.tf.status.finderHighHz, r = page.tf.status.finderRangeMs
                                for (let i = 0; i < presets.length; ++i) if (presets[i][0] === lo && presets[i][1] === hi && presets[i][2] === r) return i
                                return 3
                            }
                            onActivated: if (currentIndex < 3) page.tf.setConfig(page.tf.selected, { delayFinderLowHz: presets[currentIndex][0], delayFinderHighHz: presets[currentIndex][1], delaySearchMs: presets[currentIndex][2] })
                            ToolTip.text: "Delay finder band and search range. Use the subwoofer band for subs (the found delay is the impulse peak, including the crossover's group delay)."
                            ToolTip.visible: hovered
                        }
                    }
                    RowLayout {
                        Text { text: "band"; color: Theme.muted; font.pixelSize: 11 }
                        TextField {
                            Layout.preferredWidth: 56
                            text: Theme.num(page.tf.status.finderLowHz || 100, 0)
                            validator: DoubleValidator { bottom: 10; top: 20000 }
                            onEditingFinished: page.tf.setConfig(page.tf.selected, { delayFinderLowHz: parseFloat(text) })
                        }
                        Text { text: "–"; color: Theme.muted }
                        TextField {
                            Layout.preferredWidth: 64
                            text: Theme.num(page.tf.status.finderHighHz || 10000, 0)
                            validator: DoubleValidator { bottom: 20; top: 24000 }
                            onEditingFinished: page.tf.setConfig(page.tf.selected, { delayFinderHighHz: parseFloat(text) })
                        }
                        Text { text: "Hz  ±"; color: Theme.muted; font.pixelSize: 11 }
                        TextField {
                            Layout.preferredWidth: 56
                            text: Theme.num(page.tf.status.finderRangeMs || 1000, 0)
                            validator: DoubleValidator { bottom: 10; top: 5000 }
                            onEditingFinished: page.tf.setConfig(page.tf.selected, { delaySearchMs: parseFloat(text) })
                        }
                        Text { text: "ms"; color: Theme.muted; font.pixelSize: 11 }
                    }
                    Text {
                        text: "levels ref " + Theme.db(page.tf.status.referenceDbfs) + " / meas " + Theme.db(page.tf.status.measurementDbfs) + " dBFS · mean coherence " + Theme.num((page.tf.status.meanCoherence || 0) * 100, 0) + " %"
                        color: Theme.muted; font.pixelSize: 10; wrapMode: Text.Wrap; Layout.fillWidth: true
                    }
                    Repeater {
                        model: page.tf.engines.length > 1 ? page.tf.delayComparison() : []
                        Text { required property var modelData; text: modelData.name + ": " + Theme.num(modelData.delayMs, 3) + " ms (" + (modelData.relativeMs >= 0 ? "+" : "") + Theme.num(modelData.relativeMs, 3) + ")"; color: Theme.text; font.pixelSize: 10 }
                    }
                }
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 6
            AlertBanners { Layout.fillWidth: true; alerts: page.tf.alerts }
            Plot {
                Layout.fillWidth: true; Layout.fillHeight: true; Layout.preferredHeight: 4
                title: "Magnitude"
                view.source: page.tf; view.kind: PlotView.Magnitude
                view.xMin: 20; view.xMax: 20000; view.yMin: -30; view.yMax: 18; view.yUnit: "dB"
            }
            Plot {
                Layout.fillWidth: true; Layout.fillHeight: true; Layout.preferredHeight: 3
                title: "Phase"
                view.source: page.tf; view.kind: PlotView.Phase
                view.xMin: 20; view.xMax: 20000; view.yMin: -180; view.yMax: 180; view.yUnit: "deg"
            }
            RowLayout {
                Layout.fillWidth: true; Layout.fillHeight: true; Layout.preferredHeight: 3
                spacing: 6
                ColumnLayout {
                    Layout.preferredWidth: 100
                    Layout.fillWidth: true; Layout.fillHeight: true
                    TabBar {
                        id: lowerTabs
                        Layout.fillWidth: true
                        TabButton { text: "Coherence" }
                        TabButton { text: "Group delay" }
                    }
                    Plot {
                        Layout.fillWidth: true; Layout.fillHeight: true
                        title: lowerTabs.currentIndex === 0 ? "Coherence" : "Group delay"
                        view.source: page.tf
                        view.kind: lowerTabs.currentIndex === 0 ? PlotView.Coherence : PlotView.GroupDelay
                        view.xMin: 20; view.xMax: 20000
                        view.yMin: lowerTabs.currentIndex === 0 ? 0 : -10
                        view.yMax: lowerTabs.currentIndex === 0 ? 100 : 40
                        view.yUnit: lowerTabs.currentIndex === 0 ? "%" : "ms"
                    }
                }
                Plot {
                    Layout.fillWidth: true; Layout.fillHeight: true
                    title: "Live impulse response"
                    Layout.preferredWidth: 100
                    view.source: page.tf; view.kind: PlotView.ImpulseLinear
                    view.logX: false; view.xMin: -10; view.xMax: 60; view.yMin: -1.1; view.yMax: 1.1
                    view.xUnit: "ms"; view.yUnit: ""
                }
            }
        }
    }
}
