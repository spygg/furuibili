import QtQuick
import BiliQml

Item {
    id: list
    property var model: null
    property bool loading: false
    property bool hasMore: true
    signal loadMore()

    implicitHeight: column.height

    Column {
        id: column
        width: parent.width
        spacing: Theme.px(14)

        Repeater {
            model: list.model

            delegate: Item {
                width: column.width
                height: row.height

                Row {
                    id: row
                    width: parent.width
                    spacing: Theme.px(10)

                    RoundedImage {
                        width: Theme.px(32)
                        height: Theme.px(32)
                        radius: width / 2
                        source: model.avatar ? Bili.cover(model.avatar, 96) : ""
                        fillMode: Image.PreserveAspectCrop
                    }

                    Column {
                        width: parent.width - Theme.px(42)
                        spacing: Theme.px(3)

                        Text {
                            text: model.uname || ""
                            color: Theme.sub
                            font.pixelSize: Theme.px(11)
                        }

                        Text {
                            width: parent.width
                            text: model.content || ""
                            color: Theme.text
                            font.pixelSize: Theme.px(13)
                            wrapMode: Text.Wrap
                            lineHeight: 1.4
                        }

                        Text {
                            text: (model.ctime || "") + "   ·   " + (model.like || "0") + " 赞"
                            color: Theme.faint
                            font.pixelSize: Theme.px(10)
                        }
                    }
                }
            }
        }

        Item {
            width: parent.width
            height: Theme.px(36)
            visible: list.hasMore

            Rectangle {
                anchors.centerIn: parent
                width: Theme.px(110)
                height: Theme.px(30)
                radius: height / 2
                color: mouse.pressed ? Theme.line : Theme.bg

                Text {
                    anchors.centerIn: parent
                    text: list.loading ? qsTr("加载中…") : qsTr("查看全部评论")
                    color: Theme.sub
                    font.pixelSize: Theme.px(11)
                }

                MouseArea {
                    id: mouse
                    anchors.fill: parent
                    enabled: !list.loading
                    onClicked: if (!list.loading) list.loadMore()
                }
            }
        }
    }
}
