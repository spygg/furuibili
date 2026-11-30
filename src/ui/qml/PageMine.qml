import QtQuick
import BiliQml

Item {
    id: page
    property bool wide: false
    signal videoRequested(string bvid)
    signal settingsRequested()
    signal loginRequested()
    signal downloadRequested()
    // 用户卡片的 动态/关注/粉丝 统计点击 → 跳到「关注」页（该页即关注UP的动态feed）
    signal followingRequested()
    readonly property int cellMinWidth: wide ? Theme.px(262)
                                             : (width >= 640 ? Theme.px(204) : Theme.px(158))

    function scrollTo(target) {
        if (!target)
            return
        flick.contentY = Math.max(0, target.y - Theme.px(8))
    }

    Flickable {
        id: flick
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

            // 用户卡片：参考国际版「我的」，头像 / 昵称 / 等级 / 硬币 / 关注粉丝统计
            Rectangle {
                width: parent.width
                height: Theme.px(Account.loggedIn ? 178 : 116)
                radius: Theme.radius
                gradient: Gradient {
                    orientation: Gradient.Horizontal
                    GradientStop { position: 0.0; color: Theme.heroStart }
                    GradientStop { position: 1.0; color: Theme.heroEnd }
                }

                Item {
                    x: Theme.px(18)
                    y: Theme.px(18)
                    width: Theme.px(64)
                    height: Theme.px(64)

                    Rectangle {
                        anchors.fill: parent
                        radius: width / 2
                        // 深色下不能是纯白圆盘：整块白压在深色渐变上非常刺眼
                        color: Theme.card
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
                    x: Theme.px(98)
                    y: Theme.px(20)
                    width: parent.width - x - Theme.px(18)
                    spacing: Theme.px(6)

                    Row {
                        width: parent.width
                        spacing: Theme.px(8)

                        Text {
                            text: Account.loggedIn ? Account.userName : qsTr("未登录")
                            color: Theme.text
                            font.pixelSize: Theme.px(19)
                            font.bold: true
                            elide: Text.ElideRight
                            width: Math.min(implicitWidth, parent.width - Theme.px(44))
                        }

                        Rectangle {
                            visible: Account.loggedIn
                            width: Theme.px(30)
                            height: Theme.px(16)
                            radius: Theme.px(3)
                            color: "#FF6699"
                            anchors.verticalCenter: parent.verticalCenter

                            Text {
                                anchors.centerIn: parent
                                text: "LV" + Account.level
                                color: "white"
                                font.pixelSize: Theme.px(9)
                                font.bold: true
                            }
                        }
                    }

                    Rectangle {
                        visible: Account.loggedIn
                        width: memberLabel.implicitWidth + Theme.px(14)
                        height: Theme.px(18)
                        radius: Theme.px(3)
                        color: Theme.pinkSoft
                        border.width: 1
                        border.color: Theme.pink

                        Text {
                            id: memberLabel
                            anchors.centerIn: parent
                            text: Account.vip ? qsTr("大会员") : qsTr("正式会员")
                            color: Theme.pinkDark
                            font.pixelSize: Theme.px(9)
                        }
                    }

                    Text {
                        text: Account.loggedIn
                              ? qsTr("UID %1").arg(Account.userMid)
                              : qsTr("游客模式 · 扫码登录后同步账号")
                        color: Theme.sub
                        font.pixelSize: Theme.px(11)
                        elide: Text.ElideRight
                        width: parent.width
                    }

                    Text {
                        visible: Account.loggedIn
                        text: qsTr("B币 %1    硬币 %2")
                                  .arg(Account.bCoins.toFixed(1))
                                  .arg(Account.coins)
                        color: Theme.sub
                        font.pixelSize: Theme.px(11)
                    }
                }

                // 登录 / 退出
                Rectangle {
                    id: loginAction
                    anchors.right: parent.right
                    anchors.rightMargin: Theme.px(16)
                    anchors.top: parent.top
                    anchors.topMargin: Theme.px(20)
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

                // 动态 / 关注 / 粉丝（点击跳转对应页面）
                Row {
                    visible: Account.loggedIn
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    anchors.leftMargin: Theme.px(18)
                    anchors.rightMargin: Theme.px(18)
                    anchors.bottomMargin: Theme.px(12)

                    Repeater {
                        model: [
                            { value: "0", label: qsTr("动态"), action: "following" },
                            { value: Account.followingCount, label: qsTr("关注"), action: "following" },
                            { value: Account.followerCount, label: qsTr("粉丝"), action: "following" }
                        ]

                        // delegate 必须是 Item：Column 的子项不能用 fill/centerIn 锚定
                        //（之前直接拿 Column 当 delegate、里面塞 anchors.fill 的
                        // MouseArea，触发 "Column will not function"，整行统计都不渲染）
                        delegate: Item {
                            width: parent.width / 3
                            height: Theme.px(40)

                            Column {
                                anchors.centerIn: parent
                                spacing: Theme.px(2)

                                Text {
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    text: modelData.value
                                    color: statMouse.containsPress ? Theme.pink : Theme.text
                                    font.pixelSize: Theme.px(16)
                                    font.bold: true
                                }

                                Text {
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    text: modelData.label
                                    color: statMouse.containsPress ? Theme.pink : Theme.sub
                                    font.pixelSize: Theme.px(10)
                                }
                            }

                            MouseArea {
                                id: statMouse
                                anchors.fill: parent
                                anchors.margins: -Theme.px(6)
                                onClicked: {
                                    // 动态/粉丝暂无独立页面：动态feed就是关注页内容，先统一跳关注页
                                    if (modelData.action === "following")
                                        page.followingRequested()
                                }
                            }
                        }
                    }
                }
            }

            // 快捷入口
            Rectangle {
                width: parent.width
                height: Theme.px(80)
                radius: Theme.radius
                color: Theme.card

                Row {
                    anchors.fill: parent

                    Repeater {
                        model: [
                            { icon: "assets/ic_history.svg", label: qsTr("历史记录"), action: "history" },
                            { icon: "assets/ic_star.svg", label: qsTr("我的收藏"), action: "fav" },
                            { icon: "assets/ic_download.svg", label: qsTr("离线缓存"), action: "download" }
                        ]

                        delegate: Item {
                            width: parent.width / 3
                            height: parent.height

                            Column {
                                anchors.centerIn: parent
                                spacing: Theme.px(6)

                                Rectangle {
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    width: Theme.px(40)
                                    height: Theme.px(40)
                                    radius: width / 2
                                    color: Theme.pinkSoft

                                    Glyph {
                                        anchors.centerIn: parent
                                        source: modelData.icon
                                        size: Theme.px(20)
                                        color: Theme.pink
                                    }
                                }

                                Text {
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    text: modelData.label
                                    color: Theme.text
                                    font.pixelSize: Theme.px(11)
                                }
                            }

                            MouseArea {
                                anchors.fill: parent
                                onClicked: {
                                    if (modelData.action === "download")
                                        page.downloadRequested()
                                    else if (modelData.action === "history")
                                        page.scrollTo(historyHeader)
                                    else
                                        page.scrollTo(favHeader)
                                }
                            }
                        }
                    }
                }
            }

            // 继续观看
            Item {
                id: historyHeader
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
                id: favHeader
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

            // 我的服务
            Text {
                text: qsTr("我的服务")
                color: Theme.text
                font.pixelSize: Theme.px(15)
                font.bold: true
            }

            Column {
                width: parent.width
                spacing: 1

                Repeater {
                    model: {
                        var items = [
                            { label: qsTr("设置"), hint: qsTr("画质 / 弹幕 / 更新"), action: "settings", icon: "assets/ic_setting.svg" },
                            { label: qsTr("关于福瑞哔哩"), hint: qsTr("Qt 6 + QML 客户端"), action: "settings", icon: "assets/logo.svg" }
                        ]
                        if (Account.loggedIn) {
                            items.push({
                                label: qsTr("退出登录"),
                                hint: Account.userName,
                                action: "logout",
                                icon: "assets/ic_login.svg"
                            })
                        }
                        return items
                    }

                    delegate: Rectangle {
                        width: parent.width
                        height: Theme.px(54)
                        radius: Theme.radiusSmall
                        color: Theme.card

                        Glyph {
                            id: rowIcon
                            anchors.left: parent.left
                            anchors.leftMargin: Theme.px(14)
                            anchors.verticalCenter: parent.verticalCenter
                            source: modelData.icon
                            size: Theme.px(17)
                            color: modelData.action === "logout" ? Theme.pink : Theme.sub
                        }

                        Text {
                            anchors.left: rowIcon.right
                            anchors.leftMargin: Theme.px(10)
                            anchors.verticalCenter: parent.verticalCenter
                            text: modelData.label
                            color: modelData.action === "logout" ? Theme.pinkDark : Theme.text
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
                                if (modelData.action === "logout")
                                    Account.logout()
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
