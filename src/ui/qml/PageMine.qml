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
    readonly property int cellMinWidth: width >= Theme.px(1000) ? Theme.px(262)
                                             : (width >= 640 ? Theme.px(204) : Theme.px(158))

    // 当前展开的收藏夹（0 = 全部收起）。同一时刻只展开一个：
    // 收藏夹动辄十几个，全展开等于把整页铺满视频，又回到「不方便查看」的老问题。
    property real expandedFid: 0

    function toggleFolder(fid) {
        if (expandedFid === fid) {
            expandedFid = 0
            return
        }
        expandedFid = fid
        // 已经加载过同一个夹时 Bili 内部直接返回，不会重复请求
        Bili.loadFavoriteFolder(fid)
    }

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
            // 大屏（车机 1920）上不要把内容拉满：1828px 宽的用户卡会被拉成一条长带，
            // 收藏夹行也会宽到「标题在最左、数量在最右」的离谱程度。限宽居中，
            // 横屏 / 分屏 / 竖屏三种形态看起来一致。
            readonly property int maxContentWidth: Theme.px(1080)
            width: Math.min(parent.width - Theme.px(page.wide ? 56 : 32), maxContentWidth)
            x: Math.round((parent.width - width) / 2)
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

            // 登录后：收藏夹做成竖向列表，点一行展开这个夹的视频，再点收起。
            // 之前是横向标签 + 直接把选中夹的视频全铺在页面上 —— 收藏多了以后
            // 一进「我的」就是一大片视频，想找某个夹得先横着扒标签，翻起来很累。
            Column {
                id: favFolders
                width: parent.width
                spacing: Theme.px(8)
                visible: Account.loggedIn && Bili.favoriteFolders.count > 0

                Repeater {
                    model: Bili.favoriteFolders
                    delegate: Column {
                        id: folderBlock
                        width: favFolders.width
                        spacing: Theme.px(6)

                        // 是否展开：只认 page.expandedFid，同一时刻最多展开一个夹
                        readonly property bool open: page.expandedFid === model.fid
                        // 视频模型是全局唯一的一份，只有「当前已加载的那个夹」才显示内容，
                        // 否则切到别的夹时会把上一个夹的视频先显示出来
                        readonly property bool active: Bili.currentFavoriteId === model.fid

                        Rectangle {
                            id: folderRow
                            width: parent.width
                            height: Theme.px(52)
                            radius: Theme.radiusSmall
                            color: (folderRowMouse.containsMouse || folderBlock.open)
                                   ? Theme.hover : Theme.card
                            border.width: 1
                            border.color: folderBlock.open ? Theme.pink : Theme.line

                            Glyph {
                                x: Theme.px(14)
                                anchors.verticalCenter: parent.verticalCenter
                                source: "assets/ic_folder.svg"
                                size: Theme.px(17)
                                color: folderBlock.open ? Theme.pink : Theme.sub
                            }

                            Text {
                                id: folderTitle
                                anchors.left: parent.left
                                anchors.leftMargin: Theme.px(42)
                                anchors.right: folderCount.left
                                anchors.rightMargin: Theme.px(10)
                                anchors.verticalCenter: parent.verticalCenter
                                text: model.title
                                color: Theme.text
                                font.pixelSize: Theme.px(13)
                                elide: Text.ElideRight
                            }

                            Text {
                                id: folderCount
                                anchors.right: folderArrow.left
                                anchors.rightMargin: Theme.px(10)
                                anchors.verticalCenter: parent.verticalCenter
                                text: model.count + qsTr(" 个视频")
                                color: Theme.sub
                                font.pixelSize: Theme.px(11)
                            }

                            Glyph {
                                id: folderArrow
                                anchors.right: parent.right
                                anchors.rightMargin: Theme.px(14)
                                anchors.verticalCenter: parent.verticalCenter
                                source: "assets/ic_arrow.svg"
                                size: Theme.px(13)
                                color: folderBlock.open ? Theme.pink : Theme.sub
                                // 箭头朝右表示「收起」，转 90° 朝下表示「已展开」
                                rotation: folderBlock.open ? 90 : 0
                                Behavior on rotation {
                                    NumberAnimation { duration: 150; easing.type: Easing.OutCubic }
                                }
                            }

                            MouseArea {
                                id: folderRowMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: page.toggleFolder(model.fid)
                            }
                        }

                        // ---- 展开区 ----
                        Item {
                            width: parent.width
                            height: folderBlock.open ? expanded.height : 0
                            visible: height > 0

                            Column {
                                id: expanded
                                width: parent.width
                                spacing: Theme.px(8)

                                CompVideoGrid {
                                    width: parent.width
                                    visible: folderBlock.active && Bili.favoriteVideos.count > 0
                                    model: Bili.favoriteVideos
                                    minCellWidth: page.cellMinWidth
                                    onItemActivated: (video) => page.videoRequested(video.bvid)
                                }

                                Rectangle {
                                    width: parent.width
                                    height: Theme.px(34)
                                    radius: Theme.radiusSmall
                                    color: Theme.pinkSoft
                                    visible: folderBlock.active && Bili.favoriteHasMore
                                             && !Bili.favoriteLoading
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
                                    height: Theme.px(46)
                                    visible: folderBlock.active && Bili.favoriteLoading
                                             && Bili.favoriteVideos.count === 0
                                    Text {
                                        anchors.centerIn: parent
                                        text: qsTr("正在同步云端收藏夹…")
                                        color: Theme.sub
                                        font.pixelSize: Theme.px(12)
                                    }
                                }

                                Item {
                                    width: parent.width
                                    height: Theme.px(46)
                                    visible: folderBlock.active && !Bili.favoriteLoading
                                             && Bili.favoriteError.length === 0
                                             && Bili.favoriteVideos.count === 0
                                    Text {
                                        anchors.centerIn: parent
                                        text: qsTr("这个收藏夹还是空的")
                                        color: Theme.sub
                                        font.pixelSize: Theme.px(12)
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // 未登录：本机星标收藏（没有收藏夹概念，保持平铺）
            CompVideoGrid {
                width: parent.width
                visible: !Account.loggedIn && Settings.favorites.length > 0
                varModel: true
                model: Settings.favorites
                minCellWidth: page.cellMinWidth
                onItemActivated: (video) => page.videoRequested(video.bvid)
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
                         && Bili.favoriteError.length === 0
                         && Bili.favoriteFolders.count === 0
                Text {
                    anchors.centerIn: parent
                    text: qsTr("账号下还没有收藏夹")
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
