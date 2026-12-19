import QtQuick
import QtQuick.Layouts

VSubGroup {
    id: root
    property var bridge: veyra
    property string namePrefix: objectName
    Layout.fillWidth: true
    label: qsTr("补帧保护")
    expanded: true
    VRow {
        label: qsTr("剔除所有效果")
        hintBelow: true
        hint: qsTr("识别到的 HUD 显示原画，保留文字和准星的清晰度。只开画质增强时也可使用。")
        VSwitch {
            objectName: root.namePrefix + "-hud-all-effects"
            checked: root.bridge.hudAllEffects
            onToggled: checked => root.bridge.hudAllEffects = checked
        }
    }
    VRow {
        label: qsTr("GTA6 HUD 自动锁定")
        visible: root.bridge.hudAllEffects || root.bridge.fgBackendName !== "xess"
        hint: qsTr("自动识别画面中持续静止的文字和边缘。")
        VSwitch {
            objectName: root.namePrefix + "-hud-lock-switch"
            checked: root.bridge.hudLock
            onToggled: checked => root.bridge.hudLock = checked
        }
    }
    VRow {
        label: qsTr("GTA6 准心/HUD 保护")
        hint: qsTr("可自动识别中心准星，也可在指定区域内识别。")
        VSelect {
            objectName: root.objectName + "-mode"
            title: qsTr("GTA6 准心/HUD 保护")
            options: [
                {id:"0", label:qsTr("关闭")},
                {id:"1", label:qsTr("自动 · 画面中心")},
                {id:"2", label:qsTr("框内 · 手绘区域")}
            ]
            value: (options[root.bridge.hudProtect] || options[0]).label
            onPicked: id => root.bridge.hudProtect = Number(id)
        }
    }
    Loader {
        Layout.fillWidth: true
        active: root.bridge.hudProtect === 2
        visible: active
        sourceComponent: MaskEditor {
            bridge: root.bridge
            hud: true
            namePrefix: root.objectName
        }
    }
    VRow {
        label: qsTr("GTA6 游戏字幕防拖影")
        hint: qsTr("识别画面下方的内嵌字幕，补帧前清除字形，生成后贴回。")
        VSwitch {
            objectName: root.namePrefix + "-subtitle-hold"
            checked: root.bridge.subtitleHold === true
            onToggled: on => root.bridge.subtitleHold = on
        }
    }
    DynamicHudRow { backend: root.bridge; namePrefix: root.namePrefix }
    VRow {
        label: qsTr("补帧防闪烁")
        enabled: root.bridge.fgBackendName !== "xess"
        opacity: enabled ? 1 : 0.45
        hint: root.bridge.fgBackendName === "xess"
              ? qsTr("当前补帧方式（XeSS）不支持，切换其他补帧方式可用。")
              : qsTr("抑制 30 帧补帧移动时树叶、细纹理的明暗闪烁与发糊（SDR / HDR 均适用）。")
        VSwitch {
            objectName: root.namePrefix + "-fg-anti-flicker"
            checked: root.bridge.fgAntiFlicker === true
            onToggled: on => root.bridge.fgAntiFlicker = on
        }
    }
    // From jlrouzies-fr/Veyra-NRVideo 36c86a2a. Default off.
    VRow {
        label: qsTr("补帧高光稳定")
        enabled: root.bridge.fgBackendName !== "xess"
        opacity: enabled ? 1 : 0.45
        hint: root.bridge.fgBackendName === "xess"
              ? qsTr("当前补帧方式（XeSS）不支持，切换其他补帧方式可用。")
              : qsTr("限制补出帧中的高亮像素，使其不超出前后真实帧在同一位置的范围；减少树叶间 HDR 高光的闪烁。需要光流，开关会重建画面管线")
        VSwitch {
            objectName: root.namePrefix + "-fg-highlight-clamp"
            checked: root.bridge.fgHighlightClamp === true
            onToggled: on => root.bridge.fgHighlightClamp = on
        }
    }
    VRow {
        label: qsTr("强度")
        visible: root.bridge.fgHighlightClamp === true && root.bridge.fgBackendName !== "xess"
        hint: qsTr("越大越严格：0 只参考周围 3x3 像素，100 必须介于前后两帧之间")
        VSlider {
            objectName: root.namePrefix + "-fg-highlight-strength"
            implicitWidth: 110
            valueFromModel: true
            resettable: true; defaultValue: 50
            from: 0; to: 100; stepSize: 5
            value: root.bridge.fgHighlightStrength
            onMoved: value => root.bridge.fgHighlightStrength = Math.round(value)
        }
    }
    // From jlrouzies-fr/Veyra-NRVideo 5b08d375. Default off.
    VRow {
        label: qsTr("补帧细节匹配")
        enabled: root.bridge.fgBackendName !== "xess"
        opacity: enabled ? 1 : 0.45
        hint: root.bridge.fgBackendName === "xess"
              ? qsTr("当前补帧方式（XeSS）不支持，切换其他补帧方式可用。")
              : qsTr("补出的帧在缓慢移动时会丢失细节，画面一软一硬地闪烁（脉动）；恢复补出帧的细节，并在仍有差距处让真实帧稍微柔化，使两者一致。开关会重建画面管线")
        VSwitch {
            objectName: root.namePrefix + "-fg-detail-match"
            checked: root.bridge.fgDetailMatch === true
            onToggled: on => root.bridge.fgDetailMatch = on
        }
    }
    VRow {
        label: qsTr("强度")
        visible: root.bridge.fgDetailMatch === true && root.bridge.fgBackendName !== "xess"
        hint: qsTr("真实帧为配合补出帧而让出的细节比例：越大越不闪，但真实帧越软")
        VSlider {
            objectName: root.namePrefix + "-fg-detail-match-strength"
            implicitWidth: 110
            valueFromModel: true
            resettable: true; defaultValue: 70
            from: 0; to: 100; stepSize: 10
            value: root.bridge.fgDetailMatchStrength
            onMoved: value => root.bridge.fgDetailMatchStrength = Math.round(value)
        }
    }
}
