import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Dialogs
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
    readonly property bool typing: ownWords.activeFocus || newTask.activeFocus
    // The to-do list, and the task a running focus countdown is for.
    readonly property var todos: win.s.todos || []
    readonly property int todosDone: todos.filter(function(t) { return t.done }).length
    function isCurrent(t) { return win.focusLeft > 0 && !t.done && t.text === win.s.focusTask }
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
    function restart() {
        backend.restartEngine()
        win.notify(qsTr("Restarting Halo…"))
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
    function isLoop(path) {
        return /\.(mp4|webm|mov|mkv|m4v|avi|gif)$/i.test(path || "")
    }
    function useBackground(slot) {
        backend.set("background", slot + 1)
        notify(isLoop((s.backgrounds || [])[slot]) ? qsTr("Video loop %1 behind you").arg(slot + 1)
                                                   : qsTr("Background %1 behind you").arg(slot + 1))
    }
    function setLayout(name) {
        backend.set("layout", name)
        notify(name === "camera" ? qsTr("Camera only")
             : name === "bubble" ? qsTr("Screen with you in a bubble")
             : name === "side" ? qsTr("Screen beside you")
             : name === "stage" ? qsTr("Screen behind you")
             : qsTr("Screen only, camera off"))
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
    Shortcut { sequence: "R"; enabled: !win.typing && !backend.starting; onActivated: win.restart() }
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
    Shortcut { sequence: "D"; enabled: !win.typing && win.live; onActivated: win.setLayout(win.s.layout && win.s.layout !== "camera" ? "camera" : "bubble") }
    Shortcut { sequence: "G"; enabled: !win.typing && win.live; onActivated: { backend.set("background", "next"); win.notify(qsTr("Next background")) } }
    Shortcut { sequence: "T"; enabled: !win.typing && win.live; onActivated: ownWords.forceActiveFocus() }
    Shortcut { sequence: "N"; enabled: !win.typing && win.live; onActivated: newTask.forceActiveFocus() }
    Shortcut { sequence: "Escape"; enabled: win.typing; onActivated: { ownWords.focus = false; newTask.focus = false } }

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
                               : win.st.camera === "live" || win.st.screen === "live" ? (theme.colors.green || "#98c379")
                               : win.st.camera === "busy" || win.st.camera === "stalled" ? (theme.colors.yellow || "#e5c07b")
                               : win.muted
                            text: !win.live ? qsTr("engine off")
                                : win.st.level === "away" ? qsTr("away card showing")
                                : win.st.screen === "live" ? qsTr("screen shared · %1 fps").arg(win.st.fps || 0)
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
                        Chip {
                            objectName: "restartEngine"
                            text: backend.starting && win.live ? qsTr("Restarting…") : qsTr("Restart")
                            enabled: !backend.starting
                            onClicked: win.restart()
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

                        // The to-do list, shown on the camera as a card.
                        SectionTitle {
                            text: win.todos.length ? qsTr("to do · %1/%2").arg(win.todosDone).arg(win.todos.length) : qsTr("to do")
                            Layout.leftMargin: 20
                            Layout.rightMargin: 20
                        }

                        Repeater {
                            model: win.todos
                            delegate: RowLayout {
                                id: taskRow
                                required property var modelData
                                required property int index
                                objectName: "task_" + index
                                Layout.fillWidth: true
                                Layout.leftMargin: 14
                                Layout.rightMargin: 20
                                spacing: 4
                                CheckBox {
                                    checked: !!taskRow.modelData.done
                                    focusPolicy: Qt.NoFocus
                                    onToggled: backend.set("todoToggle", taskRow.index + 1)
                                }
                                Label {
                                    Layout.fillWidth: true
                                    text: (win.isCurrent(taskRow.modelData) ? "▸ " : "") + taskRow.modelData.text
                                    textFormat: Text.PlainText
                                    elide: Text.ElideRight
                                    font.strikeout: !!taskRow.modelData.done
                                    font.bold: win.isCurrent(taskRow.modelData)
                                    color: taskRow.modelData.done ? win.muted : (win.isCurrent(taskRow.modelData) ? theme.accent : theme.foreground)
                                    MouseArea {
                                        anchors.fill: parent
                                        onClicked: backend.set("todoToggle", taskRow.index + 1)
                                    }
                                }
                                Chip {
                                    text: "↑"
                                    visible: taskRow.index > 0
                                    onClicked: backend.set("todoTop", taskRow.index + 1)
                                }
                                Chip {
                                    text: "✕"
                                    onClicked: backend.set("todoRemove", taskRow.index + 1)
                                }
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: 20
                            Layout.rightMargin: 20
                            spacing: 8
                            TextField {
                                id: newTask
                                objectName: "newTask"
                                Layout.fillWidth: true
                                enabled: win.todos.length < 12
                                placeholderText: win.todos.length < 12 ? qsTr("Add a task (N)") : qsTr("The list is full")
                                maximumLength: 80
                                Material.roundedScale: theme.radius
                                // Stays in the field, for the next task;
                                // Escape leaves it.
                                onAccepted: {
                                    if (text.trim() !== "")
                                        backend.set("todoAdd", text.trim())
                                    text = ""
                                }
                            }
                            Chip {
                                objectName: "clearDone"
                                text: qsTr("Clear done")
                                enabled: win.todosDone > 0
                                onClicked: backend.set("todoClear", "done")
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: 14
                            Layout.rightMargin: 20
                            spacing: 8
                            Switch {
                                objectName: "todoShow"
                                text: qsTr("On the camera")
                                checked: win.s.todoShow !== false
                                focusPolicy: Qt.NoFocus
                                onToggled: backend.set("todo", checked)
                            }
                            Item { Layout.fillWidth: true }
                            Repeater {
                                // As the people watching see it, like the status corner.
                                model: [
                                    { id: "top-left", label: "↖" },
                                    { id: "top-right", label: "↗" },
                                    { id: "bottom-left", label: "↙" },
                                    { id: "bottom-right", label: "↘" }
                                ]
                                delegate: Chip {
                                    required property var modelData
                                    text: modelData.label
                                    enabled: win.s.todoShow !== false
                                    on: (win.s.todoCorner || "top-left") === modelData.id
                                    onClicked: backend.set("todoCorner", modelData.id)
                                }
                            }
                        }

                        // What's playing, as the status when none is chosen.
                        SectionTitle { text: qsTr("music"); Layout.leftMargin: 20; Layout.rightMargin: 20 }

                        RowLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: 20
                            Layout.rightMargin: 20
                            spacing: 8
                            Repeater {
                                model: [
                                    { id: "off", label: qsTr("Off") },
                                    { id: "card", label: qsTr("Card") },
                                    { id: "track", label: qsTr("As status") },
                                    { id: "generic", label: qsTr("Just “music”") }
                                ]
                                delegate: Chip {
                                    required property var modelData
                                    objectName: "music_" + modelData.id
                                    Layout.fillWidth: true
                                    Layout.preferredWidth: 1
                                    text: modelData.label
                                    on: (win.s.music || "off") === modelData.id
                                    onClicked: backend.set("music", modelData.id)
                                }
                            }
                        }
                        Label {
                            Layout.fillWidth: true
                            Layout.leftMargin: 20
                            Layout.rightMargin: 20
                            text: (win.s.music || "off") === "off"
                                  ? qsTr("Shows what Spotify or another music app plays: a card with the cover, or as your status when you have none.")
                                  : win.st.music ? qsTr("On camera: %1").arg(win.st.music)
                                  : qsTr("Nothing playing")
                            color: win.muted
                            wrapMode: Text.Wrap
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: 20
                            Layout.rightMargin: 20
                            spacing: 8
                            visible: win.s.music === "card"
                            Label { text: qsTr("Layout"); Layout.preferredWidth: 60 }
                            Repeater {
                                model: [
                                    { id: "row", label: qsTr("Row") },
                                    { id: "column", label: qsTr("Column") }
                                ]
                                delegate: Chip {
                                    required property var modelData
                                    objectName: "musicCard_" + modelData.id
                                    Layout.fillWidth: true
                                    Layout.preferredWidth: 1
                                    text: modelData.label
                                    on: (win.s.musicCard || "row") === modelData.id
                                    onClicked: backend.set("musicCard", modelData.id)
                                }
                            }
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: 20
                            Layout.rightMargin: 20
                            spacing: 8
                            visible: win.s.music === "card"
                            Label { text: qsTr("Size"); Layout.preferredWidth: 60 }
                            Repeater {
                                model: [
                                    { id: 75, label: "S" },
                                    { id: 100, label: "M" },
                                    { id: 130, label: "L" }
                                ]
                                delegate: Chip {
                                    required property var modelData
                                    Layout.fillWidth: true
                                    Layout.preferredWidth: 1
                                    text: modelData.label
                                    on: (win.s.musicSize || 100) === modelData.id
                                    onClicked: backend.set("musicSize", modelData.id)
                                }
                            }
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: 20
                            Layout.rightMargin: 20
                            spacing: 8
                            visible: win.s.music === "card"
                            Label { text: qsTr("Corner"); Layout.preferredWidth: 60 }
                            Repeater {
                                model: [
                                    { id: "top-left", label: "↖" },
                                    { id: "top-right", label: "↗" },
                                    { id: "bottom-left", label: "↙" },
                                    { id: "bottom-right", label: "↘" }
                                ]
                                delegate: Chip {
                                    required property var modelData
                                    objectName: "musicCorner_" + modelData.id
                                    Layout.fillWidth: true
                                    Layout.preferredWidth: 1
                                    text: modelData.label
                                    on: (win.s.musicCorner || "top-left") === modelData.id
                                    onClicked: backend.set("musicCorner", modelData.id)
                                }
                            }
                        }
                        Switch {
                            objectName: "musicPause"
                            Layout.leftMargin: 14
                            text: qsTr("Pause music during calls")
                            checked: !!win.s.musicPause
                            focusPolicy: Qt.NoFocus
                            onToggled: backend.set("musicPause", checked)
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

                        // The cutout around you.
                        Repeater {
                            model: [
                                { key: "edgeTightness", label: qsTr("Edge"), from: -50, to: 50, base: 0,
                                  hint: qsTr("Left lets more of your outline in, right trims the room off it") },
                                { key: "steadiness", label: qsTr("Steadiness"), from: 0, to: 100, base: 50,
                                  hint: qsTr("Left follows fast moves, right keeps the edge calm") },
                                { key: "dimBackground", label: qsTr("Dim behind"), from: 0, to: 100, base: 0,
                                  hint: qsTr("Darkens the background so you stand out") }
                            ]
                            delegate: RowLayout {
                                id: cutRow
                                required property var modelData
                                objectName: "cutout_" + modelData.key
                                Layout.fillWidth: true
                                Layout.leftMargin: 20
                                Layout.rightMargin: 20
                                spacing: 6
                                enabled: win.s.effect !== "off"
                                Label { text: cutRow.modelData.label; Layout.preferredWidth: 84 }
                                Slider {
                                    id: cutSlider
                                    Layout.fillWidth: true
                                    from: cutRow.modelData.from
                                    to: cutRow.modelData.to
                                    stepSize: 1
                                    focusPolicy: Qt.NoFocus
                                    value: win.s[cutRow.modelData.key] === undefined ? cutRow.modelData.base : win.s[cutRow.modelData.key]
                                    onMoved: cutSend.restart()
                                    hoverEnabled: true
                                    ToolTip.visible: hovered
                                    ToolTip.delay: 600
                                    ToolTip.text: cutRow.modelData.hint
                                    Timer { id: cutSend; interval: 80; onTriggered: backend.set(cutRow.modelData.key, Math.round(cutSlider.value)) }
                                }
                                Label {
                                    Layout.preferredWidth: 34
                                    horizontalAlignment: Text.AlignRight
                                    text: Math.round(cutSlider.value)
                                    color: Math.round(cutSlider.value) === cutRow.modelData.base ? win.muted : theme.foreground
                                    MouseArea {
                                        anchors.fill: parent
                                        onDoubleClicked: backend.set(cutRow.modelData.key, "reset")
                                    }
                                }
                            }
                        }

                        // Six backgrounds: pictures or video loops.
                        SectionTitle { text: qsTr("backgrounds"); Layout.leftMargin: 20; Layout.rightMargin: 20 }

                        GridLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: 20
                            Layout.rightMargin: 20
                            columns: 3
                            columnSpacing: 8
                            rowSpacing: 8

                            Repeater {
                                model: 6
                                delegate: Rectangle {
                                    id: tile
                                    required property int index
                                    readonly property string path: (win.s.backgrounds || [])[index] || ""
                                    readonly property bool inUse: win.s.effect === "picture" && win.s.background === index
                                    objectName: "background_" + (index + 1)
                                    Layout.fillWidth: true
                                    Layout.preferredWidth: 1
                                    Layout.preferredHeight: width * 9 / 16
                                    radius: Math.min(6, theme.radius)
                                    color: Qt.darker(win.panel, theme.light ? 1.06 : 1.3)
                                    border.width: inUse ? 2 : 1
                                    border.color: inUse ? theme.accent : (hover.containsMouse ? win.muted : "transparent")

                                    Image {
                                        anchors.fill: parent
                                        anchors.margins: tile.border.width
                                        visible: tile.path !== ""
                                        source: backend.thumbUrl(tile.path)
                                        fillMode: Image.PreserveAspectCrop
                                        asynchronous: true
                                        sourceSize.width: 320
                                    }
                                    Label {
                                        anchors.centerIn: parent
                                        visible: tile.path === ""
                                        text: qsTr("+ Add")
                                        color: win.muted
                                    }
                                    Label {
                                        anchors.left: parent.left
                                        anchors.top: parent.top
                                        anchors.margins: 5
                                        text: tile.index + 1
                                        color: "white"
                                        font.pixelSize: 11
                                        font.bold: true
                                        style: Text.Outline
                                        styleColor: Qt.rgba(0, 0, 0, 0.6)
                                    }
                                    Rectangle {
                                        anchors.left: parent.left
                                        anchors.bottom: parent.bottom
                                        anchors.margins: 5
                                        visible: win.isLoop(tile.path)
                                        width: loopLabel.implicitWidth + 10
                                        height: loopLabel.implicitHeight + 4
                                        radius: height / 2
                                        color: Qt.rgba(0, 0, 0, 0.6)
                                        Label { id: loopLabel; anchors.centerIn: parent; text: qsTr("▶ loop"); color: "white"; font.pixelSize: 10 }
                                    }
                                    MouseArea {
                                        id: hover
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: {
                                            if (tile.path === "") {
                                                picker.slot = tile.index + 1
                                                picker.open()
                                            } else {
                                                win.useBackground(tile.index)
                                            }
                                        }
                                    }
                                    // A file dropped from the file manager fills (or replaces) this slot.
                                    DropArea {
                                        id: drop
                                        anchors.fill: parent
                                        keys: ["text/uri-list"]
                                        onDropped: (event) => {
                                            if (event.hasUrls && event.urls.length > 0) {
                                                backend.addBackground(tile.index + 1, event.urls[0].toString())
                                                win.notify(qsTr("Adding background %1…").arg(tile.index + 1))
                                                event.acceptProposedAction()
                                            }
                                        }
                                    }
                                    Rectangle {
                                        anchors.fill: parent
                                        visible: drop.containsDrag
                                        radius: tile.radius
                                        color: Qt.rgba(0, 0, 0, 0.55)
                                        border.width: 2
                                        border.color: theme.accent
                                        Label { anchors.centerIn: parent; text: qsTr("Drop here"); color: "white" }
                                    }
                                    readonly property bool hovered: hover.containsMouse || clearArea.containsMouse || replaceArea.containsMouse
                                    // Puts another picture or loop in this slot.
                                    Rectangle {
                                        objectName: "replaceBackground_" + (tile.index + 1)
                                        anchors.right: clearButton.left
                                        anchors.top: parent.top
                                        anchors.margins: 4
                                        anchors.rightMargin: 4
                                        width: 20
                                        height: 20
                                        radius: 10
                                        visible: tile.path !== "" && tile.hovered
                                        color: Qt.rgba(0, 0, 0, replaceArea.containsMouse ? 0.85 : 0.6)
                                        Label { anchors.centerIn: parent; text: "⟳"; color: "white"; font.pixelSize: 12 }
                                        ToolTip.visible: replaceArea.containsMouse
                                        ToolTip.text: qsTr("Replace with a picture or video loop")
                                        MouseArea {
                                            id: replaceArea
                                            anchors.fill: parent
                                            hoverEnabled: true
                                            onClicked: {
                                                picker.slot = tile.index + 1
                                                picker.open()
                                            }
                                        }
                                    }
                                    // Empties the slot; above the tile's own click.
                                    Rectangle {
                                        id: clearButton
                                        objectName: "clearBackground_" + (tile.index + 1)
                                        anchors.right: parent.right
                                        anchors.top: parent.top
                                        anchors.margins: 4
                                        width: 20
                                        height: 20
                                        radius: 10
                                        visible: tile.path !== "" && tile.hovered
                                        ToolTip.visible: clearArea.containsMouse
                                        ToolTip.text: qsTr("Remove")
                                        color: Qt.rgba(0, 0, 0, clearArea.containsMouse ? 0.85 : 0.6)
                                        Label { anchors.centerIn: parent; text: "×"; color: "white" }
                                        MouseArea {
                                            id: clearArea
                                            anchors.fill: parent
                                            hoverEnabled: true
                                            onClicked: {
                                                backend.clearBackground(tile.index + 1)
                                                win.notify(qsTr("Background %1 removed").arg(tile.index + 1))
                                            }
                                        }
                                    }
                                }
                            }
                        }

                        Label {
                            Layout.fillWidth: true
                            Layout.leftMargin: 20
                            Layout.rightMargin: 20
                            text: (win.s.backgrounds || []).length === 0 ? qsTr("Making your starter backgrounds…")
                                : qsTr("Click a tile to put it behind you. To add your own, drop a picture or video loop (mp4, webm, mov, gif) on a tile, or hover one and press ⟳. G steps through them.")
                            wrapMode: Text.Wrap
                            color: win.muted
                            font.pixelSize: 12
                        }

                        // A shared screen in the picture.
                        SectionTitle { text: qsTr("screen"); Layout.leftMargin: 20; Layout.rightMargin: 20 }

                        GridLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: 20
                            Layout.rightMargin: 20
                            columns: 2
                            columnSpacing: 8
                            rowSpacing: 8
                            Repeater {
                                model: [
                                    { id: "camera", label: qsTr("Camera only") },
                                    { id: "bubble", label: qsTr("Screen + me") },
                                    { id: "side", label: qsTr("Side by side") },
                                    { id: "stage", label: qsTr("Behind me") },
                                    { id: "screen", label: qsTr("Screen only") }
                                ]
                                delegate: Chip {
                                    required property var modelData
                                    objectName: "layout_" + modelData.id
                                    Layout.fillWidth: true
                                    Layout.preferredWidth: 1
                                    text: modelData.label
                                    key: modelData.id === "bubble" ? "D" : ""
                                    on: (win.s.layout || "camera") === modelData.id
                                    onClicked: win.setLayout(modelData.id)
                                }
                            }
                        }

                        Label {
                            objectName: "screenState"
                            Layout.fillWidth: true
                            Layout.leftMargin: 20
                            Layout.rightMargin: 20
                            visible: text !== ""
                            text: win.st.screen === "picking" ? qsTr("Pick a monitor or window in the desktop's picker.")
                                : win.st.screen === "ended" ? qsTr("The shared window or monitor went away, so the call sees your camera again.")
                                : win.st.screen === "failed" ? qsTr("Couldn't share the screen: %1").arg(win.st.screenDetail || "")
                                : win.st.screen === "live" ? qsTr("Sharing. Only the monitor or window you picked is shown.")
                                : ""
                            color: win.st.screen === "failed" ? (theme.colors.red || "#e06c75") : win.muted
                            wrapMode: Text.Wrap
                            font.pixelSize: 12
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: 20
                            Layout.rightMargin: 20
                            spacing: 8
                            visible: win.s.layout === "stage"
                            Label { text: qsTr("Screen"); Layout.preferredWidth: 60 }
                            Repeater {
                                model: [
                                    { id: "left", label: qsTr("← Left") },
                                    { id: "right", label: qsTr("Right →") }
                                ]
                                delegate: Chip {
                                    required property var modelData
                                    objectName: "stageSide_" + modelData.id
                                    Layout.fillWidth: true
                                    Layout.preferredWidth: 1
                                    text: modelData.label
                                    on: (win.s.stageSide || "right") === modelData.id
                                    onClicked: {
                                        backend.set("stageSide", modelData.id)
                                        win.notify(modelData.id === "left" ? qsTr("Screen on your left") : qsTr("Screen on your right"))
                                    }
                                }
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: 20
                            Layout.rightMargin: 20
                            spacing: 8
                            enabled: win.s.layout === "bubble"
                            Label { text: qsTr("Bubble"); Layout.preferredWidth: 60 }
                            Repeater {
                                model: [
                                    { id: "small", size: 22, label: qsTr("S") },
                                    { id: "medium", size: 30, label: qsTr("M") },
                                    { id: "large", size: 40, label: qsTr("L") }
                                ]
                                delegate: Chip {
                                    required property var modelData
                                    Layout.fillWidth: true
                                    Layout.preferredWidth: 1
                                    text: modelData.label
                                    on: (win.s.bubbleSize || 30) === modelData.size
                                    onClicked: backend.set("bubbleSize", modelData.id)
                                }
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: 20
                            Layout.rightMargin: 20
                            spacing: 8
                            enabled: win.s.layout === "bubble"
                            Label { text: qsTr("Corner"); Layout.preferredWidth: 60 }
                            Repeater {
                                // As the people watching see it, like the status corner.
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
                                    on: win.s.bubbleCorner === modelData.id
                                    onClicked: backend.set("bubbleCorner", modelData.id)
                                }
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: 14
                            Layout.rightMargin: 20
                            spacing: 8
                            Switch {
                                objectName: "pointer"
                                text: qsTr("Show the pointer")
                                checked: win.s.pointer !== false
                                focusPolicy: Qt.NoFocus
                                onToggled: backend.set("pointer", checked)
                            }
                            Item { Layout.fillWidth: true }
                            Chip {
                                objectName: "pickScreen"
                                text: qsTr("Pick another…")
                                onClicked: backend.screen("pick")
                            }
                        }

                        SectionTitle { text: qsTr("camera"); Layout.leftMargin: 20; Layout.rightMargin: 20 }

                        GridLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: 20
                            Layout.rightMargin: 20
                            columns: 3
                            columnSpacing: 8
                            rowSpacing: 8
                            Repeater {
                                model: [
                                    { id: "natural", label: qsTr("Natural") },
                                    { id: "warm", label: qsTr("Warm") },
                                    { id: "cool", label: qsTr("Cool") },
                                    { id: "studio", label: qsTr("Studio") },
                                    { id: "lowlight", label: qsTr("Low light") },
                                    { id: "vivid", label: qsTr("Vivid") }
                                ]
                                delegate: Chip {
                                    required property var modelData
                                    objectName: "preset_look_" + modelData.id
                                    Layout.fillWidth: true
                                    Layout.preferredWidth: 1
                                    text: modelData.label
                                    on: win.s.preset === modelData.id
                                    onClicked: {
                                        backend.set("preset", modelData.id)
                                        win.notify(qsTr("Look: %1").arg(modelData.label))
                                    }
                                }
                            }
                        }

                        Switch {
                            objectName: "autoLight"
                            Layout.leftMargin: 14
                            text: qsTr("Auto light: keep my face evenly lit")
                            checked: !!win.s.autoLight
                            focusPolicy: Qt.NoFocus
                            onToggled: backend.set("autoLight", checked)
                        }

                        Switch {
                            objectName: "centerStage"
                            Layout.leftMargin: 14
                            text: qsTr("Center Stage: the picture follows me")
                            checked: !!win.s.centerStage
                            focusPolicy: Qt.NoFocus
                            onToggled: backend.set("centerStage", checked)
                        }

                        // The picture, tuned in software: the Mac's camera has
                        // no controls of its own.
                        Repeater {
                            model: [
                                { key: "brightness", label: qsTr("Brightness"), from: -100 },
                                { key: "contrast", label: qsTr("Contrast"), from: -100 },
                                { key: "saturation", label: qsTr("Colour"), from: -100 },
                                { key: "warmth", label: qsTr("Warmth"), from: -100 },
                                { key: "shadows", label: qsTr("Shadows"), from: 0 },
                                { key: "sharpness", label: qsTr("Sharpness"), from: 0 },
                                { key: "denoise", label: qsTr("Noise"), from: 0 },
                                { key: "studioLight", label: qsTr("Studio light"), from: 0 }
                            ]
                            delegate: RowLayout {
                                id: tuneRow
                                required property var modelData
                                objectName: "tune_" + modelData.key
                                Layout.fillWidth: true
                                Layout.leftMargin: 20
                                Layout.rightMargin: 20
                                spacing: 6
                                Label { text: tuneRow.modelData.label; Layout.preferredWidth: 84 }
                                Slider {
                                    id: tuneSlider
                                    Layout.fillWidth: true
                                    from: tuneRow.modelData.from
                                    to: tuneRow.modelData.to === undefined ? 100 : tuneRow.modelData.to
                                    stepSize: 1
                                    focusPolicy: Qt.NoFocus
                                    value: win.s[tuneRow.modelData.key] === undefined ? (tuneRow.modelData.base || 0) : win.s[tuneRow.modelData.key]
                                    onMoved: tuneSend.restart()
                                    Timer { id: tuneSend; interval: 80; onTriggered: backend.set(tuneRow.modelData.key, Math.round(tuneSlider.value)) }
                                }
                                Label {
                                    Layout.preferredWidth: 34
                                    horizontalAlignment: Text.AlignRight
                                    text: Math.round(tuneSlider.value)
                                    color: Math.round(tuneSlider.value) === (tuneRow.modelData.base || 0) ? win.muted : theme.foreground
                                    MouseArea {
                                        anchors.fill: parent
                                        // Double-click the number: back to 0.
                                        onDoubleClicked: backend.set(tuneRow.modelData.key, "reset")
                                    }
                                }
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: 20
                            Layout.rightMargin: 20
                            spacing: 8
                            Label { text: qsTr("Flicker"); Layout.preferredWidth: 84 }
                            Repeater {
                                model: [
                                    { id: "off", label: qsTr("Off") },
                                    { id: "50", label: "50 Hz" },
                                    { id: "60", label: "60 Hz" }
                                ]
                                delegate: Chip {
                                    required property var modelData
                                    objectName: "flicker_" + modelData.id
                                    Layout.fillWidth: true
                                    Layout.preferredWidth: 1
                                    text: modelData.label
                                    on: (win.s.flicker || "off") === modelData.id
                                    onClicked: {
                                        backend.set("flicker", modelData.id)
                                        win.notify(modelData.id === "off" ? qsTr("Anti-flicker off")
                                                   : qsTr("Anti-flicker for %1 Hz lights").arg(modelData.id))
                                    }
                                }
                            }
                        }
                        Label {
                            Layout.fillWidth: true
                            Layout.leftMargin: 20
                            Layout.rightMargin: 20
                            text: qsTr("If lights pulse or band in the picture, match your mains: 50 Hz in Europe, Africa and most of Asia, 60 Hz in the Americas.")
                            wrapMode: Text.Wrap
                            color: win.muted
                            font.pixelSize: 12
                        }
                        Chip {
                            objectName: "resetTuning"
                            Layout.leftMargin: 20
                            text: qsTr("Reset picture")
                            enabled: win.s.preset !== "natural"
                            onClicked: {
                                backend.set("tuning", "reset")
                                win.notify(qsTr("Picture back to how the camera sees it"))
                            }
                        }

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

    FileDialog {
        id: picker
        property int slot: 1
        title: qsTr("A picture or video loop for background %1").arg(slot)
        nameFilters: [qsTr("Pictures and videos (%1)").arg("*.jpg *.jpeg *.png *.webp *.bmp *.mp4 *.webm *.mov *.mkv *.m4v *.gif"),
                      qsTr("All files (*)")]
        onAccepted: {
            backend.addBackground(slot, selectedFile.toString())
            win.notify(qsTr("Adding background %1…").arg(slot))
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
                    { keys: "N", action: qsTr("Add a task") },
                    { keys: "0", action: qsTr("Clear the status") },
                    { keys: "F", action: qsTr("Flip the status text") },
                    { keys: "= / -", action: qsTr("Status text bigger or smaller") },
                    { keys: "P", action: qsTr("Focus for 25 minutes, or stop") },
                    { keys: "1 2 3", action: qsTr("No effect, blur, picture") },
                    { keys: "Space", action: qsTr("Turn the effect off or back on") },
                    { keys: "[ / ]", action: qsTr("Less or more blur") },
                    { keys: "G", action: qsTr("Next background") },
                    { keys: "M", action: qsTr("Mirror the video") },
                    { keys: "D", action: qsTr("Share your screen with you in a bubble, or stop") },
                    { keys: "A", action: qsTr("Away card when you leave") },
                    { keys: "S", action: qsTr("Start the engine") },
                    { keys: "R", action: qsTr("Restart the engine, to open everything afresh") },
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
