import QtQuick
import BiliQml

Item {
    id: nav
    property bool wide: false
    property int current: 0
    signal selected(int index)

    readonly property var tabs: [
        { label: "首页", icon: "assets/ic_home.svg" },
        { label: "排行", icon: "assets/ic_rank.svg" },
        { label: "搜索", icon: "assets/ic_search.svg" },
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

            // 选中指示
            Rectangle {
                visible: nav.current === index
                width: nav.wide ? Theme.px(4) : Theme.px(22)
                height: nav.wide ? Theme.px(22) : Theme.px(3)
                radius: width / 2
                color: Theme.pink
                x: nav.wide ? 2 : (parent.width - width) / 2
                y: nav.wide ? (parent.height - height) / 2 : 0
            }

            Column {
                anchors.centerIn: parent
                spacing: nav.wide ? Theme.px(4) : Theme.px(3)

                Glyph {
                    source: nav.tabs[index].icon
                    size: nav.wide ? Theme.px(24) : Theme.px(22)
                    color: nav.current === index ? Theme.pink : Theme.sub
                    anchors.horizontalCenter: parent.horizontalCenter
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
                onClicked: nav.selected(index)
            }
        }
    }
}
