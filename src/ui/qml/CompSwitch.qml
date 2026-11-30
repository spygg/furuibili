import QtQuick
import QtQuick.Controls
import BiliQml

Switch {
    id: control
    implicitWidth: Theme.px(46)
    implicitHeight: Theme.px(26)
    padding: 0
    spacing: 0

    indicator: Rectangle {
        implicitWidth: Theme.px(46)
        implicitHeight: Theme.px(26)
        x: 0
        y: (control.height - height) / 2
        radius: height / 2
        color: control.checked ? Theme.pink : Theme.line

        Rectangle {
            width: Theme.px(20)
            height: width
            radius: width / 2
            y: (parent.height - height) / 2
            x: control.checked ? parent.width - width - Theme.px(3) : Theme.px(3)
            color: "white"

            Behavior on x { NumberAnimation { duration: 140; easing.type: Easing.OutCubic } }
        }
    }

    contentItem: Item { }
}
