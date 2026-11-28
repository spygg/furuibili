import QtQuick
import BiliQml

// 播放器控制层（半透明渐变 + 底部控制条）
Item {
    id: bar
    property bool playing: false
    property real posMs: 0
    property real durMs: 0
    property bool danmakuOn: true
    property bool fullscreen: false
    property string title: ""
    property string qualityName: "720P"
    property bool controlsVisible: true
    property bool showQuality: true

    signal togglePlay()
    signal seekTo(real ms)
    signal toggleDanmaku()
    signal qualityClicked()
    signal fullscreenClicked()
    signal backClicked()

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

    // 顶部渐变 + 返回
    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: Theme.px(76)
        gradient: Gradient {
            GradientStop { position: 0.0; color: "#99000000" }
            GradientStop { position: 1.0; color: "#00000000" }
        }

        Row {
            anchors.fill: parent
            anchors.leftMargin: Theme.px(6)
            anchors.topMargin: Theme.px(2)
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

    // 中间播放键
    Item {
        anchors.centerIn: parent
        width: Theme.px(60)
        height: Theme.px(60)
        visible: bar.controlsVisible

        Rectangle {
            anchors.fill: parent
            radius: width / 2
            color: "#66000000"
            border.width: 1
            border.color: "#55FFFFFF"

            Glyph {
                anchors.centerIn: parent
                source: bar.playing ? "assets/ic_pause.svg" : "assets/ic_play.svg"
                size: Theme.px(26)
                color: "white"
            }
        }

        MouseArea {
            anchors.fill: parent
            onClicked: bar.togglePlay()
        }
    }

    // 底部渐变 + 控制条
    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: Theme.px(78)
        gradient: Gradient {
            GradientStop { position: 0.0; color: "#00000000" }
            GradientStop { position: 1.0; color: "#B3000000" }
        }

        Item {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.leftMargin: Theme.px(14)
            anchors.rightMargin: Theme.px(14)
            anchors.bottomMargin: Theme.px(8)
            height: Theme.px(54)

            // 进度条
            Item {
                id: seekBar
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: Theme.px(22)

                property real ratio: bar.durMs > 0 ? Math.min(1, bar.posMs / bar.durMs) : 0
                property bool dragging: false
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
                    width: parent.width * (seekBar.dragging ? seekBar.ratio : seekBar.ratio)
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
                                  seekBar.width * seekBar.ratio - width / 2))
                    visible: seekBar.dragging
                }

                MouseArea {
                    anchors.fill: parent
                    anchors.topMargin: -Theme.px(6)
                    anchors.bottomMargin: -Theme.px(6)
                    preventStealing: true
                    onPressed: (mouse) => {
                        seekBar.dragging = true
                        seekBar.ratio = Math.max(0, Math.min(1, mouse.x / seekBar.width))
                    }
                    onPositionChanged: (mouse) => {
                        if (seekBar.dragging)
                            seekBar.ratio = Math.max(0, Math.min(1, mouse.x / seekBar.width))
                    }
                    onReleased: {
                        var target = seekBar.ratio * bar.durMs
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

            // 右：弹幕 / 画质 / 全屏
            Row {
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: Theme.px(30)
                spacing: Theme.px(4)

                Item {
                    width: Theme.px(34)
                    height: Theme.px(30)
                    Glyph {
                        anchors.centerIn: parent
                        source: "assets/ic_danmaku.svg"
                        size: Theme.px(20)
                        color: bar.danmakuOn ? "white" : "#88FFFFFF"
                        opacity: bar.danmakuOn ? 1.0 : 0.6
                    }
                    Rectangle {
                        visible: !bar.danmakuOn
                        width: parent.width * 0.6
                        height: Theme.px(1.5)
                        color: "white"
                        anchors.centerIn: parent
                        rotation: -35
                    }
                    MouseArea { anchors.fill: parent; onClicked: bar.toggleDanmaku() }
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
