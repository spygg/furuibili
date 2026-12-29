import QtQuick
import BiliQml

// 离线缓存（官方同款双列表）：
//   「下载中」——排队/下载/暂停/失败，完成即自动移出（无需手动清）
//   「已缓存」——下载完成的视频，点封面本地播放（离线可用），可删除
// 从「我的」页进入（覆盖层），不再是底部一级 tab。
Item {
    id: page
    property bool wide: false
    property int currentTab: 0 // 0=下载中 1=已缓存

    signal backRequested()
    signal videoRequested(string bvid)
    signal playCached(string file, string bvid)

    readonly property int sideMargin: wide ? 28 : Theme.margin
    readonly property int activeCount: Download.activeCount
    readonly property int queueCount: Download.tasks.count
    readonly property bool hasRunning: activeCount > 0 || Download.waitingCount > 0
    readonly property int cachedCount: Download.cached.count

    function stateLabel(state, speed, eta) {
        if (state === "queued")
            return qsTr("排队中")
        if (state === "downloading")
            return eta ? (speed + " · 剩余 " + eta) : speed
        if (state === "paused")
            return qsTr("已暂停")
        if (state === "error")
            return qsTr("下载失败")
        return state
    }

    function detailText(state, speed, eta, received, total, error, merging) {
        if (merging)
            return qsTr("正在合并音视频…")
        if (state === "error")
            return error || qsTr("下载失败")
        if (state === "paused")
            return qsTr("已暂停 · %1 / %2").arg(received).arg(total)
        if (state === "queued")
            return qsTr("排队中")
        if (state === "downloading") {
            var text = speed
            if (eta)
                text += " · 剩余 " + eta
            if (total && total !== "--")
                text += " · " + received + " / " + total
            return text
        }
        return state
    }

    // 覆盖层页面必须自带不透明背景：push 时下面还垫着「我的」页，
    // 没有这层就会透出来叠影
    Rectangle {
        anchors.fill: parent
        color: Theme.bg
    }

    // ---------------------------------------------------------- 返回栏 ----
    Rectangle {
        id: backHeader
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: Theme.px(54)
        color: Theme.card

        Row {
            anchors.left: parent.left
            anchors.leftMargin: Theme.px(6)
            anchors.verticalCenter: parent.verticalCenter
            spacing: Theme.px(2)

            Item {
                width: Theme.px(40)
                height: Theme.px(40)
                Glyph {
                    anchors.centerIn: parent
                    source: "assets/ic_back.svg"
                    size: Theme.px(20)
                    color: Theme.text
                }
                MouseArea {
                    anchors.fill: parent
                    onClicked: page.backRequested()
                }
            }

            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("离线缓存")
                color: Theme.text
                font.pixelSize: Theme.px(16)
                font.bold: true
            }
        }

        Rectangle {
            anchors.bottom: parent.bottom
            width: parent.width
            height: 1
            color: Theme.line
        }
    }

    // ------------------------------------------------------------ 顶部信息 ----
    Item {
        id: header
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: backHeader.bottom
        height: headCol.height + Theme.px(18)

        Column {
            id: headCol
            x: page.sideMargin
            width: parent.width - page.sideMargin * 2
            anchors.bottom: parent.bottom
            spacing: Theme.px(8)

            // 保存目录
            Row {
                width: parent.width
                spacing: Theme.px(6)

                Glyph {
                    source: "assets/ic_folder.svg"
                    size: Theme.px(14)
                    color: Theme.sub
                    anchors.verticalCenter: parent.verticalCenter
                }

                Text {
                    id: dirText
                    anchors.verticalCenter: parent.verticalCenter
                    width: Math.min(implicitWidth, parent.width - Theme.px(110))
                    text: Download.saveDir
                    color: Theme.sub
                    font.pixelSize: Theme.px(11)
                    elide: Text.ElideMiddle
                }

                Rectangle {
                    width: Theme.px(46)
                    height: Theme.px(24)
                    radius: height / 2
                    color: dirMouse.containsMouse ? Theme.pinkSoft : Theme.card
                    border.width: 1
                    border.color: Theme.line
                    anchors.verticalCenter: parent.verticalCenter

                    Text {
                        anchors.centerIn: parent
                        text: qsTr("打开")
                        color: Theme.text
                        font.pixelSize: Theme.px(10)
                    }
                    MouseArea {
                        id: dirMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        onClicked: Download.openFolder()
                    }
                }
            }

            // 标签页：下载中 / 已缓存
            Row {
                spacing: Theme.px(8)

                Rectangle {
                    width: Theme.px(88)
                    height: Theme.px(30)
                    radius: height / 2
                    color: page.currentTab === 0 ? Theme.pink : Theme.card
                    border.width: 1
                    border.color: page.currentTab === 0 ? Theme.pink : Theme.line

                    Text {
                        anchors.centerIn: parent
                        text: qsTr("下载中 %1").arg(page.queueCount > 0 ? "(%1)".arg(page.queueCount) : "")
                        color: page.currentTab === 0 ? "white" : Theme.text
                        font.pixelSize: Theme.px(12)
                        font.bold: page.currentTab === 0
                    }
                    MouseArea {
                        anchors.fill: parent
                        onClicked: page.currentTab = 0
                    }
                }

                Rectangle {
                    width: Theme.px(88)
                    height: Theme.px(30)
                    radius: height / 2
                    color: page.currentTab === 1 ? Theme.pink : Theme.card
                    border.width: 1
                    border.color: page.currentTab === 1 ? Theme.pink : Theme.line

                    Text {
                        anchors.centerIn: parent
                        text: qsTr("已缓存 %1").arg(page.cachedCount > 0 ? "(%1)".arg(page.cachedCount) : "")
                        color: page.currentTab === 1 ? "white" : Theme.text
                        font.pixelSize: Theme.px(12)
                        font.bold: page.currentTab === 1
                    }
                    MouseArea {
                        anchors.fill: parent
                        onClicked: page.currentTab = 1
                    }
                }
            }

            // 统计 + 批量操作
            Item {
                width: parent.width
                height: Theme.px(26)

                Text {
                    id: statsText
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    text: page.currentTab === 0
                          ? (page.queueCount === 0
                             ? qsTr("暂无下载任务")
                             : qsTr("%1 个下载中 · %2 个排队").arg(page.activeCount)
                                 .arg(page.queueCount - page.activeCount))
                          : (page.cachedCount === 0
                             ? qsTr("暂无缓存")
                             : qsTr("%1 个视频 · 共 %2").arg(page.cachedCount)
                                 .arg(Download.cachedTotalText))
                    color: Theme.faint
                    font.pixelSize: Theme.px(11)
                }

                Row {
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.px(8)

                    // 下载中：全部暂停 / 全部继续
                    Rectangle {
                        width: Theme.px(76)
                        height: Theme.px(26)
                        radius: height / 2
                        visible: page.currentTab === 0 && page.queueCount > 0
                        color: allMouse.containsMouse ? Theme.pinkSoft : Theme.card
                        border.width: 1
                        border.color: Theme.line

                        Text {
                            anchors.centerIn: parent
                            text: page.hasRunning ? qsTr("全部暂停") : qsTr("全部继续")
                            color: Theme.text
                            font.pixelSize: Theme.px(10)
                        }
                        MouseArea {
                            id: allMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            onClicked: page.hasRunning ? Download.pauseAll() : Download.resumeAll()
                        }
                    }

                    // 已缓存：清空（连同本地文件）
                    Rectangle {
                        width: Theme.px(90)
                        height: Theme.px(26)
                        radius: height / 2
                        visible: page.currentTab === 1 && page.cachedCount > 0
                        color: clearMouse.containsMouse ? Theme.pinkSoft : Theme.card
                        border.width: 1
                        border.color: Theme.line

                        Text {
                            anchors.centerIn: parent
                            text: qsTr("清空已缓存")
                            color: Theme.text
                            font.pixelSize: Theme.px(10)
                        }
                        MouseArea {
                            id: clearMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            onClicked: Download.clearCached(true)
                        }
                    }
                }
            }
        }
    }

    // ---------------------------------------------------------------- 列表 ----
    // 宽屏按列排，避免车机上千像素宽的卡片被一条进度条拉通
    readonly property int columns: Math.max(1, Math.min(3, Math.floor(list.width / Theme.px(480))))

    // ============ 下载中 ============
    GridView {
        id: list
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: header.bottom
        anchors.bottom: parent.bottom
        anchors.leftMargin: page.sideMargin
        anchors.rightMargin: page.sideMargin
        clip: true
        visible: page.currentTab === 0
        model: Download.tasks
        boundsBehavior: Flickable.StopAtBounds
        cellWidth: Math.floor(width / page.columns)
        cellHeight: Theme.px(112) + Theme.px(9)

        delegate: Rectangle {
            id: card
            width: list.cellWidth - Theme.px(9)
            height: Theme.px(112)
            radius: Theme.radius
            color: Theme.card
            border.width: 1
            border.color: model.state === "error" ? Theme.danger
                                                  : (model.state === "downloading" ? Theme.pink : Theme.line)

            readonly property string state: model.state || ""

            // 封面
            RoundedImage {
                id: thumb
                anchors.left: parent.left
                anchors.leftMargin: Theme.px(10)
                anchors.verticalCenter: parent.verticalCenter
                width: Theme.px(112)
                height: Theme.px(70)
                radius: Theme.radiusSmall
                source: model.cover ? Bili.cover(model.cover, 320) : ""
                placeholder: Theme.pinkSoft

                MouseArea {
                    anchors.fill: parent
                    onClicked: if (model.bvid) page.videoRequested(model.bvid)
                }
            }

            // 文本区
            Column {
                id: info
                anchors.left: thumb.right
                anchors.leftMargin: Theme.px(12)
                anchors.right: actions.left
                anchors.rightMargin: Theme.px(10)
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.px(3)

                Text {
                    width: parent.width
                    text: model.title
                    color: Theme.text
                    font.pixelSize: Theme.px(12)
                    font.bold: true
                    maximumLineCount: 2
                    elide: Text.ElideRight
                    wrapMode: Text.Wrap
                    lineHeight: 1.12
                }

                Text {
                    width: parent.width
                    text: [model.up, model.quality].filter(function (v) {
                        return v && v.length > 0
                    }).join(" · ")
                    color: Theme.faint
                    font.pixelSize: Theme.px(10)
                    elide: Text.ElideRight
                }

                Item { width: 1; height: Theme.px(2) }

                // 进度条
                Rectangle {
                    width: parent.width
                    height: Theme.px(4)
                    radius: height / 2
                    color: Theme.line

                    Rectangle {
                        width: parent.width * (model.progress || 0)
                        height: parent.height
                        radius: parent.radius
                        color: card.state === "paused" ? Theme.sub : Theme.pink
                        Behavior on width { NumberAnimation { duration: 200; easing.type: Easing.Linear } }
                    }
                }

                Text {
                    width: parent.width
                    text: page.detailText(card.state, model.speedText, model.etaText,
                                          model.sizeText, model.totalText, model.error, model.merging)
                    color: card.state === "error" ? Theme.danger : Theme.sub
                    font.pixelSize: Theme.px(10)
                    elide: Text.ElideRight
                }
            }

            // 操作按钮
            Column {
                id: actions
                anchors.right: parent.right
                anchors.rightMargin: Theme.px(10)
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.px(6)

                // 主操作：暂停 / 继续
                Rectangle {
                    width: Theme.px(30)
                    height: Theme.px(30)
                    radius: width / 2
                    visible: card.state === "downloading" || card.state === "queued"
                             || card.state === "paused" || card.state === "error"
                    color: mainMouse.containsMouse ? Theme.pinkSoft : Theme.bg

                    Glyph {
                        anchors.centerIn: parent
                        source: (card.state === "downloading" || card.state === "queued")
                                ? "assets/ic_pause.svg" : "assets/ic_play.svg"
                        size: Theme.px(12)
                        color: Theme.pink
                    }
                    MouseArea {
                        id: mainMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        onClicked: {
                            if (card.state === "downloading" || card.state === "queued")
                                Download.pause(index)
                            else if (card.state === "error")
                                Download.retry(index)
                            else
                                Download.resume(index)
                        }
                    }
                }

                // 移除
                Rectangle {
                    width: Theme.px(30)
                    height: Theme.px(30)
                    radius: width / 2
                    color: removeMouse.containsMouse ? Theme.dangerSoft : Theme.bg

                    Glyph {
                        anchors.centerIn: parent
                        source: "assets/ic_trash.svg"
                        size: Theme.px(13)
                        color: removeMouse.containsMouse ? Theme.danger : Theme.sub
                    }
                    MouseArea {
                        id: removeMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        onClicked: Download.cancel(index)
                    }
                }
            }
        }
    }

    // ============ 已缓存 ============
    GridView {
        id: cachedList
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: header.bottom
        anchors.bottom: parent.bottom
        anchors.leftMargin: page.sideMargin
        anchors.rightMargin: page.sideMargin
        clip: true
        visible: page.currentTab === 1
        model: Download.cached
        boundsBehavior: Flickable.StopAtBounds
        cellWidth: Math.floor(width / page.columns)
        cellHeight: Theme.px(112) + Theme.px(9)

        delegate: Rectangle {
            id: cachedCard
            width: cachedList.cellWidth - Theme.px(9)
            height: Theme.px(112)
            radius: Theme.radius
            color: Theme.card
            border.width: 1
            border.color: Theme.line

            // 封面（点击本地播放）
            RoundedImage {
                id: cachedThumb
                anchors.left: parent.left
                anchors.leftMargin: Theme.px(10)
                anchors.verticalCenter: parent.verticalCenter
                width: Theme.px(112)
                height: Theme.px(70)
                radius: Theme.radiusSmall
                source: model.cover ? Bili.cover(model.cover, 320) : ""
                placeholder: Theme.pinkSoft

                Rectangle {
                    width: Theme.px(28)
                    height: Theme.px(28)
                    radius: width / 2
                    anchors.centerIn: parent
                    color: "#991F1F26"

                    Glyph {
                        anchors.centerIn: parent
                        source: "assets/ic_play.svg"
                        size: Theme.px(13)
                        color: "white"
                    }
                }

                MouseArea {
                    anchors.fill: parent
                    onClicked: page.playCached(model.file, model.bvid)
                }
            }

            // 文本区
            Column {
                anchors.left: cachedThumb.right
                anchors.leftMargin: Theme.px(12)
                anchors.right: cachedActions.left
                anchors.rightMargin: Theme.px(10)
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.px(3)

                Text {
                    width: parent.width
                    text: model.title
                    color: Theme.text
                    font.pixelSize: Theme.px(12)
                    font.bold: true
                    maximumLineCount: 2
                    elide: Text.ElideRight
                    wrapMode: Text.Wrap
                    lineHeight: 1.12
                }

                Text {
                    width: parent.width
                    text: [model.up, model.quality].filter(function (v) {
                        return v && v.length > 0
                    }).join(" · ")
                    color: Theme.faint
                    font.pixelSize: Theme.px(10)
                    elide: Text.ElideRight
                }

                Text {
                    width: parent.width
                    text: qsTr("已缓存 · %1").arg(model.totalText)
                    color: Theme.pink
                    font.pixelSize: Theme.px(10)
                    elide: Text.ElideRight
                }

                Text {
                    width: parent.width
                    text: qsTr("文件名 %1").arg(model.fileName)
                    color: Theme.faint
                    font.pixelSize: Theme.px(9)
                    elide: Text.ElideMiddle
                }
            }

            // 操作：在线打开 / 删除
            Column {
                id: cachedActions
                anchors.right: parent.right
                anchors.rightMargin: Theme.px(10)
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.px(6)

                Rectangle {
                    width: Theme.px(30)
                    height: Theme.px(30)
                    radius: width / 2
                    color: infoMouse.containsMouse ? Theme.pinkSoft : Theme.bg

                    Glyph {
                        anchors.centerIn: parent
                        source: "assets/ic_arrow.svg"
                        size: Theme.px(12)
                        color: Theme.sub
                    }
                    MouseArea {
                        id: infoMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        onClicked: if (model.bvid) page.videoRequested(model.bvid)
                    }
                }

                Rectangle {
                    width: Theme.px(30)
                    height: Theme.px(30)
                    radius: width / 2
                    color: delMouse.containsMouse ? Theme.dangerSoft : Theme.bg

                    Glyph {
                        anchors.centerIn: parent
                        source: "assets/ic_trash.svg"
                        size: Theme.px(13)
                        color: delMouse.containsMouse ? Theme.danger : Theme.sub
                    }
                    MouseArea {
                        id: delMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        onClicked: Download.removeCached(index, true)
                    }
                }
            }
        }
    }

    // 空状态
    Column {
        anchors.centerIn: parent
        anchors.verticalCenterOffset: Theme.px(30)
        spacing: Theme.px(10)
        visible: page.currentTab === 0
                 ? page.queueCount === 0
                 : page.cachedCount === 0

        Glyph {
            source: page.currentTab === 0 ? "assets/ic_download.svg" : "assets/ic_play.svg"
            size: Theme.px(44)
            color: Theme.pinkSoft
            anchors.horizontalCenter: parent.horizontalCenter
        }
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: page.currentTab === 0 ? qsTr("还没有下载任务") : qsTr("还没有缓存视频")
            color: Theme.text
            font.pixelSize: Theme.px(13)
            font.bold: true
        }
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: page.currentTab === 0
                  ? qsTr("在视频页点「下载」，或把已下载的视频留在这里")
                  : qsTr("下载完成的视频会自动出现在这里，可离线播放")
            color: Theme.faint
            font.pixelSize: Theme.px(11)
        }

        // 已缓存空状态：提供扫描恢复（覆盖安装/清理导致任务索引丢失但文件还在时）
        Rectangle {
            visible: page.currentTab === 1
            width: scanLabel.implicitWidth + Theme.px(36)
            height: Theme.px(34)
            radius: height / 2
            color: Theme.pinkSoft
            opacity: scanMouse.containsPress ? 0.7 : 1.0
            anchors.horizontalCenter: parent.horizontalCenter

            Text {
                id: scanLabel
                anchors.centerIn: parent
                text: qsTr("扫描保存目录，找回已下载的视频")
                color: Theme.pinkDark
                font.pixelSize: Theme.px(12)
                font.bold: true
            }
            MouseArea {
                id: scanMouse
                anchors.fill: parent
                onClicked: Download.scanSaved()
            }
        }
    }

    // 轻提示
    Rectangle {
        id: toast
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: Theme.px(24)
        width: toastText.width + Theme.px(28)
        height: Theme.px(34)
        radius: height / 2
        color: "#CC1F1F26"
        opacity: 0
        visible: opacity > 0

        Text {
            id: toastText
            anchors.centerIn: parent
            color: "white"
            font.pixelSize: Theme.px(11)
        }

        Behavior on opacity { NumberAnimation { duration: 180 } }
        Timer {
            id: toastTimer
            interval: 2200
            onTriggered: toast.opacity = 0
        }
    }

    Connections {
        target: Download
        function onNotify(message) {
            toastText.text = message
            toast.opacity = 1
            toastTimer.restart()
        }
    }
}
