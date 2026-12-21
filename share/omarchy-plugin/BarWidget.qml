import QtQuick
import Quickshell.Io
import qs.Ui
import qs.Commons
import qs.Commons as Commons

// Halo's camera in the bar. `halo watch` stays running and prints a line of
// JSON only when something shown here changes, so an idle bar wakes for
// nothing; the one timer counts down a focus session while it runs.
BarWidget {
  id: root
  moduleName: "mael.halo"
  implicitWidth: button.implicitWidth
  implicitHeight: button.implicitHeight

  // From `halo watch`; see cli::barSummary.
  property var cam: ({ running: false })
  property real now: Date.now()
  property bool popupOpen: false
  function close() { popupOpen = false }

  readonly property bool running: !!cam.running
  readonly property bool live: running && !!cam.live
  readonly property real focusEndsAt: running ? Number(cam.focusEndsAt || 0) : 0
  readonly property bool focusing: focusEndsAt > now
  readonly property string effect: running ? String(cam.effect || "off") : "off"
  readonly property string statusId: running ? String(cam.status || "") : ""
  readonly property string statusTitle: running ? String(cam.statusTitle || "") : ""
  readonly property var todos: running && Array.isArray(cam.todos) ? cam.todos.slice(0, 12) : []
  readonly property int currentTodo: running && focusing ? Number(cam.currentTodo === undefined ? -1 : cam.currentTodo) : -1
  readonly property string currentTask: currentTodo >= 0 && currentTodo < todos.length ? String(todos[currentTodo].text || "") : ""
  readonly property string nextTask: {
    for (var i = 0; i < todos.length; i++) if (!todos[i].done) return String(todos[i].text || "")
    return ""
  }
  readonly property int doneCount: todos.filter(function(t) { return !!t.done }).length
  readonly property string watchers: {
    var names = running && Array.isArray(cam.readers) ? cam.readers : []
    return names.map(function(n) { return String(n) }).join(", ")
  }

  function countdown(ms) {
    var s = Math.max(0, Math.ceil(ms / 1000))
    var h = Math.floor(s / 3600), m = Math.floor(s / 60) % 60, r = s % 60
    var mm = h > 0 && m < 10 ? "0" + m : String(m)
    return (h > 0 ? h + ":" : "") + mm + ":" + (r < 10 ? "0" + r : r)
  }

  // Only fixed commands and numbers are run through the shell: nothing
  // from the engine or typed by the user goes into them.
  function halo(args) { if (root.bar) root.bar.run("halo " + args) }
  // A typed task goes as its own argument, never through a shell.
  function addTask(text) {
    var t = String(text || "").trim()
    if (t === "" || adder.running) return
    adder.command = ["halo", "todo", "add", t.slice(0, 80)]
    adder.running = true
  }
  Process { id: adder }

  Commons.Translations { id: strings; directory: Qt.resolvedUrl("i18n") }

  Process {
    id: watcher
    running: true
    command: ["halo", "watch"]
    stdout: SplitParser {
      onRead: function(line) {
        if (line.length > 16384) return
        try {
          var next = JSON.parse(line)
          if (next && typeof next === "object") root.cam = next
        } catch (e) {}
      }
    }
    // Halo missing, or replaced while installing: look again in a while.
    onExited: { root.cam = { running: false }; retry.restart() }
  }
  Timer { id: retry; interval: 5000; onTriggered: watcher.running = true }

  Timer {
    running: root.focusing
    interval: 1000
    repeat: true
    triggeredOnStart: true
    onTriggered: root.now = Date.now()
  }
  onFocusEndsAtChanged: now = Date.now()

  WidgetButton {
    id: button
    anchors.fill: parent
    bar: root.bar
    text: (!root.running ? "󰯛" : root.live ? "󰕧" : "󰯜")
          + (root.focusing && !(root.bar && root.bar.vertical) ? " " + root.countdown(root.focusEndsAt - root.now) : "")
    active: root.live
    dimmed: !root.running
    tooltipText: !root.running ? strings.t("off")
               : (root.live ? strings.t("watching").arg(root.watchers) : strings.t("idle"))
                 + (root.statusTitle ? "\n" + root.statusTitle : "")
                 + (root.currentTask ? "\n" + strings.t("todo.now").arg(root.currentTask) : "")
                 + "\n" + strings.t("hint")
    onPressed: function(mouseButton) {
      if (mouseButton === Qt.RightButton) root.halo("toggle")
      else if (mouseButton === Qt.MiddleButton) root.halo("open")
      else root.popupOpen = !root.popupOpen
    }
  }

  PopupCard {
    id: popup
    anchorItem: root
    bar: root.bar
    owner: root
    open: root.popupOpen
    contentWidth: popup.fittedContentWidth(Style.space(300))
    contentHeight: popup.fittedContentHeight(column.implicitHeight)

    Column {
      id: column
      width: parent.width
      spacing: Style.space(8)

      Text {
        width: parent.width
        textFormat: Text.PlainText
        text: !root.running ? strings.t("off")
            : root.live ? strings.t("watching").arg(root.watchers) : strings.t("idle")
        color: Commons.Color.popups.text
        font.family: Style.font.family
        font.pixelSize: Style.font.subtitle
        font.bold: true
        wrapMode: Text.Wrap
      }
      Text {
        width: parent.width
        visible: text !== ""
        textFormat: Text.PlainText
        text: !root.running ? strings.t("offFix")
            : [root.cam.safeMode ? strings.t("safe") : "",
               root.statusTitle,
               root.focusing ? strings.t("focus.left").arg(root.countdown(root.focusEndsAt - root.now)) : "",
               root.cam.screen ? strings.t("screen") : ""].filter(function(s) { return s !== "" }).join("\n")
        color: Qt.darker(Commons.Color.popups.text, 1.3)
        font.family: Style.font.family
        font.pixelSize: Style.font.body
        wrapMode: Text.Wrap
      }

      Column {
        width: parent.width
        spacing: Style.space(8)
        visible: root.running

        PanelSeparator { foreground: Commons.Color.popups.text }

        ButtonGroup {
          value: root.effect
          foreground: Commons.Color.popups.text
          options: [
            { value: "off", label: strings.t("effect.off") },
            { value: "blur", label: strings.t("effect.blur") },
            { value: "picture", label: strings.t("effect.picture") }
          ]
          onChanged: function(v) {
            if (v === "off" || v === "blur" || v === "picture") root.halo("set effect " + v)
          }
        }

        Column {
          width: parent.width
          PopupMenuRow {
            text: strings.t("status.brb")
            checked: root.statusId === "brb"
            onTriggered: root.halo(checked ? "say off" : "say brb")
          }
          PopupMenuRow {
            text: strings.t("status.deepwork")
            checked: root.statusId === "deepwork"
            onTriggered: root.halo(checked ? "say off" : "say deepwork")
          }
          PopupMenuRow {
            text: strings.t("status.meeting")
            checked: root.statusId === "meeting"
            onTriggered: root.halo(checked ? "say off" : "say meeting")
          }
          PopupMenuRow {
            text: strings.t("status.none")
            checked: root.statusId === ""
            onTriggered: root.halo("say off")
          }
          PopupMenuRow {
            text: root.focusing ? strings.t("focus.stop")
                : root.nextTask ? strings.t("focus.startOn").arg(root.nextTask) : strings.t("focus.start")
            onTriggered: root.halo(root.focusing ? "focus stop" : "focus 25")
          }
        }

        PanelSeparator { foreground: Commons.Color.popups.text }

        Text {
          width: parent.width
          textFormat: Text.PlainText
          text: root.todos.length ? strings.t("todo.title").arg(root.doneCount).arg(root.todos.length) : strings.t("todo.empty")
          color: Qt.darker(Commons.Color.popups.text, 1.3)
          font.family: Style.font.family
          font.pixelSize: Style.font.bodySmall
        }

        Column {
          width: parent.width
          Repeater {
            model: root.todos
            delegate: PopupMenuRow {
              required property var modelData
              required property int index
              text: (index === root.currentTodo ? "▸ " : "") + String(modelData.text || "")
              checked: !!modelData.done
              opacity: modelData.done ? 0.6 : 1
              onTriggered: root.halo("todo toggle " + (index + 1))
            }
          }
        }

        TextField {
          id: newTask
          width: parent.width
          visible: root.todos.length < 12
          placeholderText: strings.t("todo.add")
          maximumLength: 80
          foreground: Commons.Color.popups.text
          onAccepted: { root.addTask(text); text = "" }
        }

        Column {
          width: parent.width
          PopupMenuRow {
            text: strings.t("todo.show")
            checked: !!root.cam.todoShow
            onTriggered: root.halo(checked ? "todo show off" : "todo show on")
          }
          PopupMenuRow {
            visible: root.doneCount > 0
            text: strings.t("todo.clearDone")
            onTriggered: root.halo("todo clear done")
          }
        }

        PanelSeparator { foreground: Commons.Color.popups.text }
      }

      PopupMenuRow {
        text: strings.t("open")
        onTriggered: { root.close(); root.halo("open") }
      }
    }
  }
}
