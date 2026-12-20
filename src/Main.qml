import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import Halo

ApplicationWindow {
    id: win
    width: 1180
    height: 760
    minimumWidth: 920
    minimumHeight: 600
    visible: true
    title: "Halo"
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    readonly property var s: backend.settings
    readonly property var st: backend.state
    readonly property color muted: theme.colors.muted || theme.colors.color8 || Qt.rgba(0.55, 0.55, 0.55, 1)
    // The controls sit a shade off the background, darker on light themes
    // and darker still on dark ones, whatever the theme calls "lighter".
    readonly property color panel: theme.colors.dark_background || Qt.darker(theme.background, theme.light ? 1.04 : 1.25)
    // Single keys are off while you type your own status.
    readonly property bool typing: ownWords.activeFocus
    readonly property bool live: backend.connected
    property double now: Date.now()
    readonly property double focusLeft: Math.max(0, (s.focusEndsAt || 0) - now)

    // The countdown on screen ticks only while there is one.
    Timer {
        interval: 1000
        repeat: true
        running: win.visible && (win.s.focusEndsAt || 0) > 0
        onTriggered: win.now = Date.now()
    }

    // The preview reads the camera only while this window has the focus:
    // the Mac has one camera, and a preview left open on another workspace
    // must never keep it from a call that picked the real camera.
    Binding {
        target: backend
        property: "previewWanted"
        value: win.visible && win.active && win.visibility !== Window.Minimized
    }

    function notify(text) {
        toast.text = text
        toast.shown = true
        toastTimer.restart()
    }
    function presetText(id) {
        for (const p of backend.presets)
            if (p.id === id)
                return p.emoji + " " + qsTranslate("Status", p.text)
        return ""
    }
    function statusText() {
        if (!s.status)
            return ""
        return s.status === "custom" ? s.statusText : presetText(s.status)
    }
    function say(id) {
        backend.say(id)
        notify(id === "off" ? qsTr("Status cleared") : qsTr("Status: %1").arg(presetText(id)))
    }
    function setEffect(name) {
        backend.set("effect", name)
        notify(name === "off" ? qsTr("Effect off") : name === "blur" ? qsTr("Background blurred") : qsTr("Picture behind you"))
    }
    function flip() {
        backend.set("flipText", "toggle")
        notify(!s.flipText ? qsTr("Text flipped for people who see you mirrored") : qsTr("Text reads normally"))
    }
    function resize(step) {
        backend.set("statusSize", step)
        const next = Math.max(50, Math.min(300, (s.statusSize || 100) + (step === "bigger" ? 25 : -25)))
        notify(qsTr("Status size %1%").arg(next))
    }
    function focusFor(minutes) {
        backend.set("focus", minutes)
        notify(minutes === "stop" ? qsTr("Focus timer stopped") : qsTr("Focus for %1 minutes").arg(minutes))
    }
    function clock(ms) {
        const total = Math.ceil(ms / 1000)
        const m = Math.floor(total / 60), sec = total % 60
        return m + ":" + (sec < 10 ? "0" : "") + sec
    }

    Connections {
        target: backend
        function onProblem(message) { win.notify(message) }
    }

    Shortcut { sequence: "?"; enabled: !win.typing; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Q"; enabled: !win.typing; onActivated: Qt.quit() }
    Shortcut { sequence: "S"; enabled: !win.typing && !win.live; onActivated: backend.startEngine() }
    Shortcut { sequence: "1"; enabled: !win.typing && win.live; onActivated: win.setEffect("off") }
    Shortcut { sequence: "2"; enabled: !win.typing && win.live; onActivated: win.setEffect("blur") }
    Shortcut { sequence: "3"; enabled: !win.typing && win.live && !!win.s.picture; onActivated: win.setEffect("picture") }
    Shortcut { sequence: "Space"; enabled: !win.typing && win.live; onActivated: { backend.set("effect", "toggle"); win.notify(win.s.effect === "off" ? qsTr("Effect on") : qsTr("Effect off")) } }
    Shortcut { sequence: "["; enabled: !win.typing && win.live; onActivated: backend.set("blur", Math.max(1, (win.s.blur || 25) - 5)) }
    Shortcut { sequence: "]"; enabled: !win.typing && win.live; onActivated: backend.set("blur", Math.min(100, (win.s.blur || 25) + 5)) }
    Shortcut { sequence: "F"; enabled: !win.typing && win.live; onActivated: win.flip() }
    Shortcut { sequence: "M"; enabled: !win.typing && win.live; onActivated: { backend.set("mirror", "toggle"); win.notify(!win.s.mirror ? qsTr("Video mirrored") : qsTr("Video not mirrored")) } }
    Shortcut { sequence: "A"; enabled: !win.typing && win.live; onActivated: { backend.set("autoAway", "toggle"); win.notify(!win.s.autoAway ? qsTr("Away card on") : qsTr("Away card off")) } }
    Shortcut { sequence: "="; enabled: !win.typing && win.live; onActivated: win.resize("bigger") }
    Shortcut { sequence: "-"; enabled: !win.typing && win.live; onActivated: win.resize("smaller") }
    Shortcut { sequence: "B"; enabled: !win.typing && win.live; onActivated: win.say(win.s.status === "brb" ? "off" : "brb") }
    Shortcut { sequence: "0"; enabled: !win.typing && win.live; onActivated: win.say("off") }
    Shortcut { sequence: "P"; enabled: !win.typing && win.live; onActivated: win.focusFor(win.focusLeft > 0 ? "stop" : "25") }
    Shortcut { sequence: "T"; enabled: !win.typing && win.live; onActivated: ownWords.forceActiveFocus() }
    Shortcut { sequence: "Escape"; enabled: win.typing; onActivated: ownWords.focus = false }

    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        RowLayout {
            anchors.fill: parent
            spacing: 0

            // --- the preview: what the call sees, and what's wrong if anything.
            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 20
                    spacing: 12

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 16

                        StatusTag {
                            objectName: "engineState"
                            dot: !win.live ? (theme.colors.red || "#e06c75")
                               : win.st.camera === "live" ? (theme.colors.green || "#98c379")
                               : win.st.camera === "busy" || win.st.camera === "stalled" ? (theme.colors.yellow || "#e5c07b")
                               : win.muted
                            text: !win.live ? qsTr("engine off")
                                : win.st.level === "away" ? qsTr("away card showing")
                                : win.st.camera === "live" ? qsTr("live · %1 fps").arg(win.st.fps || 0)
                                : win.st.camera === "busy" ? qsTr("camera used by another app")
                                : win.st.camera === "stalled" ? qsTr("camera paused, reconnecting")
                                : win.st.camera === "missing" ? qsTr("no camera found")
                                : qsTr("standby, camera off")
                        }
                        Item { Layout.fillWidth: true }
                        Label {
                            text: backend.watchers.length > 0 ? qsTr("Seen in %1").arg(backend.watchers.join(", "))
                                                              : qsTr("In your call app, pick “%1”").arg(win.s.label || "Halo")
                            color: backend.watchers.length > 0 ? theme.foreground : win.muted
                            elide: Text.ElideRight
                            Layout.maximumWidth: 320
                        }
                    }

                    Rectangle {
                        id: stage
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        radius: theme.radius
                        color: theme.colors.darker_background || Qt.darker(theme.background, theme.light ? 1.1 : 1.5)
                        clip: true

                        FeedView {
                            objectName: "preview"
                            anchors.fill: parent
                            source: backend
                            visible: backend.previewing
                        }

                        Label {
                            anchors.centerIn: parent
                            visible: !backend.previewing && win.live && win.st.output === "ok"
                            text: win.active ? qsTr("Starting the preview…")
                                             : qsTr("Preview paused while Halo isn't in front, so the camera stays free")
                            color: win.muted
                        }

                        ColumnLayout {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            anchors.margins: 16

                            Banner {
                                objectName: "engineBanner"
                                visible: !win.live
                                tone: theme.colors.red || "#e06c75"
                                text: backend.starting ? qsTr("Starting Halo's engine…")
                                                       : qsTr("Halo's engine isn't running, so apps get no picture from it.")
                                action: backend.starting ? "" : qsTr("Start")
                                actionKey: "S"
                                onTriggered: backend.startEngine()
                            }
                            Banner {
                                visible: win.live && win.st.output !== undefined && win.st.output !== "ok"
                                tone: theme.colors.yellow || "#e5c07b"
                                text: qsTr("There's no camera named “%1” for apps to pick yet. Run halo doctor in a terminal to see how to add it.")
                                          .arg(win.s.label || "Halo")
                            }
                            Banner {
                                visible: win.live && !!win.st.safeMode
                                tone: theme.colors.yellow || "#e5c07b"
                                text: qsTr("Effects are off because the person model failed, so the picture is softened instead. %1")
                                          .arg(win.st.modelError || "")
                            }
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 6
                        KeyCap { key: "?" }
                        Label { text: qsTr("shortcuts"); color: win.muted }
                        Item { Layout.fillWidth: true }
                        Label {
                            text: qsTr("The preview is exactly what the call sees.")
                            color: win.muted
                        }
                    }
                }
            }

            // --- the controls.
            Rectangle {
                Layout.preferredWidth: 400
                Layout.fillHeight: true
                color: win.panel

                ScrollView {
                    id: scroller
                    anchors.fill: parent
                    contentWidth: availableWidth
                    clip: true

                    ColumnLayout {
                        width: scroller.availableWidth
                        enabled: win.live
                        spacing: 14

                        Item { Layout.preferredHeight: 6 }

                        // Status.
                        SectionTitle { text: qsTr("status"); Layout.leftMargin: 20; Layout.rightMargin: 20 }

                        GridLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: 20
                            Layout.rightMargin: 20
                            columns: 2
                            columnSpacing: 8
                            rowSpacing: 8

                            Repeater {
                                model: backend.presets
                                delegate: Chip {
                                    required property var modelData
                                    objectName: "preset_" + modelData.id
                                    Layout.fillWidth: true
                                    Layout.preferredWidth: 1
                                    text: modelData.emoji + " " + qsTranslate("Status", modelData.text)
                                    key: modelData.id === "brb" ? "B" : ""
                                    on: win.s.status === modelData.id
                                    onClicked: win.say(on ? "off" : modelData.id)
                                }
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: 20
                            Layout.rightMargin: 20
                            spacing: 8

                            TextField {
                                id: ownWords
                                objectName: "ownWords"
                                Layout.fillWidth: true
                                placeholderText: qsTr("Your own words (T)")
                                maximumLength: 80
                                Material.roundedScale: theme.radius
                                onAccepted: {
                                    if (text.trim() !== "") {
                                        backend.say(text.trim())
                                        win.notify(qsTr("Status: %1").arg(text.trim()))
                                    }
                                    text = ""
                                    focus = false
                                }
                            }
                            Chip {
                                objectName: "clearStatus"
                                text: qsTr("Clear")
                                key: "0"
                                enabled: !!win.s.status
                                onClicked: win.say("off")
                            }
                        }

                        Label {
                            Layout.fillWidth: true
                            Layout.leftMargin: 20
                            Layout.rightMargin: 20
                            visible: win.s.status === "custom"
                            text: qsTr("Showing: %1").arg(win.s.statusText || "")
                            color: win.muted
                            elide: Text.ElideRight
                        }

                        // How the status looks.
                        SectionTitle { text: qsTr("look"); Layout.leftMargin: 20; Layout.rightMargin: 20 }

                        Chip {
                            objectName: "flip"
                            Layout.fillWidth: true
                            Layout.leftMargin: 20
                            Layout.rightMargin: 20
                            text: win.s.flipText ? qsTr("⇋  Text flipped") : qsTr("⇋  Flip text")
                            key: "F"
                            on: !!win.s.flipText
                            onClicked: win.flip()
                        }
                        Label {
                            Layout.fillWidth: true
                            Layout.leftMargin: 20
                            Layout.rightMargin: 20
                            text: qsTr("If people in the call see your status backwards, flip it. Your own preview in Discord may look mirrored; that's normal.")
                            wrapMode: Text.Wrap
                            color: win.muted
                            font.pixelSize: 12
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: 20
                            Layout.rightMargin: 20
                            spacing: 8
                            Label { text: qsTr("Size"); Layout.preferredWidth: 60 }
                            Chip { objectName: "smaller"; text: "−"; key: "-"; enabled: (win.s.statusSize || 100) > 50; onClicked: win.resize("smaller") }
                            Label {
                                Layout.preferredWidth: 56
                                horizontalAlignment: Text.AlignHCenter
                                text: (win.s.statusSize || 100) + "%"
                            }
                            Chip { objectName: "bigger"; text: "+"; key: "="; enabled: (win.s.statusSize || 100) < 300; onClicked: win.resize("bigger") }
                            Item { Layout.fillWidth: true }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: 20
                            Layout.rightMargin: 20
                            spacing: 8
                            Label { text: qsTr("Style"); Layout.preferredWidth: 60 }
                            Repeater {
                                model: [
                                    { id: "pill", label: qsTr("Pill") },
                                    { id: "band", label: qsTr("Band") },
                                    { id: "neon", label: qsTr("Neon") }
                                ]
                                delegate: Chip {
                                    required property var modelData
                                    Layout.fillWidth: true
                                    Layout.preferredWidth: 1
                                    text: modelData.label
                                    on: win.s.statusStyle === modelData.id
                                    onClicked: backend.set("statusStyle", modelData.id)
                                }
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: 20
                            Layout.rightMargin: 20
                            spacing: 8
                            Label { text: qsTr("Corner"); Layout.preferredWidth: 60 }
                            Repeater {
                                // Where it lands for the people watching, so the
                                // arrows aren't mirrored with the layout.
                                model: [
                                    { id: "top-left", label: "↖" },
                                    { id: "top-right", label: "↗" },
                                    { id: "bottom-left", label: "↙" },
                                    { id: "bottom-right", label: "↘" }
                                ]
                                delegate: Chip {
                                    required property var modelData
                                    Layout.fillWidth: true
                                    Layout.preferredWidth: 1
                                    text: modelData.label
                                    on: win.s.statusCorner === modelData.id
                                    onClicked: backend.set("statusCorner", modelData.id)
                                }
                            }
                        }

                        // Focus timer.
                        SectionTitle { text: win.focusLeft > 0 ? qsTr("focus · %1").arg(win.clock(win.focusLeft)) : qsTr("focus"); Layout.leftMargin: 20; Layout.rightMargin: 20 }

                        RowLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: 20
                            Layout.rightMargin: 20
                            spacing: 8
                            Repeater {
                                model: [15, 25, 50]
                                delegate: Chip {
                                    required property int modelData
                                    Layout.fillWidth: true
                                    Layout.preferredWidth: 1
                                    text: qsTr("%1 min").arg(modelData)
                                    key: modelData === 25 ? "P" : ""
                                    onClicked: win.focusFor(String(modelData))
                                }
                            }
                            Chip {
                                objectName: "stopFocus"
                                text: qsTr("Stop")
                                enabled: win.focusLeft > 0
                                onClicked: win.focusFor("stop")
                            }
                        }

                        // The camera.
                        SectionTitle { text: qsTr("effect"); Layout.leftMargin: 20; Layout.rightMargin: 20; value: win.s.effect === "blur" ? win.s.blur : undefined }

                        RowLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: 20
                            Layout.rightMargin: 20
                            spacing: 8
                            Chip { objectName: "effectOff"; Layout.fillWidth: true; Layout.preferredWidth: 1; text: qsTr("Off"); key: "1"; on: win.s.effect === "off"; onClicked: win.setEffect("off") }
                            Chip { objectName: "effectBlur"; Layout.fillWidth: true; Layout.preferredWidth: 1; text: qsTr("Blur"); key: "2"; on: win.s.effect === "blur"; onClicked: win.setEffect("blur") }
                            Chip { Layout.fillWidth: true; Layout.preferredWidth: 1; text: qsTr("Picture"); key: "3"; on: win.s.effect === "picture"; enabled: !!win.s.picture; onClicked: win.setEffect("picture") }
                        }

                        Slider {
                            id: blurSlider
                            Layout.fillWidth: true
                            Layout.leftMargin: 14
                            Layout.rightMargin: 14
                            from: 1
                            to: 100
                            stepSize: 1
                            enabled: win.s.effect === "blur"
                            focusPolicy: Qt.NoFocus
                            value: win.s.blur || 25
                            // Sent when it settles, not on every pixel of the drag:
                            // each change is saved to disk.
                            onMoved: blurSend.restart()
                            Timer { id: blurSend; interval: 120; onTriggered: backend.set("blur", Math.round(blurSlider.value)) }
                        }

                        SectionTitle { text: qsTr("camera"); Layout.leftMargin: 20; Layout.rightMargin: 20 }

                        Switch {
                            Layout.leftMargin: 14
                            text: qsTr("Mirror video (M)")
                            checked: !!win.s.mirror
                            focusPolicy: Qt.NoFocus
                            onToggled: backend.set("mirror", checked)
                        }
                        Switch {
                            objectName: "autoAway"
                            Layout.leftMargin: 14
                            text: qsTr("Show “Be right back” when I leave (A)")
                            checked: !!win.s.autoAway
                            focusPolicy: Qt.NoFocus
                            onToggled: backend.set("autoAway", checked)
                        }

                        Item { Layout.preferredHeight: 12 }
                    }
                }
            }
        }

        // The confirmation line: what just changed, then gone.
        Rectangle {
            id: toast
            objectName: "toast"
            property alias text: toastLabel.text
            property bool shown: false
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: shown ? 22 : -height
            width: Math.min(toastLabel.implicitWidth + 36, parent.width - 40)
            height: toastLabel.implicitHeight + 18
            radius: Math.min(6, theme.radius)
            color: Qt.rgba(0, 0, 0, 0.8)
            border.color: theme.accent
            opacity: shown ? 1 : 0
            Behavior on opacity { NumberAnimation { duration: 160 } }
            Behavior on anchors.bottomMargin { NumberAnimation { duration: 160; easing.type: Easing.OutCubic } }

            Label {
                id: toastLabel
                anchors.centerIn: parent
                width: Math.min(implicitWidth, toast.parent.width - 76)
                elide: Text.ElideRight
                color: "white"
            }
            Timer { id: toastTimer; interval: 2400; onTriggered: toast.shown = false }
        }
    }

    Popup {
        id: help
        objectName: "help"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: 24
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.color8 || theme.foreground
            radius: theme.radius
        }

        GridLayout {
            columns: 2
            columnSpacing: 24
            rowSpacing: 6
            // A popup is not an Item and doesn't inherit the window's
            // mirroring, so its content opts in.
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Repeater {
                model: [
                    { keys: "B", action: qsTr("Be right back, or back") },
                    { keys: "T", action: qsTr("Type your own status") },
                    { keys: "0", action: qsTr("Clear the status") },
                    { keys: "F", action: qsTr("Flip the status text") },
                    { keys: "= / -", action: qsTr("Status text bigger or smaller") },
                    { keys: "P", action: qsTr("Focus for 25 minutes, or stop") },
                    { keys: "1 2 3", action: qsTr("No effect, blur, picture") },
                    { keys: "Space", action: qsTr("Turn the effect off or back on") },
                    { keys: "[ / ]", action: qsTr("Less or more blur") },
                    { keys: "M", action: qsTr("Mirror the video") },
                    { keys: "A", action: qsTr("Away card when you leave") },
                    { keys: "S", action: qsTr("Start the engine") },
                    { keys: "?", action: qsTr("Show or hide the shortcuts") },
                    { keys: "Q", action: qsTr("Quit the window (calls keep their camera)") }
                ]
                delegate: RowLayout {
                    required property var modelData
                    Layout.columnSpan: 2
                    spacing: 24

                    Label {
                        Layout.preferredWidth: 64
                        text: modelData.keys
                        color: theme.accent
                        font.bold: true
                    }
                    Label { text: modelData.action }
                }
            }
        }
    }
}
