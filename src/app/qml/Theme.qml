// SPDX-License-Identifier: GPL-3.0-or-later
pragma Singleton
import QtQuick

QtObject {
    readonly property color bg: "#15181c"
    readonly property color panel: "#1c2026"
    readonly property color panelAlt: "#22272e"
    readonly property color border: "#2c323b"
    readonly property color text: "#e1e4e8"
    readonly property color muted: "#8a939f"
    readonly property color accent: "#4fc3f7"
    readonly property color ok: "#4caf50"
    readonly property color warn: "#ffb300"
    readonly property color alarm: "#e53935"
    readonly property int small: 11
    readonly property int normal: 12
    readonly property string mono: "Consolas"

    function db(v, digits) {
        if (v === undefined || v === null || v !== v || v < -250) return "–"
        return Number(v).toFixed(digits === undefined ? 1 : digits)
    }
    function num(v, digits) {
        if (v === undefined || v === null || v !== v) return "–"
        return Number(v).toFixed(digits === undefined ? 2 : digits)
    }
    function hz(f) {
        if (f === undefined || f !== f) return "–"
        return f >= 1000 ? (f / 1000).toFixed(f >= 10000 ? 1 : 2) + " kHz" : f.toFixed(f >= 100 ? 0 : 1) + " Hz"
    }
}
