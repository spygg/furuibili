import QtQuick
import BiliQml

// 播放器控制层（半透明渐变 + 底部控制条）
Item {
    id: bar
    property bool playing: false
    property real posMs: 0
    property real durMs: 0
    property bool fullscreen: false
    // 投屏进行中：投屏图标常亮
    property bool casting: false
    property string title: ""
    property string qualityName: "720P"
    // 当前视频倍速：1.0 显示「倍速」，非 1.0 粉色高亮显示具体值（官方同款）
    property real playbackRate: 1.0
    property bool controlsVisible: true
    property bool showQuality: true
    // 全屏底部栏「选集」按钮：多P或合集时显示，点击右侧滑出选集列表
    property bool showEpisodes: false
    // 播放模式：0=顺序 / 1=单集循环 / 2=列表循环（角标与亮度区分，见工具条按钮）
    property int playMode: 0
    // 沉浸式全屏下的安全区（dp）：状态栏被隐藏了，但挖孔/灵动岛还在，
    // 顶部按钮与底部工具条要让开它，否则标题被灵动岛压住、返回键点不到。
    // 非全屏时由调用方传 0（窗口本身已经让出系统栏）。
    property real safeTop: 0
    property real safeBottom: 0
    property real safeLeft: 0
    property real safeRight: 0

    signal togglePlay()
    signal seekTo(real ms)
    signal settingsClicked()
    signal speedClicked()
    signal qualityClicked()
    signal loopClicked()
    signal fullscreenClicked()
    signal backClicked()
    signal castClicked()
    signal episodesClicked()

    opacity: controlsVisible ? 1 : 0
    visible: opacity > 0.01
    Behavior on opacity { NumberAnimation { duration: 180 } }

    function timeText(ms) {
        if (!ms || ms < 0)
            ms = 0
        var total = Math.floor(ms / 1000)
        var h = Math.floor(total / 3600)
        var m = Math.floor((total % 3600) / 60)
        var s = total % 60
        var mm = (m < 10 ? "0" : "") + m
        var ss = (s < 10 ? "0" : "") + s
        return h > 0 ? (h + ":" + (m < 10 ? "0" + m : m) + ":" + ss) : (mm + ":" + ss)
    }

    // 诊断：全屏时把「播放条在窗口里的全局 y」打进日志。
    // 「顶部多出一条白边 / 标题被灵动岛压住」这类反馈，只有两个可能来源：
    //   1) 播放条自己按 safeTop 补多了 → 这里的 safeTop 与全局 y 一起看；
    //   2) 页面容器把整块内容推下去了 → 全局 y 明显大于 safeTop。
    // 没有这行日志就只能靠截图目测，很容易把 1) 和 2) 搞混。
    function logGeometry() {
        if (!fullscreen)
            return
        var p = bar.mapToItem(null, 0, 0)
        var w = bar.window ? bar.window.width : -1
        var h = bar.window ? bar.window.height : -1
        console.log("[安全区] 播放条 全局y=" + Math.round(p.y) + " 高=" + Math.round(bar.height)
                    + " safeTop=" + safeTop + " 窗口=" + w + "x" + h)
    }
    onSafeTopChanged: logGeometry()
    onFullscreenChanged: logGeometry()

    // 顶部渐变 + 返回
    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        // 渐变本身铺满（含挖孔那一条，画面不会露白），但内容整体下移 safeTop
        height: Theme.px(76) + bar.safeTop
        gradient: Gradient {
            GradientStop { position: 0.0; color: "#99000000" }
            GradientStop { position: 1.0; color: "#00000000" }
        }

        Row {
            anchors.fill: parent
            anchors.leftMargin: Theme.px(6) + bar.safeLeft
            anchors.topMargin: Theme.px(2) + bar.safeTop
            spacing: Theme.px(2)

            Item {
                width: Theme.px(44)
                height: Theme.px(44)
                visible: bar.fullscreen
                Glyph {
                    anchors.centerIn: parent
                    source: "assets/ic_back.svg"
                    size: Theme.px(22)
                    color: "white"
                }
                MouseArea { anchors.fill: parent; onClicked: bar.backClicked() }
            }

            Text {
                anchors.verticalCenter: parent.verticalCenter
                width: Math.min(implicitWidth, bar.width - Theme.px(120))
                text: bar.title
                color: "white"
                font.pixelSize: Theme.px(13)
                elide: Text.ElideRight
                visible: text !== ""
            }
        }
    }

    // 中间播放键已移除：
    // 它和底部工具条的播放/暂停完全重复，而控制层淡出有 180ms 的过渡，
    // 播放开始后那半秒里中央大按钮还悬在画面正中间，观感很脏。
    // 现在只保留底部工具条一处，点画面切换控制层显隐，逻辑更干净。

    // 底部渐变 + 控制条
    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        // 同理：渐变铺到屏幕底（手势条区域也盖住），内容整体上移 safeBottom，
        // 否则底部那排播放键会被三键导航条/手势条压住点不到
        height: Theme.px(78) + bar.safeBottom
        gradient: Gradient {
            GradientStop { position: 0.0; color: "#00000000" }
            GradientStop { position: 1.0; color: "#B3000000" }
        }

        Item {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.leftMargin: Theme.px(14) + bar.safeLeft
            anchors.rightMargin: Theme.px(14) + bar.safeRight
            anchors.bottomMargin: Theme.px(8) + bar.safeBottom
            height: Theme.px(54)

            // 进度条
            Item {
                id: seekBar
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: Theme.px(22)

                // ratio 必须保持绑定（跟随播放进度）；拖拽时写到 dragRatio，
                // 直接给有绑定的 ratio 赋值会永久破坏绑定，进度条之后不再走动。
                property real ratio: bar.durMs > 0 ? Math.min(1, bar.posMs / bar.durMs) : 0
                property real dragRatio: 0
                property bool dragging: false
                property real shownRatio: dragging ? dragRatio : ratio
                signal scrub(real r)

                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    width: parent.width
                    height: Theme.px(3)
                    radius: height / 2
                    color: "#55FFFFFF"
                }

                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    width: parent.width * seekBar.shownRatio
                    height: Theme.px(3)
                    radius: height / 2
                    color: Theme.pink
                }

                Rectangle {
                    width: Theme.px(11)
                    height: Theme.px(11)
                    radius: width / 2
                    color: "white"
                    anchors.verticalCenter: parent.verticalCenter
                    x: Math.max(0, Math.min(seekBar.width - width,
                                  seekBar.width * seekBar.shownRatio - width / 2))
                    visible: seekBar.dragging
                }

                MouseArea {
                    anchors.fill: parent
                    anchors.topMargin: -Theme.px(6)
                    anchors.bottomMargin: -Theme.px(6)
                    preventStealing: true
                    onPressed: (mouse) => {
                        seekBar.dragging = true
                        seekBar.dragRatio = Math.max(0, Math.min(1, mouse.x / seekBar.width))
                    }
                    onPositionChanged: (mouse) => {
                        if (seekBar.dragging)
                            seekBar.dragRatio = Math.max(0, Math.min(1, mouse.x / seekBar.width))
                    }
                    onReleased: {
                        var target = seekBar.dragRatio * bar.durMs
                        seekBar.dragging = false
                        bar.seekTo(target)
                    }
                    onCanceled: seekBar.dragging = false
                }
            }

            // 左：播放键 + 时间
            Row {
                anchors.left: parent.left
                anchors.bottom: parent.bottom
                height: Theme.px(30)
                spacing: Theme.px(8)

                Item {
                    width: Theme.px(30)
                    height: Theme.px(30)
                    Glyph {
                        anchors.centerIn: parent
                        source: bar.playing ? "assets/ic_pause.svg" : "assets/ic_play.svg"
                        size: Theme.px(18)
                        color: "white"
                    }
                    MouseArea { anchors.fill: parent; onClicked: bar.togglePlay() }
                }

                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: bar.timeText(bar.posMs) + " / " + bar.timeText(bar.durMs)
                    color: "#D9FFFFFF"
                    font.pixelSize: Theme.px(11)
                }
            }

            // 右：循环 / 播放设置 / 画质 / 全屏
            Row {
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: Theme.px(30)
                spacing: Theme.px(4)

                // 循环模式：顺序（半透明）→ 单集循环（角标1）→ 列表循环（全亮）
                Item {
                    width: Theme.px(34)
                    height: Theme.px(30)

                    Glyph {
                        anchors.centerIn: parent
                        source: "assets/ic_loop.svg"
                        size: Theme.px(18)
                        color: "white"
                        opacity: bar.playMode === 0 ? 0.55 : 1.0
                    }

                    // 单集循环角标
                    Rectangle {
                        visible: bar.playMode === 1
                        x: parent.width - Theme.px(11)
                        y: Theme.px(2)
                        width: Theme.px(11)
                        height: Theme.px(11)
                        radius: width / 2
                        color: Theme.pink

                        Text {
                            anchors.centerIn: parent
                            text: "1"
                            color: "white"
                            font.pixelSize: Theme.px(8)
                            font.bold: true
                        }
                    }

                    MouseArea { anchors.fill: parent; onClicked: bar.loopClicked() }
                }

                // 选集（官方全屏底部栏同款）：多P或合集时显示，右侧滑出选集列表
                Item {
                    width: Theme.px(40)
                    height: Theme.px(30)
                    visible: bar.showEpisodes
                    Text {
                        anchors.centerIn: parent
                        text: qsTr("选集")
                        color: "#E6FFFFFF"
                        font.pixelSize: Theme.px(11)
                        font.bold: true
                    }
                    MouseArea { anchors.fill: parent; onClicked: bar.episodesClicked() }
                }

                // 官方同款：播放设置入口（弹幕开关、弹幕样式都收进设置面板）
                Item {
                    width: Theme.px(34)
                    height: Theme.px(30)
                    Glyph {
                        anchors.centerIn: parent
                        source: "assets/ic_setting.svg"
                        size: Theme.px(19)
                        color: "white"
                    }
                    MouseArea { anchors.fill: parent; onClicked: bar.settingsClicked() }
                }

                // 倍速：1.0 显示「倍速」，非 1.0 显示具体值并粉色高亮；
                // 点击弹倍速列表（官方全屏底部栏同款）
                Item {
                    width: Theme.px(40)
                    height: Theme.px(30)
                    Text {
                        anchors.centerIn: parent
                        text: bar.playbackRate === 1.0 ? qsTr("倍速")
                              : qsTr("%1x").arg(bar.playbackRate)
                        color: bar.playbackRate !== 1.0 ? Theme.pink : "#E6FFFFFF"
                        font.pixelSize: Theme.px(11)
                        font.bold: bar.playbackRate !== 1.0
                    }
                    MouseArea { anchors.fill: parent; onClicked: bar.speedClicked() }
                }

                Item {
                    width: Theme.px(46)
                    height: Theme.px(30)
                    visible: bar.showQuality
                    Text {
                        anchors.centerIn: parent
                        text: bar.qualityName
                        color: "#E6FFFFFF"
                        font.pixelSize: Theme.px(11)
                    }
                    MouseArea { anchors.fill: parent; onClicked: bar.qualityClicked() }
                }

                Item {
                    width: Theme.px(34)
                    height: Theme.px(30)
                    Glyph {
                        anchors.centerIn: parent
                        source: "assets/ic_cast.svg"
                        size: Theme.px(19)
                        // 已连上电视就常亮，一眼能看出当前在投屏
                        color: bar.casting ? Theme.pink : "white"
                        opacity: bar.casting ? 1.0 : 0.9
                    }
                    MouseArea { anchors.fill: parent; onClicked: bar.castClicked() }
                }

                Item {
                    width: Theme.px(34)
                    height: Theme.px(30)
                    Glyph {
                        anchors.centerIn: parent
                        source: "assets/ic_fullscreen.svg"
                        size: Theme.px(18)
                        color: "white"
                    }
                    MouseArea { anchors.fill: parent; onClicked: bar.fullscreenClicked() }
                }
            }
        }
    }
}
