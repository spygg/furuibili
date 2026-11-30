import QtQuick
import QtQuick.Controls
import BiliQml

Slider {
    id: control
    implicitHeight: Theme.px(28)

    background: Rectangle {
        x: control.leftPadding
        y: (control.height - height) / 2
        width: control.availableWidth
        height: Theme.px(4)
        radius: height / 2
        color: Theme.line

        Rectangle {
            width: control.visualPosition * parent.width
            height: parent.height
            radius: height / 2
            color: Theme.pink
        }
    }

    handle: Rectangle {
        x: control.leftPadding + control.visualPosition * (control.availableWidth - width)
        y: (control.height - height) / 2
        width: Theme.px(18)
        height: width
        radius: width / 2
        color: "white"
        border.width: Theme.px(2)
        border.color: Theme.pink
    }
}
