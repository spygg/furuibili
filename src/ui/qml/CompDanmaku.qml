import QtQuick
import BiliQml

// 弹幕层：按播放进度把弹幕“投放”到空闲轨道，靠 QML 动画从右往左滚动
Item {
    id: layer

    property var items: []
    property real positionMs: 0
    property bool playing: false
    property bool active: true
    property real textOpacity: 0.92
    property int fontSize: 18
    property real speed: 1.0

    readonly property int laneCount: Math.max(3, Math.floor(height / (fontSize * 1.7)))
    readonly property real laneHeight: fontSize * 1.7

    clip: true
    visible: active

    ListModel { id: dm }

    property int cursor: 0
    property double lastPos: -1
    property var laneEnd: []
    property int uidSeq: 0

    function resetTo(sec) {
        dm.clear()
        laneEnd = []
        cursor = 0
        var list = layer.items
        while (cursor < list.length && list[cursor].t < sec - 0.2)
            cursor++
        lastPos = sec
    }

    function spawn(item) {
        if (dm.count > 100)
            return

        var lc = layer.laneCount
        var now = lastPos
        var lane = -1
        for (var i = 0; i < lc; i++) {
            if (laneEnd[i] === undefined || laneEnd[i] < now) {
                lane = i
                break
            }
        }
        if (lane < 0)
            return

        var text = String(item.text || "")
        if (text.length > 60)
            text = text.substring(0, 60)

        laneEnd[lane] = now + 7.0
        layer.uidSeq++
        dm.append({
            "uid": layer.uidSeq,
            "text": text,
            "color": item.color || "#FFFFFF",
            "mode": item.mode || 1,
            "lane": lane
        })
    }

    function advance() {
        if (!active || items.length === 0)
            return
        var pos = positionMs / 1000.0
        if (lastPos < 0 || pos < lastPos - 0.4 || pos > lastPos + 4) {
            resetTo(pos)
            return
        }
        while (cursor < items.length && items[cursor].t <= pos) {
            spawn(items[cursor])
            cursor++
        }
        lastPos = pos
    }

    function removeByUid(uid) {
        for (var i = dm.count - 1; i >= 0; i--) {
            if (dm.get(i).uid === uid) {
                dm.remove(i)
                return
            }
        }
    }

    onPositionMsChanged: advance()
    onItemsChanged: resetTo(positionMs / 1000.0)
    onActiveChanged: if (!active) dm.clear()
    onHeightChanged: laneEnd = []

    Repeater {
        model: dm

        delegate: Text {
            id: itemText
            text: model.text
            color: model.color
            font.pixelSize: layer.fontSize
            font.bold: true
            style: Text.Outline
            styleColor: "#66000000"
            opacity: layer.textOpacity
            visible: layer.active
            width: contentWidth

            property real lineHeight: layer.laneHeight
            y: model.mode === 5
               ? Math.max(0, layer.height - (model.lane + 1) * lineHeight)
               : Math.min(layer.height - lineHeight, model.lane * lineHeight + 3)
            x: layer.width

            NumberAnimation {
                id: slide
                target: itemText
                property: "x"
                running: false
                easing.type: Easing.Linear
            }

            Timer {
                id: life
                repeat: false
                onTriggered: layer.removeByUid(model.uid)
            }

            Component.onCompleted: {
                if (model.mode === 1) {
                    var distance = layer.width + itemText.width
                    var pxPerSecond = (layer.width / 7.5) * Math.max(0.5, layer.speed)
                    var duration = Math.max(2500, distance / pxPerSecond * 1000)
                    slide.from = layer.width
                    slide.to = -itemText.width - 4
                    slide.duration = duration
                    slide.start()
                    life.interval = duration + 80
                } else {
                    itemText.x = Math.max(0, (layer.width - itemText.width) / 2)
                    life.interval = 4200
                }
                life.start()
            }
        }
    }
}
