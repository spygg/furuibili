import QtQuick
import QtQuick.Layouts
import BiliQml

// 首页：推荐 + 排行同页，用顶部「推荐 / 排行」切换。
// 排行原先占一个底部 tab，但和推荐流是同一类「看视频」的消费场景，
// 合到一页后底部能把位置让给「消息」，也和 B 站官方端的结构一致。
Item {
    id: page
    property bool wide: false
    signal videoRequested(string bvid)

    // 0 = 推荐流，1 = 排行榜
    property int mode: 0
    property bool initialized: false

    // 卡片最小宽度：按「页面实际宽度」分档，不看 wide。
    // 因为同一个进程里宽度会变：车机横屏 1828 → 6 列大卡、被系统分屏只剩 888 →
    // 4 列中卡、720 竖屏 → 3 列。用 wide（侧栏有没有）来分档会把分屏当成全屏，
    // 结果是「半个窗口里塞着大屏尺寸的卡片」。不按宽度分档则 720 宽会挤出 4 列
    // 160px 的小卡，标题和 UP 主全被截断。
    readonly property int cellMinWidth: width >= Theme.px(1000) ? Theme.px(262)
                                             : (width >= 640 ? Theme.px(204) : Theme.px(158))
    readonly property int sideMargin: wide ? 28 : Theme.margin
    readonly property int switchHeight: Theme.px(38)

    function ensureLoaded() {
        if (!initialized) {
            initialized = true
            Bili.refreshHome()
        }
    }

    // 分区快捷入口 / 外部调用：切到排行并选中分区
    property string pendingRankRid: "0"
    property bool hasPendingRankRid: false
    function selectRank(rid) {
        mode = 1
        pendingRankRid = rid ? String(rid) : "0"
        hasPendingRankRid = true
        if (rankLoader.item) {
            hasPendingRankRid = false
            rankLoader.item.selectRid(pendingRankRid)
        }
    }

    Component.onCompleted: ensureLoaded()
    onVisibleChanged: if (visible) ensureLoaded()

    Column {
        anchors.fill: parent
        spacing: 0

        // ---------------- 推荐 / 排行 切换 ----------------
        Item {
            width: parent.width
            height: page.switchHeight

            Row {
                x: page.sideMargin
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.px(8)

                Repeater {
                    model: [
                        { label: qsTr("推荐"), value: 0 },
                        { label: qsTr("排行"), value: 1 }
                    ]

                    delegate: Rectangle {
                        width: switchText.width + Theme.px(30)
                        height: Theme.px(32)
                        radius: height / 2
                        color: page.mode === modelData.value ? Theme.pink
                                                            : (switchMouse.pressed ? Theme.line
                                                                                   : Theme.card)
                        border.width: page.mode === modelData.value ? 0 : 1
                        border.color: Theme.line

                        Text {
                            id: switchText
                            anchors.centerIn: parent
                            text: modelData.label
                            color: page.mode === modelData.value ? "white" : Theme.text
                            font.pixelSize: Theme.px(12)
                            font.bold: page.mode === modelData.value
                        }

                        MouseArea {
                            id: switchMouse
                            anchors.fill: parent
                            onClicked: page.mode = modelData.value
                        }
                    }
                }
            }
        }

        StackLayout {
            width: parent.width
            height: parent.height - page.switchHeight
            currentIndex: page.mode

            // ---------------- 推荐流 ----------------
            Flickable {
                id: homeFlick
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
                    x: page.sideMargin
                    width: parent.width - x * 2
                    spacing: Theme.px(8)

                    CompBanner {
                        width: parent.width
                        visible: Bili.banners.length > 0
                        height: visible
                                // 横屏要同时受高度约束：车机 1920x720 只按宽度 0.27 算会得到
                                // 345px 高的 banner，一条就吃掉半屏，下面推荐位只剩一条边。
                                ? (page.wide
                                   ? Math.min(Theme.px(300), Math.round(parent.width * 0.27),
                                              Math.round(page.height * 0.40))
                                   : Math.min(Math.round(parent.width * 0.52),
                                              Math.round(page.height * 0.33)))
                                : 0
                        items: Bili.banners
                        onActivated: (video) => page.videoRequested(video.bvid)
                    }

                    // 分区快捷入口：点了直接切到排行并定位分区
                    Flickable {
                        width: parent.width
                        height: Theme.px(34)
                        contentWidth: chips.width
                        flickableDirection: Flickable.HorizontalFlick
                        clip: true
                        boundsBehavior: Flickable.StopAtBounds

                        Row {
                            id: chips
                            spacing: Theme.px(8)

                            Repeater {
                                model: [
                                    { label: qsTr("全站榜"), rid: "0" },
                                    { label: qsTr("动画"), rid: "1" },
                                    { label: qsTr("游戏"), rid: "4" },
                                    { label: qsTr("知识"), rid: "36" },
                                    { label: qsTr("音乐"), rid: "3" },
                                    { label: qsTr("科技"), rid: "188" },
                                    { label: qsTr("汽车"), rid: "223" }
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
                                        onClicked: page.selectRank(modelData.rid)
                                    }
                                }
                            }
                        }
                    }

                    // 热门推荐标题
                    Item {
                        width: parent.width
                        height: Theme.px(24)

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

            // ---------------- 排行榜 ----------------
            // 推进排行才实例化，首页启动时少建 18 个分类 + 榜单网格
            Loader {
                id: rankLoader
                active: page.mode === 1
                sourceComponent: Component {
                    PageRank {
                        wide: page.wide
                        onVideoRequested: (bvid) => page.videoRequested(bvid)
                    }
                }
                onLoaded: {
                    if (page.hasPendingRankRid) {
                        page.hasPendingRankRid = false
                        item.selectRid(page.pendingRankRid)
                    }
                }
            }
        }
    }
}
