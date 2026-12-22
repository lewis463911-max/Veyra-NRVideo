// GTA 6 collectibles companion: Collect, Map and 100 % tabs over one shared model
// (context property "companion", CompanionModel.h). Shown over the picture by
// CompanionHost.qml. The texts are the game's own English terms, so they are not
// interface strings of the translation catalog.
import QtQuick

Rectangle {
    id: panel
    objectName: "companion-panel"
    property var model: companion
    property var phone: typeof companionPhone !== "undefined" ? companionPhone : null
    property bool phoneShown: false
    signal closeRequested()

    readonly property bool list: model.tab === "list"
    readonly property bool map: model.tab === "map"
    readonly property bool goals: model.tab === "goals"
    readonly property var sel: model.current
    readonly property int side: 16
    // A short window has no room for the list under a full card.
    readonly property bool compact: height < 760

    // The Map tab is loaded only while it is shown. It starts close to the current item.
    property real mapZoom: 7
    readonly property bool legend: map && model.everything

    color: Theme.card
    clip: true

    function amount(n) { return Number(n).toLocaleString(Qt.locale("en_US"), "f", 0) }

    component PanelText: Text {
        color: Theme.t1
        font.family: Theme.fontUi
        font.pixelSize: 16
        textFormat: Text.PlainText
    }
    component PanelButton: Rectangle {
        id: button
        property string label
        property color ink: Theme.t1
        property int fontSize: 16
        property bool bold: false
        signal clicked()
        implicitHeight: 48
        implicitWidth: buttonText.implicitWidth + 40
        radius: 10
        color: Theme.card3
        PanelText {
            id: buttonText
            anchors.centerIn: parent
            width: Math.min(implicitWidth, parent.width - 12)
            text: button.label
            elide: Text.ElideRight
            color: button.ink
            font.pixelSize: button.fontSize
            font.weight: button.bold ? Font.DemiBold : Font.Normal
        }
        Rectangle {
            anchors.fill: parent
            radius: parent.radius
            color: Theme.tint(buttonMouse.pressed ? 0.12 : buttonMouse.containsMouse ? 0.06 : 0)
        }
        MouseArea { id: buttonMouse; anchors.fill: parent; hoverEnabled: true; onClicked: button.clicked() }
        Accessible.role: Accessible.Button
        Accessible.name: label
    }

    // --- header -----------------------------------------------------------------
    Item {
        id: header
        x: panel.side; y: 14
        width: panel.width - 2 * panel.side
        height: 36
        PanelText {
            anchors.verticalCenter: parent.verticalCenter
            text: "Leonida"
            font.pixelSize: 22
            font.weight: Font.DemiBold
        }
        PanelText {
            anchors { verticalCenter: parent.verticalCenter; right: closeButton.left; rightMargin: 10 }
            text: panel.model.goalsDone + " of " + panel.model.goalsAll + " goals done"
            color: Theme.t2
            font.pixelSize: 14
        }
        PanelButton {
            id: closeButton
            objectName: "companion-close"
            anchors { right: parent.right; verticalCenter: parent.verticalCenter }
            width: 36; height: 36
            label: "\u00d7"
            fontSize: 20
            color: "transparent"
            ink: Theme.t2
            Accessible.name: "Close"
            onClicked: panel.closeRequested()
        }
    }
    Rectangle {
        id: tabs
        x: panel.side
        anchors { top: header.bottom; topMargin: 12 }
        width: header.width
        height: 44
        radius: 10
        color: Theme.card2
        Row {
            anchors.fill: parent
            anchors.margins: 4
            Repeater {
                model: [{ id: "list", name: "Collect" }, { id: "map", name: "Map" }, { id: "goals", name: "100%" }]
                delegate: PanelButton {
                    required property var modelData
                    readonly property bool on: panel.model.tab === modelData.id
                    objectName: "companion-tab-" + modelData.id
                    width: (tabs.width - 8) / 3
                    height: tabs.height - 8
                    radius: 7
                    label: modelData.name
                    color: on ? Theme.card3 : "transparent"
                    ink: on ? Theme.t1 : Theme.t2
                    onClicked: panel.model.tab = modelData.id
                }
            }
        }
    }

    // --- map: one type or everything ------------------------------------------------
    Row {
        id: scope
        visible: panel.map
        x: panel.side
        anchors { top: tabs.bottom; topMargin: 12 }
        width: header.width
        height: 40
        spacing: 6
        Repeater {
            model: [{ all: false, name: "One type" }, { all: true, name: "Everything" }]
            delegate: PanelButton {
                required property var modelData
                readonly property bool on: panel.model.everything === modelData.all
                objectName: "companion-scope-" + (modelData.all ? "all" : "one")
                width: (scope.width - 6) / 2
                height: scope.height
                label: modelData.name
                fontSize: 15
                color: on ? Theme.card3 : Theme.card2
                ink: on ? Theme.t1 : Theme.t2
                border.width: on ? 2 : 0
                border.color: Theme.accent
                onClicked: panel.model.everything = modelData.all
            }
        }
    }
    // The key to the colours; a click shows or hides a type or a whole group.
    Flickable {
        id: legendView
        objectName: "companion-legend"
        visible: panel.legend
        x: panel.side
        anchors { top: scope.bottom; topMargin: 8 }
        width: header.width
        height: Math.min(contentHeight, panel.height * (panel.compact ? 0.16 : 0.3))
        contentHeight: legendColumn.height
        boundsBehavior: Flickable.StopAtBounds
        clip: true
        Column {
            id: legendColumn
            width: parent.width
            spacing: 4
            Repeater {
                model: panel.legend ? panel.model.legend : []
                delegate: Column {
                    id: legendGroup
                    required property var modelData
                    width: legendColumn.width
                    spacing: 4
                    Item {
                        width: parent.width
                        height: 26
                        PanelText { anchors.verticalCenter: parent.verticalCenter; text: legendGroup.modelData.name; color: Theme.t2; font.pixelSize: 14; font.weight: Font.DemiBold }
                        PanelText { anchors { right: parent.right; rightMargin: 4; verticalCenter: parent.verticalCenter } text: legendGroup.modelData.on ? "Hide all" : "Show all"; color: Theme.t2; font.pixelSize: 14 }
                        MouseArea { objectName: "companion-legend-group-" + legendGroup.modelData.group; anchors.fill: parent; onClicked: panel.model.toggleGroup(legendGroup.modelData.group) }
                    }
                    Grid {
                        columns: Math.max(3, Math.floor(parent.width / 150))
                        spacing: 5
                        Repeater {
                            model: legendGroup.modelData.types
                            delegate: Rectangle {
                                id: key
                                required property var modelData
                                objectName: "companion-key-" + modelData.id
                                width: (legendGroup.width - (parent.columns - 1) * 5) / parent.columns
                                height: 32
                                radius: 8
                                color: modelData.on ? Theme.card3 : Theme.card2
                                opacity: modelData.on ? 1 : 0.55
                                Rectangle {     // the shape of the pin
                                    x: 10
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 11; height: 11
                                    radius: legendGroup.modelData.group === 0 ? 6 : 0
                                    rotation: legendGroup.modelData.group === 1 ? 45 : 0
                                    color: key.modelData.on ? key.modelData.color : "transparent"
                                    border.width: key.modelData.on ? 0 : 1.5
                                    border.color: key.modelData.color
                                    antialiasing: true
                                }
                                PanelText {
                                    x: 28
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: parent.width - x - 4
                                    fontSizeMode: Text.HorizontalFit
                                    minimumPixelSize: 11
                                    elide: Text.ElideRight
                                    text: key.modelData.name
                                    font.pixelSize: 13
                                }
                                MouseArea { anchors.fill: parent; onClicked: panel.model.toggleType(key.modelData.id) }
                                Accessible.role: Accessible.CheckBox
                                Accessible.name: modelData.name
                                Accessible.checked: modelData.on
                            }
                        }
                    }
                }
            }
        }
    }

    // --- categories, shared by Collect and Map ------------------------------------
    Grid {
        id: chips
        visible: !panel.goals && !panel.legend
        x: panel.side
        anchors { top: scope.visible ? scope.bottom : tabs.bottom; topMargin: 12 }
        columns: 4
        spacing: 6
        Repeater {
            model: panel.model.categories
            delegate: Rectangle {
                id: chip
                required property var modelData
                readonly property bool on: panel.model.category === modelData.id
                objectName: "companion-chip-" + modelData.id
                width: (header.width - 18) / 4
                height: panel.compact ? 46 : 58
                radius: 10
                color: Theme.card2
                border.width: on ? 2 : 0
                border.color: Theme.accent
                Column {
                    anchors.centerIn: parent
                    spacing: 2
                    PanelText {
                        anchors.horizontalCenter: parent.horizontalCenter
                        width: chip.width - 6
                        horizontalAlignment: Text.AlignHCenter
                        elide: Text.ElideRight
                        fontSizeMode: Text.HorizontalFit
                        minimumPixelSize: 11
                        text: chip.modelData.name
                        font.pixelSize: 14
                        font.weight: Font.DemiBold
                    }
                    PanelText {
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: chip.modelData.have + " / " + chip.modelData.need
                        font.pixelSize: 13
                        color: chip.modelData.have >= chip.modelData.need ? Theme.accent : Theme.t2
                    }
                }
                MouseArea { anchors.fill: parent; onClicked: panel.model.category = chip.modelData.id }
                Accessible.role: Accessible.Button
                Accessible.name: modelData.name
            }
        }
    }

    // --- map ------------------------------------------------------------------------
    Loader {
        active: panel.map
        x: panel.side
        anchors { top: panel.legend ? legendView.bottom : chips.bottom; topMargin: 12; bottom: card.top; bottomMargin: 12 }
        width: header.width
        sourceComponent: CompanionMap { objectName: "companion-map"; model: panel.model; zoom: panel.mapZoom; onZoomChanged: panel.mapZoom = zoom }
    }

    // --- next up ----------------------------------------------------------------------
    Rectangle {
        id: card
        objectName: "companion-card"
        visible: !panel.goals
        x: panel.side
        y: panel.map ? panel.height - height - 16 : chips.y + chips.height + 12
        width: header.width
        height: cardColumn.height + 32
        radius: 14
        color: Theme.popover
        Column {
            id: cardColumn
            x: 16; y: 16
            width: parent.width - 32
            spacing: 10
            Item {
                width: parent.width
                height: kindText.height
                Rectangle { visible: panel.map; anchors.verticalCenter: parent.verticalCenter; width: 11; height: 11; radius: 6; color: panel.sel.color || "transparent" }
                PanelText { id: kindText; x: panel.map ? 18 : 0; text: panel.sel.kind || ""; color: Theme.t2; font.pixelSize: 14 }
                PanelText {
                    anchors.right: parent.right
                    width: Math.min(implicitWidth, parent.width - kindText.x - kindText.width - 12)
                    elide: Text.ElideRight
                    text: panel.sel.area || ""
                    color: Theme.t2
                    font.pixelSize: 14
                }
            }
            PanelText {
                objectName: "companion-current-title"
                width: parent.width
                wrapMode: Text.Wrap
                maximumLineCount: 2
                elide: Text.ElideRight
                text: panel.sel.title || ""
                font.pixelSize: 22
                font.weight: Font.DemiBold
            }
            PanelText {
                width: parent.width
                wrapMode: Text.Wrap
                maximumLineCount: panel.compact ? 3 : 9
                elide: Text.ElideRight
                lineHeight: 1.1
                text: panel.sel.how || ""
                color: Theme.t2
            }
            PanelText {
                visible: !!panel.sel.need
                text: "You need: " + (panel.sel.need || "")
                color: Theme.light ? "#8A6100" : "#F5C84B"
                font.pixelSize: 14
            }
            Row {
                width: parent.width
                spacing: 8
                PanelButton {
                    objectName: "companion-got-it"
                    width: parent.width - 8 - skipButton.width
                    height: 52
                    label: panel.sel.done ? "Collected. Undo?" : "Got it"
                    fontSize: 17
                    bold: true
                    color: panel.sel.done ? Theme.card3 : Theme.accent
                    ink: panel.sel.done ? Theme.t1 : Theme.accentInk
                    onClicked: panel.model.gotIt()
                }
                PanelButton {
                    id: skipButton
                    objectName: "companion-skip"
                    width: 84; height: 52
                    label: "Skip"
                    onClicked: panel.model.skip()
                }
            }
        }
    }

    // --- list ---------------------------------------------------------------------------
    ListView {
        id: listView
        objectName: "companion-list"
        visible: panel.list
        x: panel.side
        width: header.width
        anchors { top: card.bottom; topMargin: 12; bottom: hideButton.top; bottomMargin: 10 }
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        reuseItems: true
        model: panel.list ? panel.model : null
        function reveal() {
            const row = panel.model.currentRow
            if (row >= 0) positionViewAtIndex(row, ListView.Contain)
        }
        onModelChanged: Qt.callLater(reveal)
        Connections {
            target: panel.model
            enabled: panel.list
            function onCurrentChanged() { Qt.callLater(listView.reveal) }
        }
        delegate: Rectangle {
            id: row
            required property bool header
            required property string itemId
            required property string title
            required property bool done
            required property bool isCurrent
            required property int remaining
            width: listView.width - 10
            height: header ? 40 : Math.max(48, rowTitle.implicitHeight + 14)
            radius: 10
            color: isCurrent ? Theme.card3 : "transparent"
            Rectangle {
                visible: !row.header
                x: 11
                anchors.verticalCenter: parent.verticalCenter
                width: 26; height: 26; radius: 7
                color: row.done ? Theme.accent : "transparent"
                border.width: 2
                border.color: row.done ? Theme.accent : Theme.t3
                PanelText {
                    anchors.centerIn: parent
                    visible: row.done
                    text: "\u2713"
                    color: Theme.accentInk
                    font.weight: Font.Bold
                }
            }
            PanelText {
                id: rowTitle
                x: row.header ? 8 : 48
                anchors.verticalCenter: parent.verticalCenter
                anchors.verticalCenterOffset: row.header ? 4 : 0
                width: parent.width - x - (row.header ? leftText.width + 16 : 8)
                wrapMode: row.header ? Text.NoWrap : Text.Wrap
                elide: row.header ? Text.ElideRight : Text.ElideNone
                text: row.title
                color: row.header ? Theme.t2 : row.done ? Theme.t3 : Theme.t1
                font.pixelSize: row.header ? 14 : 16
                font.weight: row.header ? Font.DemiBold : Font.Normal
                font.strikeout: !row.header && row.done
            }
            PanelText {
                id: leftText
                visible: row.header
                anchors { right: parent.right; rightMargin: 8; verticalCenter: rowTitle.verticalCenter }
                text: row.remaining > 0 ? row.remaining + " left" : "All done"
                color: Theme.t2
                font.pixelSize: 14
            }
            MouseArea {
                anchors.fill: parent
                enabled: !row.header
                onClicked: mouse => mouse.x < 48 ? panel.model.toggle(row.itemId) : panel.model.select(row.itemId)
            }
        }
        VScrollBar {
            id: listBar
            anchors { right: parent.right; top: parent.top; bottom: parent.bottom }
            orientation: Qt.Vertical
            size: listView.visibleArea.heightRatio
            position: listView.visibleArea.yPosition
            onPositionChanged: if (pressed) listView.contentY = listView.originY + position * listView.contentHeight
        }
    }
    PanelButton {
        id: hideButton
        objectName: "companion-hide-done"
        visible: panel.list
        x: panel.side
        y: panel.height - height - 16
        width: header.width
        color: Theme.card2
        label: panel.model.hideDone ? "Show collected" : "Hide collected"
        onClicked: panel.model.hideDone = !panel.model.hideDone
    }

    // --- 100 % ----------------------------------------------------------------------------
    Flickable {
        id: goalView
        objectName: "companion-goals"
        visible: panel.goals
        x: panel.side
        anchors { top: tabs.bottom; topMargin: 12; bottom: parent.bottom; bottomMargin: 16 }
        width: header.width
        clip: true
        contentHeight: goalColumn.height
        boundsBehavior: Flickable.StopAtBounds
        Column {
            id: goalColumn
            width: goalView.width - 10
            spacing: 6
            PanelText {
                width: parent.width - 24
                x: 12
                wrapMode: Text.Wrap
                text: "Already started? Type the numbers from the game's Progress menu."
                color: Theme.t2
                font.pixelSize: 14
                bottomPadding: 6
            }
            Repeater {
                model: panel.model.goalGroups.length
                delegate: Column {
                    id: group
                    required property int index
                    readonly property var info: panel.model.goalGroups[index]
                    width: goalColumn.width
                    bottomPadding: 12
                    PanelText {
                        x: 12
                        height: 28
                        text: group.info.name
                        color: Theme.t2
                        font.pixelSize: 14
                        font.weight: Font.DemiBold
                    }
                    Repeater {
                        // By number, not by value: the row being typed in must survive the change.
                        model: group.info.rows.length
                        delegate: Item {
                            id: goal
                            required property int index
                            readonly property var info: group.info.rows[index]
                            readonly property bool full: info.have >= info.need
                            readonly property bool money: info.unit === "$"
                            width: group.width
                            height: 46
                            PanelText {
                                x: 12
                                anchors.verticalCenter: parent.verticalCenter
                                width: field.x - 20
                                elide: Text.ElideRight
                                text: goal.info.name
                                color: goal.full ? Theme.t2 : Theme.t1
                            }
                            Rectangle {
                                id: field
                                anchors { right: parent.right; rightMargin: 82; verticalCenter: parent.verticalCenter }
                                width: goal.money ? 78 : 54
                                height: 32
                                radius: 7
                                color: Theme.card3
                                border.width: input.activeFocus ? 2 : 0
                                border.color: Theme.accent
                                TextInput {
                                    id: input
                                    objectName: "companion-goal-" + goal.info.id
                                    anchors { fill: parent; leftMargin: 6; rightMargin: 8 }
                                    horizontalAlignment: TextInput.AlignRight
                                    verticalAlignment: TextInput.AlignVCenter
                                    color: goal.full ? Theme.t2 : Theme.t1
                                    selectionColor: Theme.accent
                                    selectedTextColor: Theme.accentInk
                                    font.family: Theme.fontUi
                                    font.pixelSize: 15
                                    maximumLength: 9
                                    validator: RegularExpressionValidator { regularExpression: /[0-9]*/ }
                                    selectByMouse: true
                                    text: String(goal.info.have)
                                    onActiveFocusChanged: {
                                        if (activeFocus) selectAll()
                                        else {
                                            commit()
                                            deselect()
                                            text = Qt.binding(() => String(goal.info.have))
                                        }
                                    }
                                    function commit() {
                                        if (text !== "" && Number(text) !== goal.info.have)
                                            panel.model.setGoal(goal.info.id, Number(text))
                                    }
                                    Keys.onReturnPressed: panel.forceActiveFocus()
                                    Keys.onEnterPressed: panel.forceActiveFocus()
                                }
                            }
                            PanelText {
                                anchors { left: field.right; leftMargin: 8; verticalCenter: parent.verticalCenter }
                                text: "/ " + (goal.money ? "$" + goal.info.need / 1000 + "k" : goal.info.need + goal.info.unit)
                                color: Theme.t2
                                font.pixelSize: 14
                            }
                            Rectangle {
                                x: 12
                                anchors.bottom: parent.bottom
                                width: parent.width - 24
                                height: 3
                                radius: 1.5
                                color: Theme.card3
                                Rectangle {
                                    width: parent.width * Math.min(1, goal.info.have / goal.info.need)
                                    height: 3
                                    radius: 1.5
                                    color: goal.full ? Theme.t3 : Theme.accent
                                }
                            }
                        }
                    }
                }
            }
            PanelButton {
                objectName: "companion-auto-tick"
                width: parent.width
                color: Theme.card2
                label: "Tick automatically: " + (panel.model.autoTick ? "on" : "off")
                onClicked: panel.model.autoTick = !panel.model.autoTick
            }
            PanelText {
                x: 12
                width: parent.width - 24
                wrapMode: Text.Wrap
                bottomPadding: 6
                text: "Reads the game's pickup counter, top right in the picture. In the game, keep Progress Notifications on."
                color: Theme.t2
                font.pixelSize: 14
            }
            PanelButton {
                visible: !!panel.phone
                objectName: "companion-phone"
                width: parent.width
                color: Theme.card2
                label: "Use it on your phone"
                onClicked: { if (!panel.phone.on) panel.phone.on = true; panel.phoneShown = true }
            }
        }
        VScrollBar {
            anchors { right: parent.right; top: parent.top; bottom: parent.bottom }
            parent: goalView
            orientation: Qt.Vertical
            size: goalView.visibleArea.heightRatio
            position: goalView.visibleArea.yPosition
            onPositionChanged: if (pressed) goalView.contentY = position * goalView.contentHeight
        }
    }

    // --- a pickup read from the picture -------------------------------------------------------
    Rectangle {
        id: pickup
        objectName: "companion-pickup"
        readonly property var info: panel.model.pickup
        readonly property bool ask: info.state === "ask"
        visible: !!info.state
        x: 8
        width: panel.width - 16
        y: panel.height - height - 8
        height: pickupColumn.height + 28
        radius: 14
        color: Theme.popover
        border.width: 2
        border.color: Theme.accent
        MouseArea { anchors.fill: parent; onWheel: wheel => wheel.accepted = true }
        Column {
            id: pickupColumn
            x: 14; y: 14
            width: parent.width - 28
            spacing: 8
            PanelText {
                objectName: "companion-pickup-title"
                width: parent.width
                elide: Text.ElideRight
                font.weight: Font.DemiBold
                text: pickup.ask ? "Which one was it?" : "\u2713 " + (pickup.info.title || "")
            }
            PanelText {
                width: parent.width
                elide: Text.ElideRight
                color: Theme.t2
                font.pixelSize: 14
                text: (pickup.info.kind || "") + (pickup.info.count ? ", number " + pickup.info.count + " in the game" : "")
            }
            Repeater {
                model: pickup.ask ? pickup.info.choices : []
                delegate: PanelButton {
                    id: choice
                    required property var modelData
                    required property int index
                    objectName: "companion-pickup-choice-" + index
                    visible: index < (panel.compact ? 3 : 6)
                    width: pickupColumn.width
                    height: 44
                    fontSize: 15
                    label: modelData.title + " \u00b7 " + modelData.area
                    onClicked: panel.model.choosePickup(modelData.id)
                }
            }
            PanelText {
                visible: pickup.ask
                width: parent.width
                wrapMode: Text.Wrap
                color: Theme.t2
                font.pixelSize: 14
                text: "Not here? Tick it in the list or on the map."
            }
            Row {
                width: parent.width
                spacing: 8
                PanelButton {
                    objectName: "companion-pickup-undo"
                    visible: !pickup.ask
                    width: (parent.width - 8) / 2
                    height: 44
                    label: "Wrong one"
                    onClicked: panel.model.undoPickup()
                }
                PanelButton {
                    objectName: "companion-pickup-close"
                    width: pickup.ask ? parent.width : (parent.width - 8) / 2
                    height: 44
                    label: pickup.ask ? "Not now" : "OK"
                    color: Theme.card2
                    onClicked: panel.model.dismissPickup()
                }
            }
        }
    }

    // --- phone or tablet ----------------------------------------------------------------------
    Rectangle {
        objectName: "companion-phone-sheet"
        visible: panel.phoneShown && !!panel.phone
        anchors { left: parent.left; right: parent.right; top: header.bottom; bottom: parent.bottom; topMargin: 8 }
        color: panel.color
        MouseArea { anchors.fill: parent }
        Column {
            x: panel.side
            y: 8
            width: header.width
            spacing: 14
            PanelText {
                width: parent.width
                wrapMode: Text.Wrap
                text: "On your phone or tablet"
                font.pixelSize: 20
                font.weight: Font.DemiBold
            }
            PanelText {
                width: parent.width
                wrapMode: Text.Wrap
                color: Theme.t2
                text: !panel.phone ? "" : panel.phone.problem ? panel.phone.problem
                    : panel.phone.on ? "Scan this with the camera. The phone must be on the same home Wi-Fi as this PC. If Windows asks, allow Veyra on private networks."
                    : "The phone page is off."
            }
            Image {
                visible: !!panel.phone && panel.phone.on
                anchors.horizontalCenter: parent.horizontalCenter
                width: Math.min(parent.width, panel.compact ? 200 : 280)
                height: width
                smooth: false
                source: visible ? panel.phone.qrImage : ""
            }
            PanelText {
                visible: !!panel.phone && panel.phone.on
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WrapAnywhere
                text: visible ? panel.phone.address : ""
                font.pixelSize: 14
            }
            PanelText {
                visible: !!panel.phone && panel.phone.on
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                text: visible && panel.phone.phoneSeen ? "\u2713 Connected" : "Waiting for the phone\u2026"
                color: visible && panel.phone.phoneSeen ? Theme.accent : Theme.t2
            }
            PanelButton {
                objectName: "companion-phone-done"
                width: parent.width
                label: "Done"
                onClicked: panel.phoneShown = false
            }
            PanelButton {
                objectName: "companion-phone-switch"
                width: parent.width
                color: Theme.card2
                label: panel.phone && panel.phone.on ? "Turn the phone page off" : "Turn the phone page on"
                onClicked: panel.phone.on = !panel.phone.on
            }
        }
    }
}
