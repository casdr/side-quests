// Daily: write the daily note with the pen; the backend transcribes it and
// puts it in Notion. Sleep stats and the day's question come from the backend.
//
// The handwriting of every day is kept on the device, so earlier days can be
// opened again (‹ ›), changed, and sent to Notion again.
//
// The fields are spread over tabs instead of one scrolling page: a resting hand
// would otherwise scroll the page while writing.
import QtQuick
import QtQuick.Layouts
import net.asivery.AppLoad 1.0
import net.asivery.ApploadUtils

Rectangle {
    id: root
    anchors.fill: parent
    color: "white"

    signal close
    function unloading() {}

    property var form: null       // tabs and fields; fixed after the first load
    property var day: null        // the day shown (reply of message 200)
    property string question: ""  // the day's question, can change
    property int mood: 0          // 1..5, 0 = not picked
    property string moodTime: ""
    property int energy: 0        // 1..10, 0 = not picked
    property string status: "…"
    property bool busy: false
    property bool dirty: false    // changed since the last save on the device
    property bool edited: false   // changed since the last submit to Notion
    property var texts: null      // what Claude read at the last submit
    property int tab: 0           // index in form.tabs; tabs.length = the result tab
    property var pads: ({})       // field id → WritingPad

    readonly property bool submitted: texts !== null
    readonly property var tabNames: form ? form.tabs.concat(submitted ? [t("result")] : []) : []
    readonly property var moods: strings.moods ? strings.moods.split(",") : ["", "", "", "", ""]
    property var strings: ({})    // the texts in the configured language, from the backend
    function t(key) { return strings[key] || "" }
    // The field that answers the day's question, if any.
    readonly property string questionId: { const f = form ? form.fields.find(x => x.question) : null; return f ? f.id : "" }

    // --- Backend (backend/src/main.rs), on the device itself --------------------
    // It passes on the pen and does the network work (HA, Notion, Claude), and
    // keeps the days. Requests are messages; the reply comes back with the same
    // type, or 299 with the error.
    property var pending: ({})    // message type → callback for the reply

    function request(type, body, done) {
        pending[type] = done
        backend.sendMessage(type, JSON.stringify(body))
    }

    function reply(type, contents) {
        let data = null
        try { data = JSON.parse(contents) } catch (e) {}
        if (type === 299) {
            delete pending[data && data.op]
            fail((data && data.error) || "onbekende fout")
            return
        }
        const done = pending[type]
        delete pending[type]
        if (done && data) done(data)
    }

    AppLoad {
        id: backend
        applicationID: "daily"
        onMessageReceived: (type, contents) => {
            if (type === 101) {
                root.penEvent(contents.split(","))
            } else if (type === 100) {
                root.penRange = JSON.parse(contents)
                console.log("[daily] pen: " + contents + ", screen " + Screen.width + "x" + Screen.height)
            } else {
                root.reply(type, contents)
            }
        }
    }

    // --- Pen ------------------------------------------------------------------
    // Raw digitizer samples: complete strokes from the first touch, and which end
    // of the pen is down. Mapped to the screen by fraction of the pen's range.
    property var penRange: null   // {xmin, xmax, ymin, ymax}
    readonly property bool rawPen: penRange !== null
    property var penPad: null     // pad the current stroke started in

    function penEvent(f) {
        const r = penRange
        if (!r) return
        const gx = (Number(f[2]) - r.xmin) / (r.xmax - r.xmin) * Screen.width
        const gy = (Number(f[3]) - r.ymin) / (r.ymax - r.ymin) * Screen.height
        if (f[0] === "d") {
            penPad = padAt(gx, gy)
            if (penPad) penPad.begin(penPad.mapFromGlobal(gx, gy), f[1] === "1")
        } else if (penPad) {
            const p = penPad.mapFromGlobal(gx, gy)
            if (f[0] === "m") {
                penPad.extend(p)
            } else {
                penPad.extend(p)
                penPad.end()
                penPad = null
            }
        }
    }

    // The writable pad under a global point: on the current tab, not busy.
    function padAt(gx, gy) {
        if (busy) return null
        for (const id in pads) {
            const pad = pads[id]
            if (!pad.enabled) continue   // pages of other tabs are disabled
            const p = pad.mapFromGlobal(gx, gy)
            if (p.x >= 0 && p.y >= 0 && p.x <= pad.width && p.y <= pad.height) return pad
        }
        return null
    }

    // --- Days -----------------------------------------------------------------

    function fail(message) {
        busy = false
        status = (t("error") || "Error") + ": " + message
        console.log("[daily] " + message)
    }

    function padData() {
        const out = {}
        for (const id in pads) out[id] = pads[id].snapshot()
        return out
    }

    function changed() {
        dirty = true
        edited = true
        autosave.restart()
    }

    // Keep the day on the device (not in Notion yet).
    function saveDay() {
        if (!day || !dirty) return
        autosave.stop()
        dirty = false
        request(203, { date: day.date, pads: padData(), mood: mood, moodTime: moodTime || null, energy: energy }, () => {})
    }
    Timer { id: autosave; interval: 3000; onTriggered: root.saveDay() }

    function load(date) {
        saveDay()
        busy = true
        status = t("loading") || "…"
        request(200, date ? { date: date } : {}, (data) => {
            const first = form === null
            strings = data.strings || {}
            if (first) form = { tabs: data.tabs, fields: data.fields, showSleep: data.showSleep,
                                showMood: data.showMood, showEnergy: data.showEnergy }
            day = data
            question = data.question
            mood = data.mood || 0
            moodTime = data.moodTime || ""
            energy = data.energy || 0
            texts = data.texts || null
            edited = false
            dirty = false
            if (tab >= form.tabs.length) tab = 0
            // New pads need a moment to get their size before drawing into them.
            if (first) padLoad.start()
            else showPads()
        })
    }
    Timer { id: padLoad; interval: 300; onTriggered: root.showPads() }

    function showPads() {
        busy = false
        for (const id in pads) pads[id].load(day.pads ? day.pads[id] : null)
        status = submitted ? t("inNotion") : ""
    }

    function shiftDate(iso, days) {
        const d = new Date(iso + "T12:00:00")
        d.setDate(d.getDate() + days)
        const pad2 = (n) => (n < 10 ? "0" : "") + n
        return d.getFullYear() + "-" + pad2(d.getMonth() + 1) + "-" + pad2(d.getDate())
    }

    function pickEnergy(e) {
        energy = energy === e ? 0 : e
        changed()
    }

    function pickMood(m) {
        mood = mood === m ? 0 : m
        const now = new Date()
        moodTime = mood ? (now.getHours() + ":" + (now.getMinutes() < 10 ? "0" : "") + now.getMinutes()) : ""
        changed()
    }

    function newQuestion() {
        busy = true
        status = t("newQuestion")
        request(201, { date: day.date }, (data) => {
            question = data.question
            pads[questionId].clear()
            changed()
            busy = false
            status = ""
        })
    }

    function submit() {
        let ink = false
        for (const id in pads) if (!pads[id].empty) ink = true
        if (!ink && !mood && !energy) {
            status = t("nothingWritten")
            return
        }
        autosave.stop()
        busy = true
        status = t("sending")
        request(202, { date: day.date, pads: padData(), mood: mood, moodTime: moodTime || null, energy: energy }, (data) => {
            texts = data.texts
            dirty = false
            edited = false
            busy = false
            status = t("saved")
            tab = form.tabs.length
        })
    }

    // xochitl doesn't redraw the screen under a closed app, so the last frame
    // stays visible. Cover everything with white in a full-quality refresh
    // first, then close.
    function quit() {
        saveDay()
        blank.visible = true
        quitTimer.start()
    }
    Timer { id: quitTimer; interval: 600; onTriggered: root.close() }

    Component.onCompleted: {
        load(null)
        backend.sendMessage(100, "")   // ask for the pen ranges
    }

    function dayName(iso) {
        const d = new Date(iso + "T12:00:00")
        const days = t("days").split(",")
        const months = t("months").split(",")
        return days[d.getDay()] + " " + d.getDate() + " " + months[d.getMonth()]
    }

    component Button: Rectangle {
        id: btn
        property string text
        property bool active: true
        signal clicked
        width: label.implicitWidth + 48
        height: 84
        radius: 8
        border.width: 3
        border.color: active ? "black" : "#aaaaaa"
        Text {
            id: label
            anchors.centerIn: parent
            text: btn.text
            font.pointSize: 17
            color: btn.active ? "black" : "#aaaaaa"
        }
        MouseArea { anchors.fill: parent; enabled: btn.active; onClicked: btn.clicked() }
    }

    // A face for a mood: 1 = sad … 5 = laughing. Drawn, since the device has
    // no emoji font. The picked one is inverted.
    component Face: Item {
        id: face
        property int value: 3
        property bool picked: false
        signal clicked
        width: 120
        height: 130
        Canvas {
            id: faceCanvas
            width: 92; height: 92
            anchors.horizontalCenter: parent.horizontalCenter
            onPaint: {
                const ctx = getContext("2d")
                const fg = face.picked ? "white" : "black"
                ctx.clearRect(0, 0, width, height)
                ctx.beginPath()
                ctx.arc(46, 46, 42, 0, 2 * Math.PI)
                ctx.fillStyle = face.picked ? "black" : "white"
                ctx.fill()
                ctx.lineWidth = 4
                ctx.strokeStyle = "black"
                ctx.stroke()
                ctx.fillStyle = fg
                for (const x of [32, 60]) {
                    ctx.beginPath()
                    ctx.arc(x, 36, 5, 0, 2 * Math.PI)
                    ctx.fill()
                }
                // Mouth: from a frown (1) through a straight line (3) to a big smile (5).
                const curve = (face.value - 3) * 9
                ctx.strokeStyle = fg
                ctx.lineCap = "round"
                ctx.beginPath()
                ctx.moveTo(28, 62 - curve / 3)
                ctx.quadraticCurveTo(46, 62 + curve, 64, 62 - curve / 3)
                ctx.stroke()
            }
            Connections {
                target: face
                function onPickedChanged() { faceCanvas.requestPaint() }
            }
        }
        Text {
            anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom }
            text: root.moods[face.value - 1]
            font.pointSize: 12
            font.bold: face.picked
        }
        MouseArea { anchors.fill: parent; onClicked: face.clicked() }
    }

    // Header: the day, with ‹ › to go to other days
    Item {
        id: header
        anchors { left: parent.left; right: parent.right; top: parent.top; margins: 32 }
        height: 96
        Row {
            anchors.verticalCenter: parent.verticalCenter
            spacing: 16
            Button {
                text: "‹"
                width: 84
                active: !root.busy && root.day !== null
                onClicked: root.load(root.shiftDate(root.day.date, -1))
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: root.day ? root.dayName(root.day.date) : "Daily"
                font.pointSize: 24
                font.bold: true
            }
            Button {
                text: "›"
                width: 84
                active: !root.busy && root.day !== null && root.day.date < root.day.today
                onClicked: root.load(root.shiftDate(root.day.date, 1))
            }
        }
        Button {
            anchors { right: parent.right; verticalCenter: parent.verticalCenter }
            text: root.t("close") || "×"
            onClicked: root.quit()
        }
    }

    // Tab bar
    Row {
        id: tabBar
        anchors { left: parent.left; right: parent.right; top: header.bottom; leftMargin: 32; rightMargin: 32 }
        height: 88
        Repeater {
            model: root.tabNames
            Rectangle {
                required property string modelData
                required property int index
                readonly property bool current: root.tab === index
                width: tabBar.width / root.tabNames.length
                height: tabBar.height
                color: current ? "black" : "white"
                border.width: 3
                border.color: "black"
                Text {
                    anchors.centerIn: parent
                    text: modelData
                    font.pointSize: 18
                    font.bold: current
                    color: current ? "white" : "black"
                }
                MouseArea { anchors.fill: parent; enabled: !root.busy; onClicked: root.tab = index }
            }
        }
    }

    // Tab pages. Every page exists all the time (only the current one is
    // visible), so nothing written is lost when switching tabs.
    Item {
        id: pages
        anchors { left: parent.left; right: parent.right; top: tabBar.bottom; bottom: footer.top
                  leftMargin: 32; rightMargin: 32; topMargin: 24 }

        Repeater {
            model: root.form ? root.form.tabs : []
            ColumnLayout {
                id: tabPage
                required property string modelData
                required property int index
                anchors.fill: parent
                // Hidden with opacity rather than visible: false, so the layout
                // (and with it the canvases' size) never changes after writing.
                opacity: root.tab === index ? 1 : 0
                enabled: root.tab === index
                spacing: 16

                // Sleep, on the first tab
                Rectangle {
                    visible: tabPage.index === 0 && root.form.showSleep
                    Layout.fillWidth: true
                    Layout.preferredHeight: sleepCol.height + 32
                    radius: 8
                    color: "#eeeeee"
                    Column {
                        id: sleepCol
                        x: 20; y: 16
                        width: parent.width - 40
                        spacing: 6
                        Text { text: root.t("sleep"); font.pointSize: 16; font.bold: true }
                        Repeater {
                            model: root.day && root.day.sleep.length ? root.day.sleep : [root.t("noSleep")]
                            Text {
                                required property string modelData
                                width: sleepCol.width
                                text: modelData
                                font.pointSize: 14
                                wrapMode: Text.WordWrap
                            }
                        }
                    }
                }

                // How I feel right now, on the first tab
                ColumnLayout {
                    visible: tabPage.index === 0 && root.form.showMood
                    Layout.fillWidth: true
                    spacing: 4
                    Text {
                        text: root.t("howFeel") + (root.moodTime ? "  (" + root.moodTime + ")" : "")
                        font.pointSize: 17
                        font.bold: true
                    }
                    Row {
                        Layout.alignment: Qt.AlignHCenter
                        spacing: 40
                        Repeater {
                            model: 5
                            Face {
                                required property int index
                                value: index + 1
                                picked: root.mood === index + 1
                                onClicked: if (!root.busy) root.pickMood(index + 1)
                            }
                        }
                    }
                }

                // Energy 1-10, tapped like the faces
                ColumnLayout {
                    visible: tabPage.index === 0 && root.form.showEnergy
                    Layout.fillWidth: true
                    spacing: 8
                    Text {
                        text: root.t("energy")
                        font.pointSize: 17
                        font.bold: true
                    }
                    Row {
                        id: energyRow
                        Layout.fillWidth: true
                        spacing: 8
                        Repeater {
                            model: 10
                            Rectangle {
                                required property int index
                                readonly property bool picked: root.energy === index + 1
                                width: (energyRow.width - 9 * energyRow.spacing) / 10
                                height: 76
                                radius: 8
                                border.width: 3
                                color: picked ? "black" : "white"
                                Text {
                                    anchors.centerIn: parent
                                    text: index + 1
                                    font.pointSize: 18
                                    font.bold: parent.picked
                                    color: parent.picked ? "white" : "black"
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    onClicked: if (!root.busy) root.pickEnergy(index + 1)
                                }
                            }
                        }
                    }
                }

                Repeater {
                    model: root.form ? root.form.fields.filter(f => f.tab === tabPage.modelData) : []
                    ColumnLayout {
                        id: field
                        required property var modelData
                        readonly property string fieldId: modelData.id
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Layout.verticalStretchFactor: modelData.size
                        spacing: 8

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 16
                            Text {
                                Layout.fillWidth: true
                                text: field.modelData.question ? root.question : field.modelData.label
                                font.pointSize: 17
                                font.bold: true
                                wrapMode: Text.WordWrap
                            }
                            Button {
                                visible: field.modelData.question && !root.submitted
                                text: root.t("otherQuestion")
                                active: !root.busy
                                onClicked: root.newQuestion()
                            }
                        }
                        WritingPad {
                            id: writing
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            Layout.minimumHeight: 88
                            useMouse: !root.rawPen
                            onEdited: root.changed()
                            Component.onCompleted: root.pads[field.fieldId] = writing
                        }
                    }
                }
            }
        }

        // Result: what Claude read at the last submit.
        Column {
            anchors.fill: parent
            visible: root.submitted && root.tab === (root.form ? root.form.tabs.length : -1)
            spacing: 24
            Text {
                width: parent.width
                visible: root.mood > 0
                text: root.t("mood") + ": " + (root.mood ? root.moods[root.mood - 1] : "")
                font.pointSize: 15
                font.bold: true
            }
            Text {
                width: parent.width
                visible: root.energy > 0
                text: root.t("energy") + ": " + root.energy + "/10"
                font.pointSize: 15
                font.bold: true
            }
            Repeater {
                model: root.form ? root.form.fields : []
                Column {
                    required property var modelData
                    width: pages.width
                    spacing: 6
                    Text {
                        width: parent.width
                        text: modelData.question ? root.question : modelData.label
                        font.pointSize: 15
                        font.bold: true
                        wrapMode: Text.WordWrap
                    }
                    Text {
                        width: parent.width
                        text: (root.texts && root.texts[modelData.id]) || root.t("empty")
                        font.pointSize: 15
                        wrapMode: Text.WordWrap
                    }
                }
            }
        }
    }

    // Footer
    Item {
        id: footer
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom; margins: 32 }
        height: 96
        Text {
            anchors { left: parent.left; right: send.left; rightMargin: 16; verticalCenter: parent.verticalCenter }
            text: root.status
            font.pointSize: 15
            wrapMode: Text.WordWrap
            maximumLineCount: 2
            elide: Text.ElideRight
        }
        Button {
            id: send
            anchors { right: parent.right; verticalCenter: parent.verticalCenter }
            text: root.day === null && !root.busy ? (root.t("reload") || "↻")
                : root.submitted ? root.t("update") : root.t("send")
            active: !root.busy && (root.day === null || !root.submitted || root.edited)
            onClicked: root.day === null ? root.load(null) : root.submit()
        }
    }

    Rectangle {
        id: blank
        anchors.fill: parent
        z: 100
        color: "white"
        visible: false
        DisplayMethodArea {
            anchors.fill: parent
            displayMethod: DisplayMethodArea.Content
        }
        MouseArea { anchors.fill: parent }   // swallow taps while closing
    }
}
