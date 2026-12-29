import QtQuick
import BiliQml

Item {
    id: page
    property bool wide: false
    property string currentRid: "0"
    property bool initialized: false
    readonly property int cellMinWidth: wide ? Theme.px(262)
                                             : (width >= 640 ? Theme.px(204) : Theme.px(158))

    signal videoRequested(string bvid)

    readonly property var categories: [
        { label: "全站", rid: "0" },
        { label: "动画", rid: "1" },
        { label: "番剧", rid: "13" },
        { label: "国创", rid: "168" },
        { label: "音乐", rid: "3" },
        { label: "舞蹈", rid: "129" },
        { label: "游戏", rid: "4" },
        { label: "知识", rid: "36" },
        { label: "科技", rid: "188" },
        { label: "运动", rid: "234" },
        { label: "汽车", rid: "223" },
        { label: "生活", rid: "160" },
        { label: "美食", rid: "211" },
        { label: "动物圈", rid: "217" },
        { label: "鬼畜", rid: "119" },
        { label: "影视", rid: "181" },
        { label: "娱乐", rid: "5" },
        { label: "时尚", rid: "155" }
    ]

    function ensureLoaded() {
        if (!initialized) {
            initialized = true
            Bili.loadRanking(currentRid)
        }
    }

    function selectRid(rid) {
        initialized = true
        currentRid = rid
        Bili.loadRanking(rid)
    }

    // 现在作为首页的一个子页存在：可见时才拉榜单，避免启动就多打一次接口
    onVisibleChanged: if (visible) ensureLoaded()

    Column {
        anchors.fill: parent
        spacing: 0

        // 分类
        Flickable {
            width: parent.width
            height: Theme.px(48)
            contentWidth: tabRow.width + (page.wide ? 56 : Theme.margin * 2)
            flickableDirection: Flickable.HorizontalFlick
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            contentX: 0

            Row {
                id: tabRow
                x: page.wide ? 28 : Theme.margin
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.px(8)

                Repeater {
                    model: page.categories

                    delegate: Rectangle {
                        width: tabText.width + Theme.px(24)
                        height: Theme.px(32)
                        radius: height / 2
                        color: page.currentRid === modelData.rid ? Theme.pink
                               : (tabMouse.pressed ? Theme.line : Theme.card)
                        border.width: page.currentRid === modelData.rid ? 0 : 1
                        border.color: Theme.line

                        Text {
                            id: tabText
                            anchors.centerIn: parent
                            text: modelData.label
                            color: page.currentRid === modelData.rid ? "white" : Theme.text
                            font.pixelSize: Theme.px(12)
                            font.bold: page.currentRid === modelData.rid
                        }

                        MouseArea {
                            id: tabMouse
                            anchors.fill: parent
                            onClicked: page.selectRid(modelData.rid)
                        }
                    }
                }
            }
        }

        // 榜单
        Flickable {
            width: parent.width
            height: parent.height - Theme.px(48)
            contentWidth: width
            contentHeight: contentColumn.height + Theme.px(30)
            clip: true
            boundsBehavior: Flickable.StopAtBounds

            Column {
                id: contentColumn
                x: page.wide ? 28 : Theme.margin
                width: parent.width - x * 2
                spacing: Theme.px(12)

                Item { width: 1; height: Theme.px(2) }

                CompVideoGrid {
                    width: parent.width
                    model: Bili.ranking
                    minCellWidth: page.cellMinWidth
                    onItemActivated: (video) => page.videoRequested(video.bvid)
                }

                CompLoading {
                    width: parent.width
                    running: Bili.rankingLoading
                    visible: Bili.rankingLoading && Bili.ranking.count === 0
                    text: qsTr("正在加载榜单")
                }
            }
        }
    }
}
