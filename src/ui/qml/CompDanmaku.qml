import QtQuick
import QtQuick.Window
import BiliQml

// 弹幕层：按播放进度把弹幕“投放”到空闲轨道，靠 QML 动画从右往左滚动
Item {
    id: dmLayer

    property var items: []
    property real positionMs: 0
    property bool playing: false
    property bool active: true
    // 切后台/锁屏后窗口不再 active：停止 30Hz 时钟与推进，回前台再继续
    readonly property bool onStage: Window.window ? Window.window.active : true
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
    // 主动弹幕时间轴（毫秒）：所有弹幕共用同一时钟和 20Hz 定时器，代替
    // 每条弹幕各自一个 NumberAnimation，避免视频 25/30fps 时 QML 动画
    // 仍按 60fps 驱动整窗重绘。暂停时定时器停止，弹幕也随之停住。
    // 相位按真实时间 dt 推进，所以降到 20Hz 不影响弹幕速度，只是把
    // 所有 delegate 的 x 绑定重算与描边文字重绘从 30 次/秒降到 20 次/秒。
    property double phase: 0
    property double lastTick: 0

    Timer {
        id: ticker
        interval: 50
        repeat: true
        running: dmLayer.playing && dmLayer.active && dmLayer.onStage && dm.count > 0
        onRunningChanged: dmLayer.lastTick = running ? Date.now() : 0
        onTriggered: {
            var now = Date.now()
            var dt = now - dmLayer.lastTick
            dmLayer.lastTick = now
            // 卡顿/切后台后单次最多推进 100ms，避免弹幕瞬移
            dmLayer.phase += Math.max(0, Math.min(100, dt))
        }
    }

    function resetTo(sec) {
        dm.clear()
        laneEnd = []
        cursor = 0
        var list = dmLayer.items
        while (cursor < list.length && list[cursor].t < sec - 0.2)
            cursor++
        lastPos = sec
    }

    function spawn(item) {
        // 同屏上限跟随轨道数：Text.Outline 描边文字是最贵的 QML 渲染项，
        // 之前固定 100 条在 10 轨的手机上会挤到每轨 10 条重叠，既糊又费 CPU。
        // 每轨最多 2 条、整体不超过 48 条，观感接近官方且大幅降低渲染负载。
        if (dm.count >= Math.min(48, dmLayer.laneCount * 2))
            return

        var lc = dmLayer.laneCount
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
        dmLayer.uidSeq++
        dm.append({
            "uid": dmLayer.uidSeq,
            "text": text,
            "color": item.color || "#FFFFFF",
            "mode": item.mode || 1,
            "lane": lane
        })
    }

    function advance() {
        if (!active || !onStage || items.length === 0)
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
            font.pixelSize: dmLayer.fontSize
            font.bold: true
            style: Text.Outline
            styleColor: "#66000000"
            opacity: dmLayer.textOpacity
            visible: dmLayer.active
            width: contentWidth

            property real lineHeight: dmLayer.laneHeight
            property real startPhase: 0
            property real duration: 1
            property real startX: dmLayer.width
            property real endX: -itemText.width - 4
            y: model.mode === 5
               ? Math.max(0, dmLayer.height - (model.lane + 1) * lineHeight)
               : Math.min(dmLayer.height - lineHeight, model.lane * lineHeight + 3)
            // 组件刚创建、父层还没完成布局时 width 可能尚未确定；
            // 直接绑定 undefined 会刷 QML 警告，兜底成 0 由随后的布局接管。
            x: {
                if (model.mode !== 1)
                    return Math.max(0, (dmLayer.width - (width || 0)) / 2)
                var p = Math.max(0, Math.min(1, (dmLayer.phase - startPhase) / duration))
                return startX + (endX - startX) * p
            }

            Timer {
                id: life
                repeat: false
                // 暂停/切后台时停止生命周期计时，恢复播放后再继续；
                // 否则弹幕会在暂停期间被悄悄删掉，恢复后时间轴断档
                running: dmLayer.playing && dmLayer.active && dmLayer.onStage
                onTriggered: dmLayer.removeByUid(model.uid)
            }

            Component.onCompleted: {
                startPhase = dmLayer.phase
                if (model.mode === 1) {
                    var distance = dmLayer.width + itemText.width
                    var pxPerSecond = (dmLayer.width / 7.5) * Math.max(0.5, dmLayer.speed)
                    duration = Math.max(2500, distance / pxPerSecond * 1000)
                    startX = dmLayer.width
                    endX = -itemText.width - 4
                    life.interval = duration + 80
                } else {
                    life.interval = 4200
                }
            }
        }
    }
}
