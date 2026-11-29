import QtQuick
import QtQuick.Controls
import QtQuick.Window
import QtMultimedia
import BiliQml

Item {
    id: page
    property string bvid: ""

    property var info: ({})
    property var pages: []
    property int pageIndex: 0
    property int commentPage: 0
    property bool fullscreen: false
    property bool controlsVisible: true
    property var danmakuItems: []
    property real posMs: 0
    property real durMs: 0
    property string qualityName: "720P"
    property int currentQn: 64
    property bool favorite: false
    property bool descExpanded: false
    property real pendingSeek: -1

    signal backRequested()

    readonly property bool wide: width >= 900 && !fullscreen
    readonly property real playerWidth: fullscreen ? width : (wide ? Math.round(width * 0.66) : width)
    readonly property real playerHeight: fullscreen
                                         ? height
                                         : Math.min(Math.round(playerWidth * 9 / 16),
                                                    wide ? height - Theme.px(20) : Math.round(height * 0.6))
    readonly property var currentPage: (pages && pages.length > pageIndex) ? pages[pageIndex] : null

    onBvidChanged: if (bvid !== "") Bili.loadVideo(bvid)

    // ---------------- 播放器 ----------------
    MediaPlayer {
        id: player
        audioOutput: AudioOutput { id: audioOutput; volume: 1.0 }
        videoOutput: videoOut

        onPositionChanged: page.posMs = position
        onDurationChanged: page.durMs = duration

        // 自动播放（onPlayResolved / autoPlay）不走 togglePlay()，不会调用
        // pokeControls()，导致 hideTimer 从没启动、控制层（含中间播放键）常驻不隐藏。
        // 进入播放态时统一启动一次隐藏计时，手动播放时重复 restart 也无副作用。
        onPlaybackStateChanged: {
            if (playbackState === MediaPlayer.PlayingState)
                page.pokeControls()
        }

        onMediaStatusChanged: {
            if (mediaStatus === MediaPlayer.LoadedMedia) {
                if (page.pendingSeek > 0) {
                    player.setPosition(page.pendingSeek)
                    page.pendingSeek = -1
                }
                if (Settings.autoPlay || page.posMs > 0)
                    player.play()
            } else if (mediaStatus === MediaPlayer.EndOfMedia) {
                page.onPlaybackEnded()
            }
        }

        onErrorOccurred: (error, errorString) => console.log("[player]", errorString)
    }

    Connections {
        target: Bili

        function onVideoReady(data) {
            if (data.bvid !== page.bvid)
                return
            page.info = data
            page.pages = data.pages || []
            page.favorite = Settings.isFavorite(data.bvid)
            Settings.addHistory({
                bvid: data.bvid,
                title: data.title,
                cover: data.cover,
                up: data.ownerName,
                play: data.view,
                duration: data.duration
            })
            page.commentPage = 1
            Bili.loadComments(data.aid, 1, 2)
            page.playPage(0)
        }

        function onPlayResolved(result) {
            if (result.bvid && result.bvid !== page.bvid)
                return
            var qn = result.qn
            var name = ""
            var list = result.qualities || []
            for (var i = 0; i < list.length; i++) {
                if (list[i].qn === qn)
                    name = list[i].name
            }
            if (name !== "")
                page.qualityName = name
            page.currentQn = qn
            if (page.posMs > 2000)
                page.pendingSeek = page.posMs

            player.source = result.url
            player.play()
        }

        function onDanmakuReady(items) {
            page.danmakuItems = items
        }

        function onErrorOccurred(message) {
            page.showToast(message)
        }
    }

    function playPage(index) {
        if (!pages || index < 0 || index >= pages.length)
            return
        pageIndex = index
        posMs = 0
        durMs = 0
        danmakuItems = []
        player.stop()
        Bili.resolvePlay(page.bvid, pages[index].cid, Settings.quality)
        if (Settings.danmakuEnabled)
            Bili.loadDanmaku(pages[index].cid)
    }

    function onPlaybackEnded() {
        if (pages && pageIndex + 1 < pages.length) {
            playPage(pageIndex + 1)
        } else {
            controlsVisible = true
        }
    }

    function togglePlay() {
        if (player.playbackState === MediaPlayer.PlayingState)
            player.pause()
        else
            player.play()
        pokeControls()
    }

    function seekTo(ms) {
        player.setPosition(Math.max(0, ms))
        posMs = Math.max(0, ms)
        pokeControls()
    }

    function toggleFullscreen() {
        fullscreen = !fullscreen
        controlsVisible = true
        if (Qt.platform.os === "android") {
            var win = page.Window.window
            if (win)
                win.contentOrientation = fullscreen ? Qt.LandscapeOrientation : Qt.PrimaryOrientation
        }
    }

    function pokeControls() {
        controlsVisible = true
        hideTimer.restart()
    }

    function showToast(message) {
        toast.text = message
        toast.opacity = 1
        toastTimer.restart()
    }

    Timer {
        id: hideTimer
        interval: 3800
        onTriggered: {
            if (player.playbackState === MediaPlayer.PlayingState && !seekDragging)
                page.controlsVisible = false
        }
    }

    Timer {
        id: toastTimer
        interval: 2200
        onTriggered: toast.opacity = 0
    }

    property bool seekDragging: false

    Rectangle {
        anchors.fill: parent
        color: Theme.bg
    }

    // 宽屏时左半屏做影院底色，右半屏保持浅色信息面板
    Rectangle {
        visible: page.wide || page.fullscreen
        x: 0
        y: 0
        width: page.fullscreen ? page.width : page.playerWidth
        height: page.height
        color: "#0B0B10"
    }

    // ---------------- 播放区 ----------------
    Item {
        id: playerShell
        x: 0
        y: page.wide ? Math.round((page.height - page.playerHeight) / 2) : 0
        width: page.playerWidth
        height: page.playerHeight

        Rectangle {
            anchors.fill: parent
            color: "#000000"
        }

        VideoOutput {
            id: videoOut
            anchors.fill: parent
            fillMode: VideoOutput.PreserveAspectFit
        }

        CompDanmaku {
            anchors.fill: parent
            anchors.topMargin: Theme.px(page.fullscreen ? 44 : 26)
            anchors.bottomMargin: Theme.px(54)
            items: page.danmakuItems
            positionMs: page.posMs
            playing: player.playbackState === MediaPlayer.PlayingState
            active: Settings.danmakuEnabled && page.danmakuItems.length > 0
            textOpacity: Settings.danmakuOpacity
            fontSize: Theme.px(Settings.danmakuFontSize)
        }

        // 点击切换控制层
        MouseArea {
            anchors.fill: parent
            onClicked: {
                page.controlsVisible = !page.controlsVisible
                if (page.controlsVisible)
                    page.pokeControls()
            }
            onDoubleClicked: page.toggleFullscreen()
        }

        // 未开始播放时的提示
        CompLoading {
            anchors.centerIn: parent
            running: Bili.playLoading
            visible: player.playbackState !== MediaPlayer.PlayingState && Bili.playLoading
            text: qsTr("正在解析视频流")
        }

        CompPlayerBar {
            anchors.fill: parent
            playing: player.playbackState === MediaPlayer.PlayingState
            posMs: page.posMs
            durMs: page.durMs
            danmakuOn: Settings.danmakuEnabled
            fullscreen: page.fullscreen
            title: page.wide || page.fullscreen ? (page.info.title || "") : ""
            qualityName: page.qualityName
            controlsVisible: page.controlsVisible
            showQuality: true

            onTogglePlay: page.togglePlay()
            onSeekTo: (ms) => {
                page.seekDragging = true
                page.seekTo(ms)
                page.seekDragging = false
            }
            onToggleDanmaku: Settings.danmakuEnabled = !Settings.danmakuEnabled
            onQualityClicked: qualityPopup.open()
            onFullscreenClicked: page.toggleFullscreen()
            onBackClicked: page.toggleFullscreen()
        }
    }

    // 普通模式返回按钮。
    //
    // 曾把它放在 playerShell 里，宽屏时播放器是垂直居中的，按钮于是跟着漂到
    // 屏幕中部（1200x820 下 y≈131），又和播放器标题叠在一起 —— 看起来就像
    // 「这页没有返回按钮」。固定锚到页面左上角，任何尺寸下都在同一个位置。
    Item {
        id: backButton
        z: 20
        visible: !page.fullscreen
        width: Theme.px(40)
        height: Theme.px(40)
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.margins: Theme.px(12)

        Rectangle {
            anchors.fill: parent
            radius: width / 2
            // 35% 黑压在深色视频画面上几乎看不出圆底（实测真机/模拟器都一样），
            // 弹幕滚到左上角时按钮就像消失了一样：加深底色并补一圈半透明白描边。
            color: "#99000000"
            border.width: 1
            border.color: "#66FFFFFF"
        }

        Glyph {
            anchors.centerIn: parent
            source: "assets/ic_back.svg"
            size: Theme.px(20)
            color: "white"
        }

        MouseArea {
            anchors.fill: parent
            onClicked: page.backRequested()
        }
    }

    // ---------------- 信息区 ----------------
    Flickable {
        id: contentFlick
        x: page.wide ? page.playerWidth : 0
        y: page.wide ? 0 : page.playerHeight
        width: page.wide ? page.width - page.playerWidth : page.width
        height: page.wide ? page.height : page.height - page.playerHeight
        visible: !page.fullscreen
        contentWidth: width
        contentHeight: contentColumn.height + Theme.px(30)
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        Column {
            id: contentColumn
            x: page.wide ? Theme.px(18) : Theme.margin
            width: parent.width - x * 2
            spacing: Theme.px(12)

            Item { width: 1; height: Theme.px(4) }

            Text {
                width: parent.width
                text: page.info.title || qsTr("加载中…")
                color: Theme.text
                font.pixelSize: Theme.px(page.wide ? 17 : 16)
                font.bold: true
                wrapMode: Text.Wrap
                lineHeight: 1.35
            }

            // 统计
            Row {
                spacing: Theme.px(12)

                Text {
                    text: "▶ " + (page.info.view || "0")
                    color: Theme.sub
                    font.pixelSize: Theme.px(11)
                }
                Text {
                    text: qsTr("弹幕 %1").arg(page.info.danmaku || "0")
                    color: Theme.sub
                    font.pixelSize: Theme.px(11)
                }
                Text {
                    text: page.info.pubdate || ""
                    color: Theme.sub
                    font.pixelSize: Theme.px(11)
                }
            }

            // 操作
            Row {
                spacing: Theme.px(8)

                Rectangle {
                    width: Theme.px(84)
                    height: Theme.px(32)
                    radius: height / 2
                    color: page.favorite ? Theme.pinkSoft : Theme.card
                    border.width: 1
                    border.color: page.favorite ? Theme.pink : Theme.line

                    Row {
                        anchors.centerIn: parent
                        spacing: Theme.px(5)
                        Glyph {
                            source: "assets/ic_star.svg"
                            size: Theme.px(13)
                            color: page.favorite ? Theme.pink : Theme.sub
                            anchors.verticalCenter: parent.verticalCenter
                        }
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text: page.favorite ? qsTr("已收藏") : qsTr("收藏")
                            color: page.favorite ? Theme.pink : Theme.text
                            font.pixelSize: Theme.px(11)
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        onClicked: {
                            Settings.toggleFavorite({
                                bvid: page.info.bvid,
                                title: page.info.title,
                                cover: page.info.cover,
                                up: page.info.ownerName,
                                play: page.info.view,
                                duration: page.info.duration
                            })
                            page.favorite = !page.favorite
                            page.showToast(page.favorite ? qsTr("已加入收藏") : qsTr("已取消收藏"))
                        }
                    }
                }

                // 下载当前分P（走单文件 MP4 直链，带断点续传）
                Rectangle {
                    width: Theme.px(84)
                    height: Theme.px(32)
                    radius: height / 2
                    color: Theme.card
                    border.width: 1
                    border.color: Theme.line

                    Row {
                        anchors.centerIn: parent
                        spacing: Theme.px(5)
                        Glyph {
                            source: "assets/ic_download.svg"
                            size: Theme.px(13)
                            color: Theme.sub
                            anchors.verticalCenter: parent.verticalCenter
                        }
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("下载")
                            color: Theme.text
                            font.pixelSize: Theme.px(11)
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        onClicked: {
                            var p = page.currentPage
                            Download.enqueue({
                                bvid: page.bvid,
                                cid: p ? String(p.cid) : "",
                                title: page.info.title || "",
                                cover: page.info.cover || "",
                                up: page.info.ownerName || "",
                                pageTitle: (p && page.pages.length > 1) ? p.title : ""
                            }, page.currentQn > 0 ? page.currentQn : Settings.quality)
                        }
                    }
                }

                Rectangle {
                    width: Theme.px(84)
                    height: Theme.px(32)
                    radius: height / 2
                    color: Theme.card
                    border.width: 1
                    border.color: Theme.line

                    Row {
                        anchors.centerIn: parent
                        spacing: Theme.px(5)
                        Glyph {
                            source: "assets/ic_arrow.svg"
                            size: Theme.px(12)
                            color: Theme.sub
                            anchors.verticalCenter: parent.verticalCenter
                        }
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("分享")
                            color: Theme.text
                            font.pixelSize: Theme.px(11)
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        onClicked: {
                            var link = "https://www.bilibili.com/video/" + page.info.bvid
                            Settings.copyText(link)
                            page.showToast(qsTr("已复制链接"))
                        }
                    }
                }
            }

            // UP 主
            Rectangle {
                width: parent.width
                height: Theme.px(56)
                radius: Theme.radius
                color: Theme.card

                Row {
                    anchors.fill: parent
                    anchors.leftMargin: Theme.px(10)
                    anchors.rightMargin: Theme.px(10)
                    spacing: Theme.px(10)

                    RoundedImage {
                        width: Theme.px(36)
                        height: Theme.px(36)
                        radius: width / 2
                        anchors.verticalCenter: parent.verticalCenter
                        source: page.info.ownerFace ? Bili.cover(page.info.ownerFace, 96) : ""
                    }

                    Column {
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.px(2)
                        Text {
                            text: page.info.ownerName || qsTr("UP主")
                            color: Theme.text
                            font.pixelSize: Theme.px(13)
                        }
                        Text {
                            text: (page.info.tname || "") + "   ·   " + (page.info.like || "0") + " 赞"
                            color: Theme.faint
                            font.pixelSize: Theme.px(10)
                        }
                    }
                }
            }

            // 分P
            Item {
                width: parent.width
                height: page.pages.length > 1 ? pagesColumn.height : 0

                Column {
                    id: pagesColumn
                    width: parent.width
                    spacing: Theme.px(6)

                    Text {
                        text: qsTr("选集（%1）").arg(page.pages.length)
                        color: Theme.text
                        font.pixelSize: Theme.px(13)
                        font.bold: true
                    }

                    Grid {
                        id: pagesGrid
                        width: parent.width
                        columns: Math.max(1, Math.floor(width / Theme.px(160)))
                        spacing: Theme.px(6)

                        Repeater {
                            model: page.pages
                            delegate: Rectangle {
                                width: Math.floor((pagesGrid.width - (pagesGrid.columns - 1) * Theme.px(6))
                                                  / pagesGrid.columns)
                                height: Theme.px(32)
                                radius: Theme.radiusSmall
                                color: page.pageIndex === index ? Theme.pinkSoft : Theme.bg
                                border.width: 1
                                border.color: page.pageIndex === index ? Theme.pink : "transparent"

                                Text {
                                    anchors.fill: parent
                                    anchors.leftMargin: Theme.px(8)
                                    anchors.rightMargin: Theme.px(8)
                                    verticalAlignment: Text.AlignVCenter
                                    text: "P" + modelData.index + "  " + (modelData.part || "")
                                    color: page.pageIndex === index ? Theme.pink : Theme.text
                                    font.pixelSize: Theme.px(11)
                                    elide: Text.ElideRight
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    onClicked: page.playPage(index)
                                }
                            }
                        }
                    }
                }
            }

            // 简介
            Column {
                width: parent.width
                spacing: Theme.px(5)
                visible: (page.info.desc || "") !== ""

                Text {
                    text: qsTr("简介")
                    color: Theme.text
                    font.pixelSize: Theme.px(13)
                    font.bold: true
                }

                Text {
                    width: parent.width
                    text: page.info.desc || ""
                    color: Theme.sub
                    font.pixelSize: Theme.px(12)
                    wrapMode: Text.Wrap
                    lineHeight: 1.45
                    maximumLineCount: page.descExpanded ? 1000 : 3
                    elide: Text.ElideRight
                    clip: true
                }

                Text {
                    text: page.descExpanded ? qsTr("收起") : qsTr("展开")
                    color: Theme.blue
                    font.pixelSize: Theme.px(11)
                    MouseArea {
                        anchors.fill: parent
                        anchors.margins: -6
                        onClicked: page.descExpanded = !page.descExpanded
                    }
                }
            }

            // 相关推荐
            Item {
                width: parent.width
                height: Theme.px(28)
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("相关推荐")
                    color: Theme.text
                    font.pixelSize: Theme.px(13)
                    font.bold: true
                }
            }

            Column {
                width: parent.width
                spacing: Theme.px(10)

                Repeater {
                    model: Bili.related
                    delegate: CompVideoCard {
                        width: contentColumn.width
                        horizontal: true
                        video: ({ bvid: model.bvid, cid: model.cid, title: model.title,
                                  cover: model.cover, up: model.up, play: model.play,
                                  duration: model.duration })
                        onClicked: page.bvid = model.bvid
                    }
                }
            }

            // 评论
            Item {
                width: parent.width
                height: Theme.px(30)
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("评论 %1").arg(page.info.reply || "")
                    color: Theme.text
                    font.pixelSize: Theme.px(13)
                    font.bold: true
                }
            }

            CompCommentList {
                width: parent.width
                model: Bili.comments
                loading: false
                hasMore: Bili.comments.count > 0 && Bili.comments.count < 60
                onLoadMore: {
                    page.commentPage++
                    Bili.loadComments(page.info.aid || 0, page.commentPage, 2)
                }
            }
        }
    }

    // Toast
    Rectangle {
        id: toast
        property string text: ""
        opacity: 0
        visible: opacity > 0.01
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: Theme.px(90)
        width: Math.min(parent.width - 80, label.width + Theme.px(28))
        height: Theme.px(34)
        radius: height / 2
        color: "#CC1F1F26"

        Text {
            id: label
            anchors.centerIn: parent
            text: toast.text
            color: "white"
            font.pixelSize: Theme.px(11)
        }

        Behavior on opacity { NumberAnimation { duration: 200 } }
    }

    // 画质选择
    Popup {
        id: qualityPopup
        x: Math.max(Theme.px(12), (page.width - width) / 2)
        y: Math.max(Theme.px(60), page.height - height - Theme.px(80))
        width: Theme.px(280)
        height: qualityList.height + Theme.px(52)
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        padding: 0

        background: Rectangle {
            radius: Theme.radius
            color: Theme.card
        }

        Column {
            id: qualityList
            width: parent.width
            spacing: 0

            Text {
                width: parent.width
                height: Theme.px(42)
                leftPadding: Theme.px(16)
                verticalAlignment: Text.AlignVCenter
                text: qsTr("选择清晰度")
                color: Theme.text
                font.pixelSize: Theme.px(13)
                font.bold: true
            }

            Repeater {
                model: Bili.qualityOptions
                delegate: Rectangle {
                    width: qualityList.width
                    height: Theme.px(40)
                    color: mouseArea.containsMouse ? Theme.bg : "transparent"

                    Text {
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.px(16)
                        anchors.verticalCenter: parent.verticalCenter
                        text: modelData.name
                        color: (page.qualityName === modelData.name) ? Theme.pink : Theme.text
                        font.pixelSize: Theme.px(12)
                    }

                    MouseArea {
                        id: mouseArea
                        anchors.fill: parent
                        hoverEnabled: true
                        onClicked: {
                            qualityPopup.close()
                            page.posMs = 0
                            player.stop()
                            Bili.resolvePlay(page.bvid, page.currentPage ? page.currentPage.cid : 0, modelData.qn)
                        }
                    }
                }
            }
        }
    }

    // 键盘 / 车机遥控
    focus: true

    Keys.onPressed: (event) => {
        if (event.key === Qt.Key_Space) {
            page.togglePlay()
            event.accepted = true
        } else if (event.key === Qt.Key_Left) {
            page.seekTo(page.posMs - 10000)
            event.accepted = true
        } else if (event.key === Qt.Key_Right) {
            page.seekTo(page.posMs + 10000)
            event.accepted = true
        } else if (event.key === Qt.Key_Back) {
            if (page.fullscreen)
                page.toggleFullscreen()
            else
                page.backRequested()
            event.accepted = true
        } else if (event.key === Qt.Key_Escape) {
            if (page.fullscreen)
                page.toggleFullscreen()
            else
                page.backRequested()
            event.accepted = true
        }
    }

    Component.onCompleted: forceActiveFocus()
}
