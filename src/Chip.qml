import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// A button that is on or off: a status, a style, an effect. Filled with the
// accent when on; its key, when it has one, sits faintly beside the text.
AbstractButton {
    id: chip
    property bool on: false
    property string key: ""

    focusPolicy: Qt.NoFocus
    hoverEnabled: true
    leftPadding: 10
    rightPadding: 10
    topPadding: 7
    bottomPadding: 7

    background: Rectangle {
        radius: Math.min(4, theme.radius)
        color: chip.on ? theme.accent
             : chip.hovered ? (theme.colors.selection || Qt.rgba(0.5, 0.5, 0.5, 0.15))
             : "transparent"
        border.width: 1
        border.color: chip.on ? theme.accent : (theme.colors.selection || Qt.rgba(0.5, 0.5, 0.5, 0.5))
        opacity: chip.enabled ? 1 : 0.4
    }

    contentItem: RowLayout {
        spacing: 8
        Label {
            Layout.fillWidth: true
            text: chip.text
            elide: Text.ElideRight
            color: chip.on ? theme.accentForeground : theme.foreground
            opacity: chip.enabled ? 1 : 0.5
        }
        Label {
            visible: chip.key !== ""
            text: chip.key
            font.pixelSize: 11
            font.bold: true
            color: chip.on ? theme.accentForeground : theme.accent
            opacity: 0.75
        }
    }
}
