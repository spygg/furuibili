import QtQuick
import BiliQml

Item {
    id: page
    property bool wide: false
    signal videoRequested(string bvid)
    signal rankRequested(string rid)

    property bool initialized: false

    // 卡片最小宽度：车机横屏/桌面用大卡，720 宽竖屏用 3 列，手机用 2 列。
    // 不按宽度分档的话，720 宽会挤出 4 列 160px 的小卡，标题和 UP 主全被截断。
    readonly property int cellMinWidth: wide ? Theme.px(262)
                                             : (width >= 640 ? Theme.px(204) : Theme.px(158))

    function ensureLoaded() {
        if (!initialized) {
            initialized = true
            Bili.refreshHome()
        }
    }

    Component.onCompleted: ensureLoaded()
    onVisibleChanged: if (visible) ensureLoaded()

    Flickable {
        id: homeFlick
        anchors.fill: parent
        contentWidth: width
        contentHeight: column.height + Theme.px(28)
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        // 下滑到底自动加载下一页推荐（无限滚动）
        onAtYEndChanged: {
            if (atYEnd && Bili.homeHasMore && !Bili.homeLoading && Bili.recommend.count > 0)
                Bili.loadMoreHome()
        }

        Column {
            id: column
            x: page.wide ? 28 : Theme.margin
            width: parent.width - x * 2
            spacing: Theme.px(12)

            Item { width: 1; height: Theme.px(6) }

            CompBanner {
                width: parent.width
                visible: Bili.banners.length > 0
                height: visible
                        ? (page.wide
                           ? Math.min(Theme.px(300), Math.round(parent.width * 0.27))
                           : Math.min(Math.round(parent.width * 0.52),
                                      Math.round(page.height * 0.33)))
                        : 0
                items: Bili.banners
                onActivated: (video) => page.videoRequested(video.bvid)
            }

            // 分区快捷入口
            Flickable {
                width: parent.width
                height: Theme.px(40)
                contentWidth: chips.width
                flickableDirection: Flickable.HorizontalFlick
                clip: true
                boundsBehavior: Flickable.StopAtBounds

                Row {
                    id: chips
                    spacing: Theme.px(8)

                    Repeater {
                        model: [
                            { label: "全站榜", rid: "0" },
                            { label: "动画", rid: "1" },
                            { label: "游戏", rid: "4" },
                            { label: "知识", rid: "36" },
                            { label: "音乐", rid: "3" },
                            { label: "科技", rid: "188" },
                            { label: "汽车", rid: "223" }
                        ]

                        delegate: Rectangle {
                            width: chipText.width + Theme.px(26)
                            height: Theme.px(32)
                            radius: height / 2
                            color: chipMouse.pressed ? Theme.pinkSoft : Theme.card
                            border.width: 1
                            border.color: Theme.line

                            Text {
                                id: chipText
                                anchors.centerIn: parent
                                text: modelData.label
                                color: Theme.text
                                font.pixelSize: Theme.px(12)
                            }

                            MouseArea {
                                id: chipMouse
                                anchors.fill: parent
                                onClicked: page.rankRequested(modelData.rid)
                            }
                        }
                    }
                }
            }

            // 热门推荐标题
            Item {
                width: parent.width
                height: Theme.px(28)

                Text {
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("热门推荐")
                    color: Theme.text
                    font.pixelSize: Theme.px(16)
                    font.bold: true
                }

                Item {
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    width: refreshRow.width
                    height: refreshRow.height

                    Row {
                        id: refreshRow
                        spacing: Theme.px(3)

                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("换一换")
                            color: Theme.sub
                            font.pixelSize: Theme.px(11)
                        }
                        Glyph {
                            anchors.verticalCenter: parent.verticalCenter
                            source: "assets/ic_arrow.svg"
                            size: Theme.px(11)
                            color: Theme.sub
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        onClicked: Bili.refreshHome()
                    }
                }
            }

            CompVideoGrid {
                width: parent.width
                model: Bili.recommend
                minCellWidth: page.cellMinWidth
                onItemActivated: (video) => page.videoRequested(video.bvid)
            }

            CompLoading {
                width: parent.width
                running: Bili.homeLoading
                visible: Bili.recommend.count === 0 && Bili.homeLoading
                text: qsTr("正在加载推荐")
            }

            Item {
                width: parent.width
                height: Theme.px(80)
                visible: !Bili.homeLoading && Bili.recommend.count === 0

                Column {
                    anchors.centerIn: parent
                    spacing: Theme.px(10)

                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: qsTr("这里空空如也")
                        color: Theme.sub
                        font.pixelSize: Theme.px(13)
                    }

                    Rectangle {
                        anchors.horizontalCenter: parent.horizontalCenter
                        width: Theme.px(96)
                        height: Theme.px(32)
                        radius: height / 2
                        color: Theme.pink

                        Text {
                            anchors.centerIn: parent
                            text: qsTr("重新加载")
                            color: "white"
                            font.pixelSize: Theme.px(12)
                        }

                        MouseArea {
                            anchors.fill: parent
                            onClicked: Bili.refreshHome()
                        }
                    }
                }
            }

            // 无限滚动底部状态：加载中 / 到底提示
            Item {
                width: parent.width
                height: Theme.px(46)
                visible: Bili.recommend.count > 0

                Text {
                    anchors.centerIn: parent
                    text: Bili.homeLoading ? qsTr("正在加载更多推荐…")
                                           : (Bili.homeHasMore ? qsTr("继续下滑加载更多")
                                                               : qsTr("已经到底啦"))
                    color: Theme.sub
                    font.pixelSize: Theme.px(11)
                }
            }
        }
    }
}
