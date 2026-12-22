// The Map tab of the collectibles companion: a drawn coastline and the pins of the
// chosen category. Wheel or +/- zooms, dragging moves, a click picks the closest pin.
import QtQuick

Rectangle {
    id: view
    property var model
    readonly property var info: model.map
    readonly property var pins: model.pins
    readonly property var current: model.current

    property real zoom: 1
    // Map point in the middle of the view.
    property real cx: info.width / 2
    property real cy: info.height / 2
    readonly property real fit: Math.max(0.01, Math.min(width / info.width, height / info.height))
    readonly property real scale0: fit * zoom

    function px(x) { return (x - cx) * scale0 + width / 2 }
    function py(y) { return (y - cy) * scale0 + height / 2 }
    Component.onCompleted: { moveTo(cx, cy); reveal() }
    function moveTo(x, y) {
        // Never lose the island: the middle of the view stays on the map.
        const hx = Math.min(info.width / 2, width / 2 / scale0), hy = Math.min(info.height / 2, height / 2 / scale0)
        cx = Math.max(hx, Math.min(info.width - hx, x))
        cy = Math.max(hy, Math.min(info.height - hy, y))
    }
    function zoomAt(factor, sx, sy) {
        const mx = cx + (sx - width / 2) / scale0, my = cy + (sy - height / 2) / scale0
        zoom = Math.max(1, Math.min(10, zoom * factor))
        moveTo(mx - (sx - width / 2) / scale0, my - (sy - height / 2) / scale0)
    }
    function reveal() {
        if (current.x === undefined) return
        const x = px(current.x), y = py(current.y)
        if (x < 24 || y < 24 || x > width - 24 || y > height - 24) moveTo(current.x, current.y)
    }
    onCurrentChanged: { reveal(); pinLayer.requestPaint() }
    onPinsChanged: pinLayer.requestPaint()
    onScale0Changed: { land.requestPaint(); pinLayer.requestPaint() }
    onCxChanged: { land.requestPaint(); pinLayer.requestPaint() }
    onCyChanged: { land.requestPaint(); pinLayer.requestPaint() }
    onWidthChanged: moveTo(cx, cy)
    onHeightChanged: moveTo(cx, cy)

    radius: 12
    color: Theme.light ? "#D6E0EC" : "#10141B"
    clip: true

    Canvas {
        id: land
        anchors.fill: parent
        renderStrategy: Canvas.Immediate
        onPaint: {
            const c = getContext("2d")
            c.reset()
            c.beginPath()
            for (const ring of view.info.land) {
                for (let i = 0; i < ring.length; i += 2) {
                    const x = view.px(ring[i]), y = view.py(ring[i + 1])
                    if (i === 0) c.moveTo(x, y)
                    else c.lineTo(x, y)
                }
                c.closePath()
            }
            c.fillRule = Qt.OddEvenFill
            c.fillStyle = Theme.light ? "#F6F7F9" : "#2A2E38"
            c.fill()
            c.lineWidth = 1
            c.strokeStyle = Theme.light ? "#AEB7C4" : "#454A58"
            c.stroke()
        }
    }
    Repeater {
        model: view.info.towns
        delegate: Text {
            required property var modelData
            x: view.px(modelData.x) - width / 2
            y: view.py(modelData.y) - height / 2
            visible: view.zoom >= 2 || ["Vice City", "Port Gellhorn", "Key Lento", "Capri", "Ambrosia", "Hamlet", "Millport"].indexOf(modelData.n) >= 0
            text: modelData.n
            color: Theme.light ? "#3C4452" : "#D3D5DC"
            z: 1
            style: Text.Outline
            styleColor: view.color
            font.family: Theme.fontUi
            font.pixelSize: 12
            font.weight: Font.DemiBold
        }
    }
    Canvas {
        id: pinLayer
        anchors.fill: parent
        renderStrategy: Canvas.Immediate
        onPaint: {
            const c = getContext("2d")
            c.reset()
            const r = Math.min(6, 3 + view.zoom * 0.6)
            const dot = (x, y, radius, fill, line, thickness) => {
                c.beginPath()
                c.arc(x, y, radius, 0, 2 * Math.PI)
                c.closePath()
                c.fillStyle = fill
                c.fill()
                c.lineWidth = thickness
                c.strokeStyle = line
                c.stroke()
            }
            const back = view.color, accent = Theme.accent
            for (const pass of [true, false])       // the ones left lie on top
                for (const p of view.pins) {
                    if (p.done !== pass || p.id === view.current.id) continue
                    const x = view.px(p.x), y = view.py(p.y)
                    if (x < -8 || y < -8 || x > width + 8 || y > height + 8) continue
                    if (p.done) dot(x, y, r - 1, back, "#7C808C", 1.5)
                    else dot(x, y, r, accent, back, 1)
                }
            if (view.current.x !== undefined) {
                const x = view.px(view.current.x), y = view.py(view.current.y)
                dot(x, y, 10, Theme.t1, back, 1)
                dot(x, y, 7, view.current.done ? back : accent, back, 1)
            }
        }
    }
    MouseArea {
        anchors.fill: parent
        property real startX; property real startY; property real fromX; property real fromY
        property bool moved: false
        preventStealing: true
        onPressed: mouse => { startX = mouse.x; startY = mouse.y; fromX = view.cx; fromY = view.cy; moved = false }
        onPositionChanged: mouse => {
            if (!pressed) return
            if (!moved && Math.hypot(mouse.x - startX, mouse.y - startY) < 6) return
            moved = true
            view.moveTo(fromX - (mouse.x - startX) / view.scale0, fromY - (mouse.y - startY) / view.scale0)
        }
        onClicked: mouse => {
            if (moved) return
            let best = "", distance = 18
            for (const p of view.pins) {
                const d = Math.hypot(view.px(p.x) - mouse.x, view.py(p.y) - mouse.y)
                if (d < distance) { distance = d; best = p.id }
            }
            if (best !== "") view.model.select(best)
        }
        onWheel: wheel => view.zoomAt(Math.pow(1.0015, wheel.angleDelta.y), wheel.x, wheel.y)
    }
    Column {
        anchors { right: parent.right; top: parent.top; margins: 8 }
        spacing: 6
        Repeater {
            model: ["+", "\u2212"]
            delegate: Rectangle {
                id: zoomButton
                required property string modelData
                required property int index
                objectName: "companion-zoom-" + (index === 0 ? "in" : "out")
                width: 40; height: 40; radius: 9
                color: Theme.card3
                Text { anchors.centerIn: parent; text: zoomButton.modelData; color: Theme.t1; font.family: Theme.fontUi; font.pixelSize: 20 }
                MouseArea {
                    anchors.fill: parent
                    onClicked: {
                        const at = view.current.x !== undefined
                        view.zoomAt(zoomButton.index === 0 ? 1.7 : 1 / 1.7, at ? view.px(view.current.x) : view.width / 2, at ? view.py(view.current.y) : view.height / 2)
                    }
                }
            }
        }
    }
    Text {
        anchors { right: parent.right; bottom: parent.bottom; margins: 8 }
        horizontalAlignment: Text.AlignRight
        text: "Map data: Open GTA 6 Map\nCC BY 4.0"
        color: Theme.t2
        font.family: Theme.fontUi
        font.pixelSize: 11
    }
}
