import QtQuick
import QtQuick.Controls
import BiliQml

Item {
    id: page
    readonly property bool wide: width >= 900
    signal backRequested()

    // 更新说明默认折 7 行，长说明点「展开全部」再看
    property bool changelogExpanded: false
    // 安装/打开目录这类结果提示，显示在更新卡片底部，不用弹窗打断
    property string updateNotice: ""

    function formatTime(iso) {
        if (!iso)
            return ""
        var d = new Date(iso)
        return isNaN(d.getTime()) ? iso : Qt.formatDateTime(d, "yyyy-MM-dd hh:mm")
    }

    Connections {
        target: Updater

        function onNotice(text) {
            page.updateNotice = text
        }
        function onDownloadFailed(error) {
            page.updateNotice = error
        }
        function onCheckFinished(hasUpdate, message) {
            // 有更新时下面会展开说明，这里不用再重复一句
            page.updateNotice = ""
            if (hasUpdate)
                page.changelogExpanded = false
        }
    }

    Rectangle {
        anchors.fill: parent
        color: Theme.bg
    }

    // 顶栏
    Item {
        id: header
        width: parent.width
        height: Theme.px(54)

        Rectangle {
            anchors.fill: parent
            color: Theme.card
        }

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
                text: qsTr("设置")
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

    Flickable {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: header.bottom
        anchors.bottom: parent.bottom
        contentWidth: width
        contentHeight: column.height + Theme.px(40)
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        Column {
            id: column
            x: page.wide ? Math.max(28, (parent.width - 760) / 2) : Theme.margin
            width: page.wide ? Math.min(760, parent.width - 56) : parent.width - Theme.margin * 2
            spacing: Theme.px(14)

            Item { width: 1; height: Theme.px(8) }

            // ---------- 播放 ----------
            Text {
                text: qsTr("播放")
                color: Theme.sub
                font.pixelSize: Theme.px(11)
                leftPadding: Theme.px(4)
            }

            Rectangle {
                width: parent.width
                radius: Theme.radius
                color: Theme.card
                height: qualityColumn.height + Theme.px(28)

                Column {
                    id: qualityColumn
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: Theme.px(14)
                    spacing: Theme.px(10)

                    Text {
                        text: qsTr("默认画质")
                        color: Theme.text
                        font.pixelSize: Theme.px(13)
                    }

                    Flow {
                        width: parent.width
                        spacing: Theme.px(8)

                        Repeater {
                            model: [
                                { label: "1080P", qn: 80 },
                                { label: "720P", qn: 64 },
                                { label: "480P", qn: 32 },
                                { label: "360P", qn: 16 }
                            ]

                            delegate: Rectangle {
                                width: Theme.px(70)
                                height: Theme.px(32)
                                radius: height / 2
                                color: Settings.quality === modelData.qn ? Theme.pink : Theme.bg
                                border.width: Settings.quality === modelData.qn ? 0 : 1
                                border.color: Theme.line

                                Text {
                                    anchors.centerIn: parent
                                    text: modelData.label
                                    color: Settings.quality === modelData.qn ? "white" : Theme.text
                                    font.pixelSize: Theme.px(12)
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    onClicked: Settings.quality = modelData.qn
                                }
                            }
                        }
                    }

                    Text {
                        width: parent.width
                        text: qsTr("720P 及以下走单文件链路；1080P 及以上走 DASH 音画分离（需登录解锁）")
                        color: Theme.faint
                        font.pixelSize: Theme.px(10)
                        wrapMode: Text.Wrap
                    }
                }
            }

            // ---------- 弹幕 ----------
            Text {
                text: qsTr("弹幕")
                color: Theme.sub
                font.pixelSize: Theme.px(11)
                leftPadding: Theme.px(4)
            }

            Rectangle {
                width: parent.width
                radius: Theme.radius
                color: Theme.card
                height: danmakuColumn.height + Theme.px(28)

                Column {
                    id: danmakuColumn
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: Theme.px(14)
                    spacing: Theme.px(14)

                    Item {
                        width: parent.width
                        height: Math.max(dmLabels.height, dmSwitch.height)

                        Column {
                            id: dmLabels
                            anchors.left: parent.left
                            anchors.verticalCenter: parent.verticalCenter
                            width: parent.width - Theme.px(64)
                            spacing: Theme.px(2)

                            Text {
                                text: qsTr("显示弹幕")
                                color: Theme.text
                                font.pixelSize: Theme.px(13)
                            }
                            Text {
                                text: qsTr("关闭后不再加载弹幕层")
                                color: Theme.faint
                                font.pixelSize: Theme.px(10)
                            }
                        }

                        CompSwitch {
                            id: dmSwitch
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            checked: Settings.danmakuEnabled
                            onToggled: Settings.danmakuEnabled = checked
                        }
                    }

                    Column {
                        width: parent.width
                        spacing: Theme.px(4)
                        visible: Settings.danmakuEnabled

                        Item {
                            width: parent.width
                            height: Theme.px(20)

                            Text {
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("不透明度")
                                color: Theme.text
                                font.pixelSize: Theme.px(12)
                            }
                            Text {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                text: Math.round(Settings.danmakuOpacity * 100) + "%"
                                color: Theme.sub
                                font.pixelSize: Theme.px(11)
                            }
                        }

                        CompSlider {
                            width: parent.width
                            from: 0.2
                            to: 1.0
                            stepSize: 0.05
                            value: Settings.danmakuOpacity
                            onMoved: Settings.danmakuOpacity = value
                        }
                    }

                    Column {
                        width: parent.width
                        spacing: Theme.px(4)
                        visible: Settings.danmakuEnabled

                        Item {
                            width: parent.width
                            height: Theme.px(20)

                            Text {
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("字号")
                                color: Theme.text
                                font.pixelSize: Theme.px(12)
                            }
                            Text {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                text: Settings.danmakuFontSize + " px"
                                color: Theme.sub
                                font.pixelSize: Theme.px(11)
                            }
                        }

                        CompSlider {
                            width: parent.width
                            from: 12
                            to: 30
                            stepSize: 1
                            value: Settings.danmakuFontSize
                            onMoved: Settings.danmakuFontSize = Math.round(value)
                        }
                    }
                }
            }

            // ---------- 界面 ----------
            Text {
                text: qsTr("界面")
                color: Theme.sub
                font.pixelSize: Theme.px(11)
                leftPadding: Theme.px(4)
            }

            Rectangle {
                width: parent.width
                radius: Theme.radius
                color: Theme.card
                height: uiColumn.height + Theme.px(28)

                Column {
                    id: uiColumn
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: Theme.px(14)
                    spacing: Theme.px(16)

                    // 外观：跟随系统 / 浅色 / 深色
                    Item {
                        width: parent.width
                        height: Math.max(themeLabel.height, themeRow.height)

                        Column {
                            id: themeLabel
                            anchors.left: parent.left
                            anchors.right: themeRow.left
                            anchors.rightMargin: Theme.px(10)
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: Theme.px(3)

                            Text {
                                text: qsTr("外观")
                                color: Theme.text
                                font.pixelSize: Theme.px(13)
                            }
                            Text {
                                width: parent.width
                                text: Theme.systemThemeSupported ? qsTr("跟随系统深浅色自动切换")
                                                                : qsTr("本机读不到系统外观")
                                color: Theme.faint
                                font.pixelSize: Theme.px(10)
                                wrapMode: Text.Wrap
                            }
                        }

                        Row {
                            id: themeRow
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: Theme.px(6)

                            Repeater {
                                model: [
                                    { key: "system", label: qsTr("跟随系统") },
                                    { key: "light", label: qsTr("浅色") },
                                    { key: "dark", label: qsTr("深色") }
                                ]

                                delegate: Rectangle {
                                    readonly property bool active: Theme.mode === modelData.key
                                    width: Math.max(Theme.px(58), themeText.implicitWidth + Theme.px(18))
                                    height: Theme.px(30)
                                    radius: height / 2
                                    color: active ? Theme.pink : Theme.bg
                                    border.width: active ? 0 : 1
                                    border.color: Theme.line

                                    Text {
                                        id: themeText
                                        anchors.centerIn: parent
                                        text: modelData.label
                                        color: active ? "white" : Theme.text
                                        font.pixelSize: Theme.px(11)
                                    }

                                    MouseArea {
                                        anchors.fill: parent
                                        onClicked: Theme.mode = modelData.key
                                    }
                                }
                            }
                        }
                    }

                    // 后台播放（桌面才有托盘，移动端不显示这一项）
                    Item {
                        width: parent.width
                        height: visible ? Math.max(bgLabels.height, bgSwitch.height) : 0
                        visible: Platform.framelessSupported

                        Column {
                            id: bgLabels
                            anchors.left: parent.left
                            anchors.verticalCenter: parent.verticalCenter
                            width: parent.width - Theme.px(64)
                            spacing: Theme.px(3)

                            Text {
                                text: qsTr("后台播放")
                                color: Theme.text
                                font.pixelSize: Theme.px(13)
                            }
                            Text {
                                width: parent.width
                                text: Tray.available
                                      ? qsTr("关闭窗口后退到托盘继续出声音，右键托盘图标可恢复或退出")
                                      : qsTr("当前桌面环境没有系统托盘，关闭窗口仍会直接退出")
                                color: Theme.faint
                                font.pixelSize: Theme.px(10)
                                wrapMode: Text.Wrap
                            }
                        }

                        CompSwitch {
                            id: bgSwitch
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            checked: Settings.backgroundPlay
                            onToggled: Settings.backgroundPlay = checked
                        }
                    }

                    Item {
                        width: parent.width
                        height: Math.max(autoLabels.height, autoSwitch.height)

                        Column {
                            id: autoLabels
                            anchors.left: parent.left
                            anchors.verticalCenter: parent.verticalCenter
                            width: parent.width - Theme.px(64)
                            spacing: Theme.px(3)

                            Text {
                                text: qsTr("进入视频自动播放")
                                color: Theme.text
                                font.pixelSize: Theme.px(13)
                            }
                            Text {
                                text: qsTr("关闭后需要手动点击播放按钮")
                                color: Theme.faint
                                font.pixelSize: Theme.px(10)
                            }
                        }

                        CompSwitch {
                            id: autoSwitch
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            checked: Settings.autoPlay
                            onToggled: Settings.autoPlay = checked
                        }
                    }

                    Text {
                        width: parent.width
                        text: qsTr("布局按屏幕自动匹配：大屏横屏自动启用车机宽布局与放大字号")
                        color: Theme.faint
                        font.pixelSize: Theme.px(10)
                        wrapMode: Text.Wrap
                    }
                }
            }

            // ---------- 日志 ----------
            Text {
                text: qsTr("日志")
                color: Theme.sub
                font.pixelSize: Theme.px(11)
                leftPadding: Theme.px(4)
            }

            Rectangle {
                width: parent.width
                radius: Theme.radius
                color: Theme.card
                height: logColumn.height + Theme.px(28)

                Column {
                    id: logColumn
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: Theme.px(14)
                    spacing: Theme.px(12)

                    Item {
                        width: parent.width
                        height: Math.max(logLabels.height, logSwitch.height)

                        Column {
                            id: logLabels
                            anchors.left: parent.left
                            anchors.verticalCenter: parent.verticalCenter
                            width: parent.width - Theme.px(70)
                            spacing: Theme.px(3)

                            Text {
                                text: qsTr("写入日志文件")
                                color: Theme.text
                                font.pixelSize: Theme.px(13)
                            }
                            Text {
                                width: parent.width
                                text: qsTr("关闭时只在内存里保留最近 500 行（设置页 / 开放 API 可查看）")
                                color: Theme.faint
                                font.pixelSize: Theme.px(10)
                                wrapMode: Text.Wrap
                            }
                        }

                        CompSwitch {
                            id: logSwitch
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            checked: Settings.logToFile
                            onToggled: Settings.logToFile = checked
                        }
                    }

                    Text {
                        width: parent.width
                        text: Log.filePath
                        color: Theme.sub
                        font.pixelSize: Theme.px(10)
                        wrapMode: Text.WrapAnywhere
                    }

                    Row {
                        spacing: Theme.px(8)

                        Rectangle {
                            width: Theme.px(104)
                            height: Theme.px(32)
                            radius: height / 2
                            color: Theme.bg
                            border.width: 1
                            border.color: Theme.line

                            Text {
                                anchors.centerIn: parent
                                text: qsTr("复制最近日志")
                                color: Theme.text
                                font.pixelSize: Theme.px(11)
                            }

                            MouseArea {
                                anchors.fill: parent
                                onClicked: Settings.copyText(Log.recentText(400))
                            }
                        }

                        Rectangle {
                            width: Theme.px(64)
                            height: Theme.px(32)
                            radius: height / 2
                            color: Theme.bg
                            border.width: 1
                            border.color: Theme.line

                            Text {
                                anchors.centerIn: parent
                                text: qsTr("清空")
                                color: Theme.sub
                                font.pixelSize: Theme.px(11)
                            }

                            MouseArea {
                                anchors.fill: parent
                                onClicked: Log.clearRing()
                            }
                        }
                    }
                }
            }

            // ---------- 开放 API ----------
            Text {
                text: qsTr("开放 API")
                color: Theme.sub
                font.pixelSize: Theme.px(11)
                leftPadding: Theme.px(4)
            }

            Rectangle {
                width: parent.width
                radius: Theme.radius
                color: Theme.card
                height: apiColumn.height + Theme.px(28)

                Column {
                    id: apiColumn
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: Theme.px(14)
                    spacing: Theme.px(12)

                    Item {
                        width: parent.width
                        height: Math.max(apiLabels.height, apiSwitch.height)

                        Column {
                            id: apiLabels
                            anchors.left: parent.left
                            anchors.verticalCenter: parent.verticalCenter
                            width: parent.width - Theme.px(70)
                            spacing: Theme.px(3)

                            Text {
                                text: qsTr("本机 HTTP/JSON 服务")
                                color: Theme.text
                                font.pixelSize: Theme.px(13)
                            }
                            Text {
                                width: parent.width
                                text: qsTr("脚本用 curl 即可读状态、日志、收藏、下载与当前列表，也能触发刷新/打开视频")
                                color: Theme.faint
                                font.pixelSize: Theme.px(10)
                                wrapMode: Text.Wrap
                            }
                        }

                        CompSwitch {
                            id: apiSwitch
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            checked: Settings.apiEnabled
                            onToggled: Settings.apiEnabled = checked
                        }
                    }

                    Text {
                        width: parent.width
                        visible: Settings.apiEnabled
                        text: Api.running ? Api.address : qsTr("未启动（端口被占用或已关闭）")
                        color: Api.running ? Theme.pink : Theme.faint
                        font.pixelSize: Theme.px(12)
                        wrapMode: Text.WrapAnywhere

                        MouseArea {
                            anchors.fill: parent
                            enabled: Api.running
                            cursorShape: Qt.PointingHandCursor
                            onClicked: Settings.copyText(Api.address)
                        }
                    }

                    Item {
                        width: parent.width
                        height: Theme.px(20)
                        visible: Settings.apiEnabled

                        Text {
                            anchors.left: parent.left
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("端口")
                            color: Theme.text
                            font.pixelSize: Theme.px(12)
                        }

                        Text {
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("修改后立即重启服务")
                            color: Theme.faint
                            font.pixelSize: Theme.px(10)
                        }
                    }

                    Rectangle {
                        width: Theme.px(120)
                        height: Theme.px(38)
                        visible: Settings.apiEnabled
                        radius: Theme.radiusSmall
                        color: Theme.bg
                        border.width: 1
                        border.color: apiPortField.activeFocus ? Theme.pink : Theme.line

                        TextField {
                            id: apiPortField
                            anchors.fill: parent
                            anchors.leftMargin: Theme.px(12)
                            anchors.rightMargin: Theme.px(12)
                            color: Theme.text
                            font.pixelSize: Theme.px(12)
                            background: null
                            padding: 0
                            verticalAlignment: TextInput.AlignVCenter
                            inputMethodHints: Qt.ImhDigitsOnly
                            text: Settings.apiPort
                            validator: IntValidator { bottom: 1024; top: 65535 }
                            onEditingFinished: Settings.apiPort = parseInt(text)
                        }
                    }

                    Item {
                        width: parent.width
                        height: Math.max(lanLabels.height, lanSwitch.height)

                        Column {
                            id: lanLabels
                            anchors.left: parent.left
                            anchors.verticalCenter: parent.verticalCenter
                            width: parent.width - Theme.px(70)
                            spacing: Theme.px(3)

                            Text {
                                text: qsTr("局域网可访问")
                                color: Theme.text
                                font.pixelSize: Theme.px(13)
                            }
                            Text {
                                width: parent.width
                                text: qsTr("同网段设备可直接打开控制台；出于安全必须同时设置访问令牌")
                                color: Theme.faint
                                font.pixelSize: Theme.px(10)
                                wrapMode: Text.Wrap
                            }
                        }

                        CompSwitch {
                            id: lanSwitch
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            checked: Settings.apiLan
                            onToggled: Settings.apiLan = checked
                        }
                    }

                    Rectangle {
                        width: parent.width
                        height: Theme.px(38)
                        visible: Settings.apiLan
                        radius: Theme.radiusSmall
                        color: Theme.bg
                        border.width: 1
                        border.color: tokenField.activeFocus ? Theme.pink : Theme.line

                        TextField {
                            id: tokenField
                            anchors.fill: parent
                            anchors.leftMargin: Theme.px(12)
                            anchors.rightMargin: Theme.px(12)
                            color: Theme.text
                            font.pixelSize: Theme.px(12)
                            background: null
                            padding: 0
                            placeholderText: qsTr("访问令牌（X-Furui-Token）")
                            placeholderTextColor: Theme.sub
                            verticalAlignment: TextInput.AlignVCenter
                            selectByMouse: true
                            text: Settings.apiToken
                            onEditingFinished: Settings.apiToken = text
                        }
                    }
                }
            }

            // ---------- 数据 ----------
            Text {
                text: qsTr("数据")
                color: Theme.sub
                font.pixelSize: Theme.px(11)
                leftPadding: Theme.px(4)
            }

            Rectangle {
                width: parent.width
                height: Theme.px(52)
                radius: Theme.radius
                color: Theme.card

                Text {
                    anchors.left: parent.left
                    anchors.leftMargin: Theme.px(14)
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("清空观看历史")
                    color: Theme.text
                    font.pixelSize: Theme.px(13)
                }

                Text {
                    anchors.right: parent.right
                    anchors.rightMargin: Theme.px(14)
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("共 %1 条").arg(Settings.history.length)
                    color: Theme.faint
                    font.pixelSize: Theme.px(11)
                }

                MouseArea {
                    anchors.fill: parent
                    onClicked: Settings.clearHistory()
                }
            }

            // ---------- 更新 ----------
            Text {
                text: qsTr("更新")
                color: Theme.sub
                font.pixelSize: Theme.px(11)
                leftPadding: Theme.px(4)
            }

            Rectangle {
                id: updateCard
                width: parent.width
                radius: Theme.radius
                color: Theme.card
                height: updateColumn.height + Theme.px(28)

                // 「已是最新」和「拉不到清单」必须分得开，否则断网时也会写「已是最新版本」
                readonly property string stage: Updater.stage
                readonly property string statusText: {
                    if (Updater.checking)
                        return qsTr("正在检查更新…")
                    if (stage === "probing")
                        return qsTr("正在选择下载线路…")
                    if (stage === "downloading")
                        return Updater.progress >= 0
                               ? qsTr("正在下载更新 %1%").arg(Updater.progress)
                               : qsTr("正在下载更新…")
                    // 第二段：下载已落盘，正在和 GitHub 官方 digest 比对
                    if (stage === "verifying")
                        return Updater.verifyProgress >= 0
                               ? qsTr("正在校验更新包 %1%").arg(Updater.verifyProgress)
                               : qsTr("正在校验更新包…")
                    if (stage === "ready")
                        return qsTr("校验通过，正在调用系统安装…")
                    if (stage === "failed" && Updater.lastResult.length > 0)
                        return Updater.lastResult
                    if (Updater.downloadedPath.length > 0)
                        return qsTr("更新包已下载，点「安装更新」继续")
                    if (Updater.hasUpdate)
                        return qsTr("发现新版本 v%1").arg(Updater.remoteVersion)
                    return Updater.lastResult.length > 0 ? Updater.lastResult : qsTr("尚未检查")
                }

                // 字节数转人类可读（下载段右侧显示「31.7 MB / 31.7 MB」）
                function fmtSize(n) {
                    if (!n || n <= 0) return "—"
                    if (n >= 1048576) return (n / 1048576).toFixed(1) + " MB"
                    if (n >= 1024) return (n / 1024).toFixed(0) + " KB"
                    return n + " B"
                }

                Column {
                    id: updateColumn
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: Theme.px(14)
                    spacing: Theme.px(12)

                    Item {
                        width: parent.width
                        height: Math.max(updLabels.height, checkBtn.height)

                        Column {
                            id: updLabels
                            anchors.left: parent.left
                            anchors.verticalCenter: parent.verticalCenter
                            width: parent.width - Theme.px(104)
                            spacing: Theme.px(3)

                            Text {
                                text: qsTr("福瑞哔哩 v%1").arg(AppVersion)
                                color: Theme.text
                                font.pixelSize: Theme.px(13)
                                font.bold: true
                            }
                            Text {
                                width: parent.width
                                text: updateCard.statusText
                                color: Updater.hasUpdate ? Theme.pink
                                                         : (Updater.checking || Updater.downloading
                                                            ? Theme.text : Theme.faint)
                                font.pixelSize: Theme.px(11)
                                wrapMode: Text.Wrap
                            }
                        }

                        Rectangle {
                            id: checkBtn
                            width: Theme.px(88)
                            height: Theme.px(32)
                            radius: height / 2
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            enabled: !Updater.checking && !Updater.downloading
                            opacity: enabled ? 1 : 0.45
                            color: Theme.bg
                            border.width: 1
                            border.color: Theme.line

                            Text {
                                anchors.centerIn: parent
                                text: Updater.checking ? qsTr("检查中…") : qsTr("检查更新")
                                color: Theme.text
                                font.pixelSize: Theme.px(11)
                            }

                            MouseArea {
                                anchors.fill: parent
                                enabled: parent.enabled
                                onClicked: Updater.checkForUpdates()
                            }
                        }
                    }

                    Item {
                        width: parent.width
                        height: Math.max(autoUpdLabels.height, autoUpdSwitch.height)

                        Column {
                            id: autoUpdLabels
                            anchors.left: parent.left
                            anchors.verticalCenter: parent.verticalCenter
                            width: parent.width - Theme.px(70)
                            spacing: Theme.px(3)

                            Text {
                                text: qsTr("启动时自动检查")
                                color: Theme.text
                                font.pixelSize: Theme.px(13)
                            }
                            Text {
                                width: parent.width
                                text: qsTr("只读取 GitHub 上的版本清单，不上报任何信息；有更新也不弹窗打扰")
                                color: Theme.faint
                                font.pixelSize: Theme.px(10)
                                wrapMode: Text.Wrap
                            }
                        }

                        CompSwitch {
                            id: autoUpdSwitch
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            checked: Settings.autoCheckUpdate
                            onToggled: Settings.autoCheckUpdate = checked
                        }
                    }

                    Text {
                        width: parent.width
                        visible: Settings.lastCheckAt.length > 0
                        text: qsTr("上次检查：") + page.formatTime(Settings.lastCheckAt)
                              + qsTr(" · ") + Updater.platformName
                        color: Theme.faint
                        font.pixelSize: Theme.px(10)
                        wrapMode: Text.Wrap
                    }

                    // 有新版本 / 已下载时才展开下面这块
                    Column {
                        width: parent.width
                        spacing: Theme.px(10)
                        visible: Updater.hasUpdate || Updater.downloadedPath.length > 0

                        Rectangle {
                            width: parent.width
                            height: 1
                            color: Theme.line
                        }

                        Text {
                            text: qsTr("更新说明")
                            color: Theme.text
                            font.pixelSize: Theme.px(12)
                        }

                        Text {
                            id: changelogText
                            width: parent.width
                            text: Updater.changelog.length > 0 ? Updater.changelog
                                                               : qsTr("该版本未提供说明")
                            color: Theme.sub
                            font.pixelSize: Theme.px(11)
                            lineHeight: 1.5
                            wrapMode: Text.Wrap
                            elide: Text.ElideRight
                            maximumLineCount: page.changelogExpanded ? 1000 : 7
                        }

                        Text {
                            // maximumLineCount 会把 lineCount 限制在 7，判断截断要用 truncated
                            visible: changelogText.truncated || page.changelogExpanded
                            text: page.changelogExpanded ? qsTr("收起") : qsTr("展开全部")
                            color: Theme.pink
                            font.pixelSize: Theme.px(11)

                            MouseArea {
                                anchors.fill: parent
                                anchors.margins: -Theme.px(6)
                                onClicked: page.changelogExpanded = !page.changelogExpanded
                            }
                        }

                        // 两段式进度：下载段 → 校验段。两段各有自己的轨道，
                        // 一眼能看出卡在「下载」还是「校验」，而不是一根条走两遍让人以为重来。
                        Column {
                            width: parent.width
                            spacing: Theme.px(6)
                            visible: Updater.downloading || Updater.verifying
                                     || Updater.downloadedPath.length > 0

                            // —— 第一段：下载 ——
                            Item {
                                width: parent.width
                                height: Theme.px(14)

                                Text {
                                    id: dlLabel
                                    anchors.left: parent.left
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: Theme.px(28)
                                    text: qsTr("下载")
                                    color: Theme.sub
                                    font.pixelSize: Theme.px(10)
                                }

                                Item {
                                    anchors.left: dlLabel.right
                                    anchors.right: dlPct.left
                                    anchors.rightMargin: Theme.px(8)
                                    anchors.verticalCenter: parent.verticalCenter
                                    height: Theme.px(6)

                                    Rectangle {
                                        anchors.fill: parent
                                        radius: height / 2
                                        color: Theme.bg
                                    }

                                    Rectangle {
                                        // 总大小未知（progress<0）时用一段固定宽度 + 半透明表示
                                        // 「在动但不知道还剩多少」
                                        width: Updater.progress < 0
                                               ? (Updater.downloading ? parent.width * 0.35 : 0)
                                               : parent.width
                                                 * Math.min(100, Math.max(0, Updater.progress)) / 100
                                        height: parent.height
                                        radius: height / 2
                                        color: Theme.pink
                                        opacity: Updater.progress < 0 && Updater.downloading ? 0.4 : 1

                                        Behavior on width {
                                            NumberAnimation { duration: 180 }
                                        }
                                    }
                                }

                                Text {
                                    id: dlPct
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: Theme.px(88)
                                    horizontalAlignment: Text.AlignRight
                                    text: Updater.downloading
                                          ? updateCard.fmtSize(Updater.downloadedBytes) + " / "
                                            + updateCard.fmtSize(Updater.totalBytes)
                                          : (Updater.downloadedPath.length > 0 ? qsTr("已完成") : "")
                                    color: Theme.faint
                                    font.pixelSize: Theme.px(10)
                                    elide: Text.ElideLeft
                                }
                            }

                            // —— 第二段：校验（SHA-256 对照官方 digest）——
                            Item {
                                width: parent.width
                                height: Theme.px(14)

                                Text {
                                    id: vfLabel
                                    anchors.left: parent.left
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: Theme.px(28)
                                    text: qsTr("校验")
                                    color: Theme.sub
                                    font.pixelSize: Theme.px(10)
                                }

                                Item {
                                    anchors.left: vfLabel.right
                                    anchors.right: vfPct.left
                                    anchors.rightMargin: Theme.px(8)
                                    anchors.verticalCenter: parent.verticalCenter
                                    height: Theme.px(6)

                                    Rectangle {
                                        anchors.fill: parent
                                        radius: height / 2
                                        color: Theme.bg
                                    }

                                    Rectangle {
                                        // 校验段的进度是「算到第几个字节」，不透明底、颜色稍浅，
                                        // 与下载段的实心进度区分开
                                        width: Updater.verifyProgress < 0
                                               ? (Updater.verifying ? parent.width * 0.25 : 0)
                                               : parent.width
                                                 * Math.min(100, Math.max(0, Updater.verifyProgress)) / 100
                                        height: parent.height
                                        radius: height / 2
                                        color: Theme.pink
                                        opacity: Updater.verifyProgress < 0 && Updater.verifying ? 0.3 : 0.6

                                        Behavior on width {
                                            NumberAnimation { duration: 180 }
                                        }
                                    }
                                }

                                Text {
                                    id: vfPct
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: Theme.px(88)
                                    horizontalAlignment: Text.AlignRight
                                    text: Updater.verifying
                                          ? (Updater.verifyProgress >= 0
                                             ? Updater.verifyProgress + "%" : qsTr("校验中…"))
                                          : (Updater.downloadedPath.length > 0 ? qsTr("已通过") : "")
                                    color: Theme.faint
                                    font.pixelSize: Theme.px(10)
                                    elide: Text.ElideLeft
                                }
                            }
                        }

                        Row {
                            spacing: Theme.px(8)

                            Rectangle {
                                id: actionBtn
                                width: Theme.px(96)
                                height: Theme.px(34)
                                radius: height / 2
                                // 校验中不给点：正在比对哈希，这时重新下载会把文件删掉，
                                // 校验线程读到一半就没数据了
                                color: Updater.verifying ? Theme.faint : Theme.pink

                                Text {
                                    id: actionText
                                    anchors.centerIn: parent
                                    text: Updater.verifying ? qsTr("校验中…")
                                          : Updater.downloadedPath.length > 0 ? qsTr("安装更新")
                                          : (Updater.downloading || Updater.stage === "probing")
                                            ? qsTr("重新下载")
                                            : qsTr("下载更新")
                                    color: "white"
                                    font.pixelSize: Theme.px(12)
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    // 下载中点主按钮＝重新下载（作废旧请求从头来）：
                                    // 线路卡死或断网时用户必须能自救
                                    enabled: !Updater.verifying
                                             && (Updater.hasUpdate
                                                 || Updater.downloadedPath.length > 0
                                                 || Updater.downloading)
                                    onClicked: {
                                        if (Updater.downloadedPath.length > 0)
                                            Updater.installUpdate()
                                        else
                                            Updater.downloadUpdate()
                                    }
                                }
                            }

                            Rectangle {
                                width: Theme.px(64)
                                height: Theme.px(34)
                                radius: height / 2
                                visible: Updater.downloading || Updater.verifying
                                color: Theme.bg
                                border.width: 1
                                border.color: Theme.line

                                Text {
                                    anchors.centerIn: parent
                                    text: qsTr("取消")
                                    color: Theme.sub
                                    font.pixelSize: Theme.px(11)
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    onClicked: Updater.cancelDownload()
                                }
                            }

                            // 车机禁止应用内安装时的退路：把包复制到公共「下载」目录，
                            // 再用系统文件管理器手动装（桌面版复制到系统下载目录）
                            Rectangle {
                                width: Theme.px(112)
                                height: Theme.px(34)
                                radius: height / 2
                                visible: !Updater.downloading && !Updater.verifying
                                         && Updater.downloadedPath.length > 0
                                color: Theme.bg
                                border.width: 1
                                border.color: Theme.line

                                Text {
                                    anchors.centerIn: parent
                                    text: Qt.platform.os === "android" ? qsTr("复制到下载目录")
                                                                       : qsTr("复制到下载目录")
                                    color: Theme.sub
                                    font.pixelSize: Theme.px(11)
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    onClicked: Updater.copyToDownloads()
                                }
                            }

                            // 桌面端才有「打开所在目录」的意义（Android 私有目录进不去，
                            // 上一步的复制已经解决了这个问题）
                            Rectangle {
                                width: Theme.px(96)
                                height: Theme.px(34)
                                radius: height / 2
                                visible: Qt.platform.os !== "android"
                                         && !Updater.downloading && !Updater.verifying
                                         && Updater.downloadedPath.length > 0
                                color: Theme.bg
                                border.width: 1
                                border.color: Theme.line

                                Text {
                                    anchors.centerIn: parent
                                    text: qsTr("打开所在目录")
                                    color: Theme.sub
                                    font.pixelSize: Theme.px(11)
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    onClicked: Updater.openDownloadFolder()
                                }
                            }
                        }

                        // 复制结果：把实际文件名（系统可能加 (1)(2) 后缀）告诉用户，
                        // 否则他去文件管理器里找不到同名文件
                        Text {
                            width: parent.width
                            visible: Updater.copiedName.length > 0
                            text: qsTr("已在「下载」目录：") + Updater.copiedName
                            color: Theme.pink
                            font.pixelSize: Theme.px(10)
                            wrapMode: Text.WrapAnywhere
                        }
                    }

                    Text {
                        width: parent.width
                        visible: page.updateNotice.length > 0
                        text: page.updateNotice
                        color: Theme.sub
                        font.pixelSize: Theme.px(10)
                        wrapMode: Text.WrapAnywhere
                    }
                }
            }

            // ---------- 关于 ----------
            Text {
                text: qsTr("关于")
                color: Theme.sub
                font.pixelSize: Theme.px(11)
                leftPadding: Theme.px(4)
            }

            Rectangle {
                width: parent.width
                height: aboutColumn.height + Theme.px(28)
                radius: Theme.radius
                color: Theme.card

                Column {
                    id: aboutColumn
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: Theme.px(14)
                    spacing: Theme.px(8)

                    Text {
                        text: qsTr("福瑞哔哩 · 哔哩哔哩第三方客户端")
                        color: Theme.text
                        font.pixelSize: Theme.px(13)
                        font.bold: true
                    }
                    Text {
                        width: parent.width
                        text: qsTr("Qt 6 + QML 实现，逻辑与界面分离；手机、车机横屏/竖屏/分屏共用同一套代码，按窗口尺寸自动切换窄屏与宽屏布局。数据来自哔哩哔哩公开 Web 接口，仅供学习交流。")
                        color: Theme.sub
                        font.pixelSize: Theme.px(11)
                        wrapMode: Text.Wrap
                        lineHeight: 1.45
                    }
                    Text {
                        text: qsTr("v%1").arg(AppVersion)
                        color: Theme.faint
                        font.pixelSize: Theme.px(10)
                    }
                }
            }
        }
    }
}
