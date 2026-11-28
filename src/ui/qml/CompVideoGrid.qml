import QtQuick
import BiliQml

GridView {
    id: grid
    property int minCellWidth: 168
    property bool varModel: false          // true: JS 数组（本地历史/收藏），false: C++ 列表模型
    signal itemActivated(var video)

    readonly property int columns: Math.max(2, Math.floor(width / minCellWidth))

    cellWidth: Math.floor(width / columns)
    cellHeight: Math.round(cellWidth * 9 / 16) + Theme.px(58) + 10
    interactive: false
    boundsBehavior: Flickable.StopAtBounds
    height: contentHeight
    clip: false
    focus: true
    currentIndex: 0

    delegate: Item {
        id: cell
        width: grid.cellWidth
        height: grid.cellHeight

        property var videoData: grid.varModel
                                ? (modelData || ({}))
                                : ({ bvid: model.bvid, cid: model.cid, title: model.title,
                                     cover: model.cover, up: model.up, play: model.play,
                                     duration: model.duration })

        CompVideoCard {
            width: parent.width - 8
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: parent.top
            video: cell.videoData
            onClicked: grid.itemActivated(cell.videoData)
        }
    }

    Keys.onReturnPressed: if (currentItem && currentItem.videoData) grid.itemActivated(currentItem.videoData)
    Keys.onEnterPressed: if (currentItem && currentItem.videoData) grid.itemActivated(currentItem.videoData)
}
