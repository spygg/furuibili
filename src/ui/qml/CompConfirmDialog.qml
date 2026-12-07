import QtQuick
import QtQuick.Controls
import BiliQml

// 通用确认弹窗：退出登录这类需要二次确认的操作复用它，
// 不直接把动作挂在按钮上，避免误触。
Popup {
    id: dialog
    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(Theme.px(320), (parent ? parent.width : Theme.px(360)) - Theme.px(48))
    height: dialogColumn.implicitHeight + Theme.px(36)
    padding: Theme.px(18)
    modal: true
    dim: true
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    property string title: qsTr("确认操作")
    property string message: ""
    property string confirmText: qsTr("确定")
    property string cancelText: qsTr("取消")

    signal confirmed()

    background: Rectangle {
        radius: Theme.radius
        color: Theme.card
        border.width: 1
        border.color: Theme.line
    }

    contentItem: Column {
        id: dialogColumn
        width: parent.width
        spacing: Theme.px(10)

        Text {
            width: parent.width
            text: dialog.title
            color: Theme.text
            font.pixelSize: Theme.px(15)
            font.bold: true
            wrapMode: Text.Wrap
        }

        Text {
            width: parent.width
            visible: text.length > 0
            text: dialog.message
            color: Theme.sub
            font.pixelSize: Theme.px(12)
            wrapMode: Text.Wrap
            lineHeight: 1.4
        }

        Item { width: 1; height: Theme.px(2) }

        Row {
            width: parent.width
            spacing: Theme.px(10)

            Rectangle {
                width: (parent.width - parent.spacing) / 2
                height: Theme.px(38)
                radius: height / 2
                color: Theme.bg
                border.width: 1
                border.color: Theme.line

                Text {
                    anchors.centerIn: parent
                    text: dialog.cancelText
                    color: Theme.text
                    font.pixelSize: Theme.px(13)
                }

                MouseArea {
                    anchors.fill: parent
                    onClicked: dialog.close()
                }
            }

            Rectangle {
                width: (parent.width - parent.spacing) / 2
                height: Theme.px(38)
                radius: height / 2
                color: Theme.pink

                Text {
                    anchors.centerIn: parent
                    text: dialog.confirmText
                    color: "white"
                    font.pixelSize: Theme.px(13)
                    font.bold: true
                }

                MouseArea {
                    anchors.fill: parent
                    onClicked: {
                        dialog.close()
                        dialog.confirmed()
                    }
                }
            }
        }
    }
}
