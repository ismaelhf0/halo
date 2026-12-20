import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Something to fix, over the bottom of the feed: a line of text, and the
// action that fixes it with its key.
Rectangle {
    id: banner
    property alias text: message.text
    property color tone
    property string action
    property string actionKey
    signal triggered()

    Layout.fillWidth: true
    implicitHeight: row.implicitHeight + 20
    radius: Math.min(4, theme.radius)
    color: Qt.rgba(0, 0, 0, 0.72)
    border.color: tone
    border.width: 1

    RowLayout {
        id: row
        anchors.fill: parent
        anchors.leftMargin: 14
        anchors.rightMargin: 10
        spacing: 12

        Label { text: "!"; color: banner.tone; font.bold: true }
        Label {
            id: message
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            color: "white"
        }
        Rectangle {
            visible: banner.action !== ""
            Layout.preferredHeight: 28
            Layout.preferredWidth: actionRow.implicitWidth + 20
            radius: Math.min(4, theme.radius)
            color: actionMouse.containsMouse ? banner.tone : "transparent"
            border.color: banner.tone
            RowLayout {
                id: actionRow
                anchors.centerIn: parent
                spacing: 8
                Label {
                    text: banner.action
                    color: actionMouse.containsMouse ? "black" : banner.tone
                    font.bold: true
                }
                Label {
                    text: banner.actionKey
                    visible: banner.actionKey !== ""
                    color: actionMouse.containsMouse ? "black" : "white"
                    opacity: 0.7
                }
            }
            MouseArea {
                id: actionMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: banner.triggered()
            }
        }
    }
}
