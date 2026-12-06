// A ruled area to write in with the pen; the back of the pen erases. Fingers
// are ignored.
//
// Pen input normally comes from the app's pen backend (raw evdev samples, via
// begin/extend/end). When that isn't running, the pen's mouse events are used.
//
// Live ink is drawn as thin rectangles (cheap: ~120 fps on the e-ink); when the
// pen lifts, the stroke is painted into the canvas once and the rectangles go.
// Painting into a Canvas on every move is too slow (~15 fps).
import QtQuick
import net.asivery.ApploadUtils

Item {
    id: pad

    // Size it from outside; the ruled lines fill whatever height it gets. Don't
    // resize it after writing: a Canvas loses its content when it resizes.
    property real lineHeight: 72
    readonly property int lines: Math.max(1, Math.floor((height - 16) / lineHeight))
    readonly property bool empty: strokeCount === 0
    property int strokeCount: 0
    property bool useMouse: true      // false once the pen backend delivers
    readonly property real inkWidth: 3
    readonly property real eraserWidth: 28
    signal edited                     // a stroke was written or erased

    // Everything written, kept so it can be saved and drawn again later:
    // [[erase, x1, y1, x2, y2, ...], ...] in this item's pixels.
    property var strokes: []

    function clear() {
        strokeCount = 0
        strokes = []
        stroke = null
        live.release()
        live.flush()
        canvas.wipe()
    }

    // For saving: the pad's size and its strokes.
    function snapshot() {
        return { w: Math.round(width), h: Math.round(height), strokes: strokes }
    }

    // Draws saved strokes (from snapshot()) again.
    function load(d) {
        clear()
        if (!d || !d.strokes) return
        strokes = d.strokes
        for (const s of d.strokes) {
            const pts = []
            for (let i = 1; i + 1 < s.length; i += 2) pts.push(Qt.point(s[i], s[i + 1]))
            if (!pts.length) continue
            canvas.bake(pts, s[0] === 1)
            if (s[0] !== 1) strokeCount++
        }
    }

    // --- Strokes, in this item's coordinates -------------------------------

    property var stroke: null      // points of the stroke in progress
    property bool erasing: false

    function begin(p, erase) {
        stroke = [p]
        erasing = erase
    }
    function extend(p) {
        if (!stroke) return
        const prev = stroke[stroke.length - 1]
        // Skip sub-2px moves: invisible, and they'd only add items.
        if (Math.hypot(p.x - prev.x, p.y - prev.y) < 2) return
        stroke.push(p)
        live.add(prev, p, erasing)
    }
    function end() {
        if (!stroke) return
        live.release()
        canvas.bake(stroke, erasing)
        const flat = [erasing ? 1 : 0]
        for (const p of stroke) flat.push(Math.round(p.x), Math.round(p.y))
        strokes.push(flat)
        if (!erasing) strokeCount++
        stroke = null
        edited()
    }

    Canvas {
        id: canvas
        anchors.fill: parent
        renderStrategy: Canvas.Threaded
        property bool wipeNext: true
        property var pending: []   // [{points, erase}]

        function wipe() {
            pending = []
            wipeNext = true
            requestPaint()
        }
        function bake(points, erase) {
            pending.push({ points: points, erase: erase })
            requestPaint()
        }

        onAvailableChanged: if (available) requestPaint()
        onPainted: if (!pending.length) live.flush()
        onPaint: {
            const ctx = getContext("2d")
            if (wipeNext) {
                // Opaque white, so image() is black on white. The ruled lines
                // sit above the canvas and stay out of the image.
                ctx.fillStyle = "white"
                ctx.fillRect(0, 0, width, height)
                wipeNext = false
            }
            ctx.lineCap = "round"
            ctx.lineJoin = "round"
            for (const s of pending) {
                const color = s.erase ? "white" : "black"
                const w = s.erase ? pad.eraserWidth : pad.inkWidth
                const pts = s.points
                if (pts.length === 1) {
                    // A tap (dot on an i or j): paint it as a dot.
                    ctx.fillStyle = color
                    ctx.beginPath()
                    ctx.arc(pts[0].x, pts[0].y, w / 2 + 1, 0, 2 * Math.PI)
                    ctx.fill()
                    continue
                }
                ctx.strokeStyle = color
                ctx.lineWidth = w
                ctx.beginPath()
                ctx.moveTo(pts[0].x, pts[0].y)
                for (let i = 1; i < pts.length; i++) ctx.lineTo(pts[i].x, pts[i].y)
                ctx.stroke()
            }
            pending = []
        }
    }

    Repeater {
        model: pad.lines
        Rectangle {
            required property int index
            x: 16
            width: pad.width - 32
            y: 8 + (index + 1) * pad.lineHeight - 12
            height: 1
            color: "#bbbbbb"
        }
    }

    Rectangle {
        anchors.fill: parent
        color: "transparent"
        border.width: 2
        border.color: "#888888"
        radius: 6
    }

    Item {
        id: live
        anchors.fill: parent
        property var drawing: []   // segments of the stroke in progress
        property var baking: []    // segments waiting for the canvas paint
        function add(a, b, erase) {
            drawing.push(seg.createObject(live, {
                a: a, b: b,
                thickness: erase ? pad.eraserWidth : pad.inkWidth,
                color: erase ? "white" : "black"
            }))
        }
        function release() {
            baking = baking.concat(drawing)
            drawing = []
        }
        function flush() {
            for (const s of baking) s.destroy()
            baking = []
        }
    }

    Component {
        id: seg
        Rectangle {
            property point a
            property point b
            property real thickness: 3
            readonly property real len: Math.hypot(b.x - a.x, b.y - a.y)
            x: a.x - thickness / 2
            y: a.y - thickness / 2
            width: len + thickness
            height: thickness
            radius: thickness / 2
            antialiasing: false
            // Rotate around a, the centre of the left cap.
            transform: Rotation {
                origin.x: thickness / 2
                origin.y: thickness / 2
                angle: Math.atan2(b.y - a.y, b.x - a.x) * 180 / Math.PI
            }
        }
    }

    DisplayMethodArea {
        anchors.fill: parent
        displayMethod: DisplayMethodArea.UFast
    }

    // Fallback when the pen backend isn't running: the pen as mouse events.
    MouseArea {
        anchors.fill: parent
        preventStealing: true
        onPressed: (m) => {
            // The pen is a real mouse; a finger is touch that Qt turns into a
            // synthesized mouse event. Ignore fingers, and the pen too when
            // the backend already delivers it.
            if (!pad.useMouse || m.source !== Qt.MouseEventNotSynthesized) {
                m.accepted = false
                return
            }
            pad.begin(Qt.point(m.x, m.y), false)
        }
        onPositionChanged: (m) => pad.extend(Qt.point(m.x, m.y))
        onReleased: pad.end()
        onCanceled: pad.end()
    }
}
