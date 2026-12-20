import QtQuick
import QtQuick.Controls

// A key, drawn like a terminal's reverse-video block.
Rectangle {
    property string key
    implicitWidth: Math.max(20, label.implicitWidth + 10)
    implicitHeight: 20
    radius: Math.min(3, theme.radius)
    color: theme.colors.lighter_background || theme.colors.selection

    Label {
        id: label
        anchors.centerIn: parent
        text: parent.key
        font.pixelSize: 11
        font.bold: true
        color: theme.accent
    }
}
