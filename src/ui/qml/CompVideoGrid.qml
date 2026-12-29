import QtQuick
import BiliQml

// 外层页面共用 Flickable 下拉滚动，因此本组件本身不可交互、height = 全量内容高度。
// 注意：GridView 一旦 height: contentHeight，它的 viewport 就等于整张表，内部
// 虚拟化完全失效，300 条数据会一次性创建 300 张封面卡片（CPU/内存/GPU 三重大头）。
// 这里保留与 GridView 一致的 cellWidth / cellHeight / 总高度几何，改用固定复用槽位池：
// 只实例化当前可视窗口（含上下 0.75 屏缓冲）内的行槽，滚动时仅移动池位置并换绑数据，
// 不销毁/重建卡片委托。
Item {
    id: grid
    property int minCellWidth: 168
    property bool varModel: false          // true: JS 数组（本地历史/收藏），false: C++ 列表模型
    property var model: null
    property int currentIndex: 0
    signal itemActivated(var video)

    readonly property int columns: Math.max(2, Math.floor(Math.max(1, width) / minCellWidth))
    readonly property int cellWidth: Math.floor(Math.max(1, width) / columns)
    readonly property int cellHeight: Math.round(cellWidth * 9 / 16) + Theme.px(58) + 10

    property int dataVersion: 0
    readonly property int count: totalCount()
    property var outerFlick: findOuterFlick()

    function totalCount() {
        if (!model)
            return 0
        if (varModel)
            return model.length !== undefined ? model.length : 0
        return model.count !== undefined ? model.count : 0
    }

    function findOuterFlick() {
        var p = grid.parent
        while (p) {
            if (p.flickableDirection !== undefined && p.contentY !== undefined
                    && p.contentItem !== undefined)
                return p
            p = p.parent
        }
        return null
    }

    function computeVisibleRows(extraDep) {
        const totalRows = Math.ceil(count / columns)
        if (totalRows <= 0)
            return { first: 0, last: -1 }
        const f = outerFlick
        const vh = f ? f.height : 1000
        let topInContent = 0
        if (f && f.contentItem) {
            const origin = grid.mapToItem(f.contentItem, 0, 0)
            topInContent = f.contentY - origin.y
        }
        const buf = Math.max(200, vh * 0.75)
        const first = Math.max(0, Math.floor((topInContent - buf) / Math.max(1, cellHeight)))
        const last = Math.min(Math.min(totalRows - 1,
                                      Math.ceil((topInContent + vh + buf) / Math.max(1, cellHeight))),
                              first + poolRows - 1)
        return { first: first, last: last }
    }

    // 固定池行数只随视口高度/单元尺寸变化，不随滚动位置变化，保证 Repeater 永不增删委托。
    readonly property int poolRows: {
        const vh = outerFlick ? outerFlick.height : 600
        const spanH = vh + 2 * Math.max(200, vh * 0.75)
        return Math.min(40, Math.ceil(spanH / Math.max(1, cellHeight)) + 2)
    }

    // 绑定显式读取所有影响可视窗口的属性（QML 依赖追踪只记录读取过的属性）
    readonly property var visibleRows: {
        computeVisibleRows([
            outerFlick ? outerFlick.contentY : 0,
            outerFlick ? outerFlick.height : 0,
            outerFlick ? outerFlick.contentX : 0,
            x, y, width, height, cellHeight, count, dataVersion, poolRows
        ])
    }

    readonly property int poolCount: poolRows * columns

    height: Math.ceil(count / columns) * cellHeight
    implicitHeight: height

    function videoFor(i) {
        if (i < 0 || i >= count || !model)
            return null
        if (varModel)
            return model[i] || null
        const m = model.get(i) || ({})
        return { bvid: m.bvid, cid: m.cid, title: m.title, cover: m.cover,
                 up: m.up, play: m.play, duration: m.duration }
    }

    Keys.onUpPressed: currentIndex = Math.max(0, currentIndex - columns)
    Keys.onDownPressed: currentIndex = Math.min(Math.max(0, count - 1), currentIndex + columns)
    Keys.onLeftPressed: currentIndex = Math.max(0, currentIndex - 1)
    Keys.onRightPressed: currentIndex = Math.min(Math.max(0, count - 1), currentIndex + 1)
    Keys.onReturnPressed: { const v = videoFor(currentIndex); if (v) grid.itemActivated(v) }
    Keys.onEnterPressed: { const v = videoFor(currentIndex); if (v) grid.itemActivated(v) }

    Connections {
        target: (!grid.varModel && grid.model) ? grid.model : null
        function onCountChanged() { grid.dataVersion++ }
        function onDataChanged(a, b, c) { grid.dataVersion++ }
        function onModelReset() { grid.dataVersion++ }
        function onRowsInserted(a, b, c) { grid.dataVersion++ }
        function onRowsRemoved(a, b, c) { grid.dataVersion++ }
    }

    Item {
        id: poolWindow
        y: 0

        Repeater {
            model: grid.poolCount
            delegate: Item {
                id: cell
                property int slot: index
                readonly property int slotRow: Math.floor(slot / grid.columns)
                // 环形槽位映射：仍在可视缓冲窗口内的行永远落在同一个固定槽位，
                // 滚动时这些行的 itemIndex 与 y 都不变，只有刚出窗/进窗的行换绑数据。
                readonly property int rowOffset: (slotRow - (grid.visibleRows.first % grid.poolRows) + grid.poolRows) % grid.poolRows
                property int itemIndex: (grid.visibleRows.first + rowOffset) * grid.columns + (slot % grid.columns)
                readonly property int absRow: grid.visibleRows.first + rowOffset

                x: (slot % grid.columns) * grid.cellWidth
                y: absRow * grid.cellHeight
                width: grid.cellWidth
                height: grid.cellHeight
                visible: itemIndex >= 0 && itemIndex < grid.count
                          && absRow >= grid.visibleRows.first && absRow <= grid.visibleRows.last

                property var videoData: {
                    grid.dataVersion // 订阅内容级 dataChanged 刷新
                    if (!cell.visible)
                        return ({})
                    return grid.videoFor(itemIndex) || ({})
                }

                CompVideoCard {
                    width: parent.width - 8
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.top: parent.top
                    video: cell.videoData
                    onClicked: grid.itemActivated(cell.videoData)
                }
            }
        }
    }
}
