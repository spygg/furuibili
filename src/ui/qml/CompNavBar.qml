import QtQuick
import BiliQml

Item {
    id: nav
    property bool wide: false
    property int current: 0
    signal selected(int index)

    readonly property var tabs: [
        { label: "首页", icon: "assets/ic_home.svg" },
        { label: "关注", icon: "assets/ic_star.svg" },
        { label: "消息", icon: "assets/ic_message.svg" },
        { label: "下载", icon: "assets/ic_download.svg" },
        { label: "我的", icon: "assets/ic_mine.svg" }
    ]

    Repeater {
        model: nav.tabs.length

        delegate: Item {
            width: nav.wide ? nav.width : nav.width / nav.tabs.length
            height: nav.wide ? Math.min(Theme.px(78), nav.height / nav.tabs.length)
                             : nav.height
            x: nav.wide ? 0 : index * width
            y: nav.wide ? index * height : 0

            Rectangle {
                anchors.fill: parent
                color: mouse.containsMouse ? Theme.bg : "transparent"
                radius: nav.wide ? Theme.radius : 0
            }

            Column {
                anchors.centerIn: parent
                spacing: nav.wide ? Theme.px(4) : Theme.px(3)

                Item {
                    width: Theme.px(24)
                    height: Theme.px(24)
                    anchors.horizontalCenter: parent.horizontalCenter

                    Glyph {
                        anchors.centerIn: parent
                        source: nav.tabs[index].icon
                        size: nav.wide ? Theme.px(24) : Theme.px(22)
                        color: nav.current === index ? Theme.pink : Theme.sub
                    }

                    // 角标：下载有任务 / 消息有未读时点一个小红点
                    Rectangle {
                        visible: (nav.tabs[index].label === "下载"
                                  && (Download.activeCount + Download.waitingCount) > 0)
                                 || (nav.tabs[index].label === "消息" && Bili.unreadTotal > 0)
                        width: Theme.px(7)
                        height: width
                        radius: width / 2
                        color: Theme.pink
                        anchors.right: parent.right
                        anchors.top: parent.top
                    }
                }

                Text {
                    text: nav.tabs[index].label
                    font.pixelSize: Theme.px(nav.wide ? 11 : 10)
                    color: nav.current === index ? Theme.pink : Theme.sub
                    anchors.horizontalCenter: parent.horizontalCenter
                }
            }

            MouseArea {
                id: mouse
                anchors.fill: parent
                hoverEnabled: true
                onClicked: {
                    // 导航是排障时最需要对照的一环：日志里能看到「点了哪个 tab」，
                    // 才能区分「点偏了」和「切了但页面没渲染」。
                    console.log("[nav] 导航切换 index=" + index + " label=" + nav.tabs[index].label)
                    nav.selected(index)
                }
            }
        }
    }
}
