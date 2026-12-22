// The Map tab of the collectibles companion: the drawn map (CompanionMapItem.h) with its
// buttons. Wheel or +/- zooms, dragging moves, a click picks the closest pin.
import QtQuick
import VeyraNative

Rectangle {
    id: view
    property var model
    property alias zoom: ground.zoom
    property alias center: ground.center

    color: "transparent"
    clip: true

    CompanionMapItem {
        id: ground
        objectName: "companion-ground"
        anchors.fill: parent
        model: view.model
        light: Theme.light
    }
    MouseArea {
        anchors.fill: parent
        property point start
        property point last
        property bool moved: false
        hoverEnabled: true
        preventStealing: true
        onPressed: mouse => { start = last = Qt.point(mouse.x, mouse.y); moved = false }
        onPositionChanged: mouse => {
            if (!pressed) { ground.hover(mouse.x, mouse.y); return }
            if (!moved && Math.hypot(mouse.x - start.x, mouse.y - start.y) < 6) return
            moved = true
            ground.drag(mouse.x - last.x, mouse.y - last.y)
            last = Qt.point(mouse.x, mouse.y)
        }
        onExited: ground.leave()
        onClicked: mouse => { if (!moved) ground.pick(mouse.x, mouse.y) }
        onWheel: wheel => ground.zoomAt(Math.pow(1.0018, wheel.angleDelta.y), wheel.x, wheel.y)
    }

    component MapButton: Rectangle {
        id: button
        property string label
        property int fontSize: 14
        signal clicked()
        height: 40
        width: Math.max(40, buttonText.implicitWidth + 24)
        radius: 9
        color: Theme.card3
        border.width: 1
        border.color: Theme.card
        Text { id: buttonText; anchors.centerIn: parent; text: button.label; color: Theme.t1; font.family: Theme.fontUi; font.pixelSize: button.fontSize }
        MouseArea { anchors.fill: parent; onClicked: button.clicked() }
        Accessible.role: Accessible.Button
        Accessible.name: label
    }
    Row {
        x: 8; y: 8
        spacing: 6
        MapButton { objectName: "companion-map-item"; label: "This item"; onClicked: ground.showCurrent() }
        MapButton { objectName: "companion-map-all"; label: "Whole map"; onClicked: ground.showAll() }
    }
    Column {
        anchors { right: parent.right; top: parent.top; margins: 8 }
        spacing: 6
        MapButton { objectName: "companion-zoom-in"; label: "+"; fontSize: 20; anchors.right: parent.right; onClicked: ground.zoomAt(1.7, ground.width / 2, ground.height / 2) }
        MapButton { objectName: "companion-zoom-out"; label: "\u2212"; fontSize: 20; anchors.right: parent.right; onClicked: ground.zoomAt(1 / 1.7, ground.width / 2, ground.height / 2) }
        MapButton {
            objectName: "companion-map-wide"
            anchors.right: parent.right
            label: view.model.wide ? "Smaller" : "Bigger"
            onClicked: view.model.wide = !view.model.wide
        }
    }
    // What is under the pointer.
    Rectangle {
        readonly property var pin: ground.hovered
        visible: pin.id !== undefined
        width: Math.min(view.width - 16, tipText.width + 24)
        height: tipText.height + 14
        x: Math.max(8, Math.min(view.width - width - 8, (pin.px || 0) - width / 2))
        y: (pin.py || 0) > height + 24 ? pin.py - height - 14 : (pin.py || 0) + 14
        radius: 8
        color: Theme.popover
        border.width: 1
        border.color: pin.color || Theme.t3
        Column {
            id: tipText
            anchors.centerIn: parent
            width: Math.min(260, Math.max(tipKind.implicitWidth, tipTitle.implicitWidth))
            Text { id: tipKind; text: (parent.parent.pin.kind || "") + (parent.parent.pin.done ? ", collected" : ""); color: Theme.t2; font.family: Theme.fontUi; font.pixelSize: 13 }
            Text { id: tipTitle; width: parent.width; elide: Text.ElideRight; text: parent.parent.pin.title || ""; color: Theme.t1; font.family: Theme.fontUi; font.pixelSize: 15; font.weight: Font.DemiBold }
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
