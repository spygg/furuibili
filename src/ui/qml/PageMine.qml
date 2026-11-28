import QtQuick
import BiliQml

Item {
    id: page
    property bool wide: false
    signal videoRequested(string bvid)
    signal settingsRequested()
    signal loginRequested()
    signal downloadRequested()
    readonly property int cellMinWidth: wide ? Theme.px(262)
                                             : (width >= 640 ? Theme.px(204) : Theme.px(158))

    Flickable {
        anchors.fill: parent
        contentWidth: width
        contentHeight: column.height + Theme.px(30)
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        Column {
            id: column
            x: page.wide ? 28 : Theme.margin
            width: parent.width - x * 2
            spacing: Theme.px(16)

            Item { width: 1; height: Theme.px(4) }

            // 用户卡片：未登录是渐变引导卡，已登录显示头像 / 昵称 / 等级
            Rectangle {
                width: parent.width
                height: Theme.px(104)
                radius: Theme.radius
                gradient: Gradient {
                    orientation: Gradient.Horizontal
                    GradientStop { position: 0.0; color: "#FFE3EC" }
                    GradientStop { position: 1.0; color: "#E8F6FF" }
                }

                Row {
                    anchors.left: parent.left
                    anchors.leftMargin: Theme.px(18)
                    anchors.right: loginAction.left
                    anchors.rightMargin: Theme.px(12)
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.px(14)

                    Item {
                        width: Theme.px(56)
                        height: Theme.px(56)
                        anchors.verticalCenter: parent.verticalCenter

                        Rectangle {
                            anchors.fill: parent
                            radius: width / 2
                            color: "white"
                            border.width: 2
                            border.color: Theme.pink
                            visible: !Account.loggedIn

                            Text {
                                anchors.centerIn: parent
                                text: "未"
                                color: Theme.pink
                                font.pixelSize: Theme.px(20)
                                font.bold: true
                            }
                        }

                        RoundedImage {
                            anchors.fill: parent
                            radius: width / 2
                            visible: Account.loggedIn
                            source: Account.loggedIn && Account.userFace.length > 0
                                    ? Bili.img(Account.userFace) : ""
                            placeholder: Theme.pinkSoft
                        }
                    }

                    Column {
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.px(5)
                        width: parent.width - Theme.px(70)

                        Text {
                            text: Account.loggedIn ? Account.userName : qsTr("未登录")
                            color: Theme.text
                            font.pixelSize: Theme.px(18)
                            font.bold: true
                            elide: Text.ElideRight
                            width: parent.width
                        }

                        Text {
                            text: Account.loggedIn
                                  ? qsTr("UID %1 · LV%2 · 大会员").arg(Account.userMid).arg(Account.level)
                                  : qsTr("游客模式 · 扫码登录后同步账号")
                            color: "#7A7F87"
                            font.pixelSize: Theme.px(11)
                            elide: Text.ElideRight
                            width: parent.width
                        }
                    }
                }

                // 右侧动作：未登录「登录」，已登录「退出」
                Rectangle {
                    id: loginAction
                    anchors.right: parent.right
                    anchors.rightMargin: Theme.px(16)
                    anchors.verticalCenter: parent.verticalCenter
                    width: Theme.px(Account.loggedIn ? 64 : 60)
                    height: Theme.px(30)
                    radius: height / 2
                    color: Account.loggedIn ? Qt.rgba(1, 1, 1, 0.75) : Theme.pink
                    border.width: Account.loggedIn ? 1 : 0
                    border.color: Theme.pink

                    Text {
                        anchors.centerIn: parent
                        text: Account.loggedIn ? qsTr("退出") : qsTr("登录")
                        color: Account.loggedIn ? Theme.pinkDark : "white"
                        font.pixelSize: Theme.px(12)
                        font.bold: true
                    }

                    MouseArea {
                        anchors.fill: parent
                        onClicked: {
                            if (Account.loggedIn)
                                Account.logout()
                            else
                                page.loginRequested()
                        }
                    }
                }
            }

            // 继续观看
            Item {
                width: parent.width
                height: Theme.px(26)
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("继续观看")
                    color: Theme.text
                    font.pixelSize: Theme.px(15)
                    font.bold: true
                }
                Text {
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("清空")
                    color: Theme.sub
                    font.pixelSize: Theme.px(11)
                    visible: Settings.history.length > 0
                    MouseArea {
                        anchors.fill: parent
                        anchors.margins: -8
                        onClicked: Settings.clearHistory()
                    }
                }
            }

            Flickable {
                width: parent.width
                height: Settings.history.length > 0 ? Theme.px(126) : 0
                contentWidth: historyRow.width
                flickableDirection: Flickable.HorizontalFlick
                clip: true
                visible: height > 0
                boundsBehavior: Flickable.StopAtBounds

                Row {
                    id: historyRow
                    spacing: Theme.px(10)

                    Repeater {
                        model: Settings.history

                        delegate: CompVideoCard {
                            width: Theme.px(150)
                            video: modelData
                            onClicked: page.videoRequested(modelData.bvid)
                        }
                    }
                }
            }

            Item {
                width: parent.width
                height: Theme.px(46)
                visible: Settings.history.length === 0

                Text {
                    anchors.centerIn: parent
                    text: qsTr("还没有观看记录，去看看首页推荐吧")
                    color: Theme.sub
                    font.pixelSize: Theme.px(12)
                }
            }

            // 我的收藏
            Item {
                width: parent.width
                height: Theme.px(26)
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("我的收藏")
                    color: Theme.text
                    font.pixelSize: Theme.px(15)
                    font.bold: true
                }
                Text {
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    text: Settings.favorites.length + qsTr(" 个视频")
                    color: Theme.sub
                    font.pixelSize: Theme.px(11)
                }
            }

            CompVideoGrid {
                width: parent.width
                visible: Settings.favorites.length > 0
                varModel: true
                model: Settings.favorites
                minCellWidth: page.cellMinWidth
                onItemActivated: (video) => page.videoRequested(video.bvid)
            }

            Item {
                width: parent.width
                height: Theme.px(52)
                visible: Settings.favorites.length === 0

                Text {
                    anchors.centerIn: parent
                    text: qsTr("在视频页点击星标即可收藏")
                    color: Theme.sub
                    font.pixelSize: Theme.px(12)
                }
            }

            // 入口
            Column {
                width: parent.width
                spacing: 1

                Repeater {
                    model: [
                        { label: "我的下载", hint: qsTr("任务队列与已下载文件"), action: "download" },
                        { label: "设置", hint: qsTr("画质 / 弹幕 / 车机模式"), action: "settings" },
                        { label: "关于福瑞哔哩哔哩", hint: qsTr("Qt 6 + QML 客户端"), action: "settings" }
                    ]

                    delegate: Rectangle {
                        width: parent.width
                        height: Theme.px(52)
                        radius: Theme.radiusSmall
                        color: Theme.card

                        Text {
                            anchors.left: parent.left
                            anchors.leftMargin: Theme.px(14)
                            anchors.verticalCenter: parent.verticalCenter
                            text: modelData.label
                            color: Theme.text
                            font.pixelSize: Theme.px(13)
                        }

                        Text {
                            anchors.right: arrow.left
                            anchors.rightMargin: Theme.px(6)
                            anchors.verticalCenter: parent.verticalCenter
                            text: modelData.hint
                            color: Theme.faint
                            font.pixelSize: Theme.px(11)
                        }

                        Glyph {
                            id: arrow
                            anchors.right: parent.right
                            anchors.rightMargin: Theme.px(12)
                            anchors.verticalCenter: parent.verticalCenter
                            source: "assets/ic_arrow.svg"
                            size: Theme.px(12)
                            color: Theme.faint
                        }

                        MouseArea {
                            anchors.fill: parent
                            onClicked: {
                                if (modelData.action === "download")
                                    page.downloadRequested()
                                else
                                    page.settingsRequested()
                            }
                        }
                    }
                }
            }
        }
    }
}
