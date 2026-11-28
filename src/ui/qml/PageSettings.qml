import QtQuick
import QtQuick.Controls
import BiliQml

Item {
    id: page
    readonly property bool wide: width >= 900
    signal backRequested()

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
                        text: qsTr("未登录时最高 720P，登录后可解锁更高清晰度")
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

                    Item {
                        width: parent.width
                        height: Math.max(carLabels.height, carSwitch.height)

                        Column {
                            id: carLabels
                            anchors.left: parent.left
                            anchors.verticalCenter: parent.verticalCenter
                            width: parent.width - Theme.px(76)
                            spacing: Theme.px(3)

                            Text {
                                text: qsTr("车机模式")
                                color: Theme.text
                                font.pixelSize: Theme.px(13)
                            }
                            Text {
                                width: parent.width
                                text: qsTr("强制横屏宽布局、放大字号，适配中控大屏")
                                color: Theme.faint
                                font.pixelSize: Theme.px(10)
                                wrapMode: Text.Wrap
                                elide: Text.ElideRight
                                maximumLineCount: 2
                            }
                        }

                        CompSwitch {
                            id: carSwitch
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            checked: Settings.carMode
                            onToggled: Settings.carMode = checked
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
                        text: qsTr("福瑞哔哩哔哩 · 哔哩哔哩第三方客户端")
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
