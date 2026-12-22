import QtQuick
import QtQuick.Layouts

ColumnLayout {
    id: editor
    required property string namePrefix
    required property var params
    signal edited(string channel, real amount)
    spacing: 4

    Text {
        Layout.fillWidth: true
        text: qsTr("单帧保边降噪，可分别调节亮度颗粒和彩色噪点。")
        color: Theme.t3
        font.family: Theme.fontUi
        font.pixelSize: 11
        wrapMode: Text.WordWrap
    }

    component StrengthRow: VRow {
        id: row
        required property string channel
        property real fallback: 0
        readonly property real strength: editor.params[channel] ?? fallback
        value: Math.round(strength * 100) + "%"
        VSlider {
            objectName: editor.namePrefix + "-" + row.channel
            implicitWidth: 110
            from: 0
            to: 1
            stepSize: 0.01
            inputScale: 100
            value: row.strength
            valueFromModel: true
            resettable: true
            defaultValue: row.fallback
            onMoved: amount => editor.edited(row.channel, Math.round(amount * 100) / 100)
        }
    }

    StrengthRow { channel: "luma"; label: qsTr("亮度降噪"); fallback: 0.20 }
    StrengthRow { channel: "chroma"; label: qsTr("彩噪抑制"); fallback: 0.60 }

    // Single-frame clean-up: no frame of delay, GPU time only. All off by default.
    Text {
        Layout.fillWidth: true
        Layout.topMargin: 6
        text: qsTr("画面净化：只处理当前帧，不增加帧延迟。")
        color: Theme.t3
        font.family: Theme.fontUi
        font.pixelSize: 11
        wrapMode: Text.WordWrap
    }
    VRow {
        label: qsTr("锐利色彩边缘")
        hint: qsTr("按亮度重建 4:2:0 / 4:2:2 色度，减少红字和细线的颜色溢出")
        VSwitch {
            objectName: editor.namePrefix + "-sharpChroma"
            checked: (editor.params.sharpChroma ?? 0) >= 0.5
            onToggled: checked => editor.edited("sharpChroma", checked ? 1 : 0)
        }
    }
    VRow {
        label: qsTr("自动黑位校正")
        hint: qsTr("采集卡报错全/有限范围时自动纠正，避免黑色死黑或发灰")
        VSwitch {
            objectName: editor.namePrefix + "-autoRange"
            checked: (editor.params.autoRange ?? 0) >= 0.5
            onToggled: checked => editor.edited("autoRange", checked ? 1 : 0)
        }
    }
    StrengthRow { channel: "deblock"; label: qsTr("去块"); hint: qsTr("柔化串流画面平坦区域的 8×8 压缩方块") }
    StrengthRow { channel: "deband"; label: qsTr("去色带"); hint: qsTr("平滑天空、雾气和暗部渐变中的色带") }
    StrengthRow { channel: "sharpen"; label: qsTr("自适应锐化"); hint: qsTr("原分辨率对比度自适应锐化，细节越弱补得越多") }
    StrengthRow { channel: "devignette"; label: qsTr("去除暗角"); hint: qsTr("自动识别游戏在画面上下边缘叠加的暗角并提亮回去，不改动左右两侧；数值为去除比例") }
}
