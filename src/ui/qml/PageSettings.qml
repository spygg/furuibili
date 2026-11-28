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
                        text: "v1.0.0"
                        color: Theme.faint
                        font.pixelSize: Theme.px(10)
                    }
                }
            }
        }
    }
}
