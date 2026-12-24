import QtQuick
import BiliQml

Item {
    id: loading
    property bool running: true
    property string text: ""

    implicitWidth: Theme.px(70)
    implicitHeight: Theme.px(70)

    Item {
        id: ring
        width: Theme.px(26)
        height: Theme.px(26)
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: parent.top
        visible: loading.running

        Rectangle {
            anchors.fill: parent
            radius: width / 2
            color: "transparent"
            border.width: Theme.px(2.5)
            border.color: Theme.line
        }

        Canvas {
            id: arc
            anchors.fill: parent
            onPaint: {
                var ctx = getContext("2d")
                ctx.reset()
                ctx.strokeStyle = Theme.pink
                ctx.lineWidth = Theme.px(2.5)
                ctx.lineCap = "round"
                ctx.beginPath()
                ctx.arc(width / 2, height / 2, width / 2 - Theme.px(1.5),
                        -Math.PI / 2, Math.PI / 2)
                ctx.stroke()
            }
            Component.onCompleted: requestPaint()
        }

        RotationAnimator on rotation {
            from: 0
            to: 360
            duration: 900
            loops: Animation.Infinite
            // 不可见时别空转动画（如列表里隐藏的加载态）
            running: loading.running && loading.visible
        }
    }

    Text {
        anchors.top: ring.bottom
        anchors.topMargin: Theme.px(8)
        anchors.horizontalCenter: parent.horizontalCenter
        text: loading.text
        color: Theme.sub
        font.pixelSize: Theme.px(11)
        visible: text !== ""
    }
}
