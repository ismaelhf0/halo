import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// "❯ effect ─────────── 25": a section of the controls, terminal style.
RowLayout {
    property alias text: title.text
    // Shown at the end of the rule when set.
    property var value: undefined
    Layout.fillWidth: true
    spacing: 8

    Label { text: Qt.application.layoutDirection === Qt.RightToLeft ? "❮" : "❯"; color: theme.accent; font.bold: true }
    Label { id: title; font.bold: true }
    Rectangle {
        Layout.fillWidth: true
        Layout.preferredHeight: 1
        color: theme.colors.lighter_background || theme.colors.selection
    }
    Label {
        visible: parent.value !== undefined
        text: parent.value !== undefined ? Number(parent.value).toLocaleString(Qt.locale(), 'f', 0) : ""
        color: theme.colors.muted || theme.foreground
    }
}
