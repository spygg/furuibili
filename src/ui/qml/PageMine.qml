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

            // 我的收藏：登录后同步 B 站云端收藏夹，未登录保留本机收藏
            Item {
                width: parent.width
                height: Theme.px(26)
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("我的收藏") + (Account.loggedIn ? qsTr(" · 云端") : qsTr(" · 本地"))
                    color: Theme.text
                    font.pixelSize: Theme.px(15)
                    font.bold: true
                }
                Text {
                    anchors.right: favRefresh.left
                    anchors.rightMargin: Theme.px(10)
                    anchors.verticalCenter: parent.verticalCenter
                    visible: Account.loggedIn
                    text: Bili.favoriteLoading ? qsTr("同步中…")
                                              : (Bili.favoriteFolders.count + qsTr(" 个收藏夹"))
                    color: Theme.sub
                    font.pixelSize: Theme.px(11)
                }
                Text {
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    visible: !Account.loggedIn
                    text: Settings.favorites.length + qsTr(" 个视频")
                    color: Theme.sub
                    font.pixelSize: Theme.px(11)
                }
                Rectangle {
                    id: favRefresh
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    width: Theme.px(46)
                    height: Theme.px(24)
                    radius: height / 2
                    color: Theme.pinkSoft
                    visible: Account.loggedIn
                    Text {
                        anchors.centerIn: parent
                        text: qsTr("刷新")
                        color: Theme.pinkDark
                        font.pixelSize: Theme.px(11)
                    }
                    MouseArea {
                        anchors.fill: parent
                        onClicked: Bili.refreshFavorites()
                    }
                }
            }

            // 收藏夹切换（折叠夹类似横向标签）
            Flickable {
                id: favTabs
                width: parent.width
                height: Account.loggedIn && Bili.favoriteFolders.count > 0 ? Theme.px(38) : 0
                visible: height > 0
                contentWidth: favTabsRow.width
                flickableDirection: Flickable.HorizontalFlick
                clip: true
                boundsBehavior: Flickable.StopAtBounds

                Row {
                    id: favTabsRow
                    spacing: Theme.px(8)
                    Repeater {
                        model: Bili.favoriteFolders
                        delegate: Rectangle {
                            property bool selected: model.fid === Bili.currentFavoriteId
                            width: Math.max(Theme.px(76), favTabLabel.implicitWidth + Theme.px(22))
                            height: Theme.px(30)
                            radius: height / 2
                            color: selected ? Theme.pink : Theme.card
                            border.width: selected ? 0 : 1
                            border.color: Theme.pinkSoft

                            Text {
                                id: favTabLabel
                                anchors.centerIn: parent
                                text: model.title + " (" + model.count + ")"
                                color: selected ? "white" : Theme.text
                                font.pixelSize: Theme.px(11)
                                elide: Text.ElideRight
                            }
                            MouseArea {
                                anchors.fill: parent
                                onClicked: Bili.loadFavoriteFolder(model.fid)
                            }
                        }
                    }
                }
            }

            CompVideoGrid {
                width: parent.width
                visible: Account.loggedIn && Bili.favoriteVideos.count > 0
                model: Bili.favoriteVideos
                minCellWidth: page.cellMinWidth
                onItemActivated: (video) => page.videoRequested(video.bvid)
            }

            CompVideoGrid {
                width: parent.width
                visible: !Account.loggedIn && Settings.favorites.length > 0
                varModel: true
                model: Settings.favorites
                minCellWidth: page.cellMinWidth
                onItemActivated: (video) => page.videoRequested(video.bvid)
            }

            Rectangle {
                width: parent.width
                height: Theme.px(34)
                radius: Theme.radiusSmall
                color: Theme.pinkSoft
                visible: Account.loggedIn && Bili.favoriteHasMore && !Bili.favoriteLoading
                Text {
                    anchors.centerIn: parent
                    text: qsTr("加载更多")
                    color: Theme.pinkDark
                    font.pixelSize: Theme.px(12)
                }
                MouseArea {
                    anchors.fill: parent
                    onClicked: Bili.loadMoreFavoriteVideos()
                }
            }

            Item {
                width: parent.width
                height: Theme.px(52)
                visible: Account.loggedIn && Bili.favoriteLoading && Bili.favoriteVideos.count === 0
                Text {
                    anchors.centerIn: parent
                    text: qsTr("正在同步云端收藏夹…")
                    color: Theme.sub
                    font.pixelSize: Theme.px(12)
                }
            }

            Item {
                width: parent.width
                height: Theme.px(60)
                visible: Account.loggedIn && !Bili.favoriteLoading
                         && Bili.favoriteError.length > 0
                Column {
                    anchors.centerIn: parent
                    spacing: Theme.px(4)
                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: Bili.favoriteError
                        color: Theme.sub
                        font.pixelSize: Theme.px(11)
                        elide: Text.ElideRight
                        width: Math.min(page.width - Theme.px(40), Theme.px(320))
                    }
                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: qsTr("点击重试")
                        color: Theme.pinkDark
                        font.pixelSize: Theme.px(11)
                        MouseArea {
                            anchors.fill: parent
                            anchors.margins: -4
                            onClicked: Bili.refreshFavorites()
                        }
                    }
                }
            }

            Item {
                width: parent.width
                height: Theme.px(52)
                visible: Account.loggedIn && !Bili.favoriteLoading
                         && Bili.favoriteError.length === 0 && Bili.favoriteVideos.count === 0
                Text {
                    anchors.centerIn: parent
                    text: Bili.favoriteFolders.count > 0 ? qsTr("这个收藏夹还是空的")
                                                         : qsTr("账号下还没有收藏夹")
                    color: Theme.sub
                    font.pixelSize: Theme.px(12)
                }
            }

            Item {
                width: parent.width
                height: Theme.px(52)
                visible: !Account.loggedIn && Settings.favorites.length === 0
                Text {
                    anchors.centerIn: parent
                    text: qsTr("登录后同步云端收藏夹；未登录时星标仅保存在本机")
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
                        { label: "设置", hint: qsTr("画质 / 弹幕 / 更新"), action: "settings" },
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
