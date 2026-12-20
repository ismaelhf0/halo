import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// A dot and a word in the prompt line: "● camera live".
RowLayout {
    property color dot
    property alias text: label.text
    spacing: 6

    Rectangle {
        Layout.preferredWidth: 8
        Layout.preferredHeight: 8
        radius: 4
        color: parent.dot
    }
    Label { id: label }
}
