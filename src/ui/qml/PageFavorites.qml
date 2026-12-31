import QtQuick
import BiliQml

// 我的收藏（官方同款）：
//   顶部两个视图 —— 「收藏夹」列出所有收藏夹，点进去看这个夹的视频；
//   「视频」是跨收藏夹的全部收藏，按收藏时间倒序（fav/resource/list 的 type=1）。
// 从「我的」页进入（覆盖层），不再是「我的」页里直接铺一大片视频。
Item {
    id: page
    property bool wide: false

    // 0 = 收藏夹视图，1 = 视频视图
    property int view: 0
    // >0 表示已经点进某个收藏夹（收藏夹视图的第二层）
    property real openFolderId: 0
    property string openFolderTitle: ""
    property bool accountLoggedIn: false

    signal backRequested()
    signal videoRequested(string bvid)
    signal loginRequested()

    readonly property int sideMargin: wide ? 28 : Theme.margin
    readonly property int cellMinWidth: width >= Theme.px(1000) ? Theme.px(262)
                                             : (width >= 640 ? Theme.px(204) : Theme.px(158))
    // 收藏夹视图的二级页：标题跟着当前夹走
    readonly property string pageTitle: openFolderId > 0 ? openFolderTitle : qsTr("我的收藏")

    function goBack() {
        // 二级页先回到收藏夹列表，再回上一层
        if (openFolderId > 0) {
            openFolderId = 0
            openFolderTitle = ""
            return
        }
        page.backRequested()
    }

    function openFolder(fid, title) {
        openFolderId = fid
        openFolderTitle = title
        Bili.loadFavoriteFolder(fid)
    }

    // 给 Main 的返回键用：夹内先退回收藏夹列表（返回 true 表示这次返回已被消化）
    function handleBackKey() {
        if (openFolderId > 0) {
            openFolderId = 0
            openFolderTitle = ""
            return true
        }
        return false
    }

    function switchView(next) {
        if (view === next)
            return
        view = next
        openFolderId = 0
        if (next === 1 && Bili.allFavorites.count === 0)
            Bili.refreshAllFavorites()
    }

    function refresh() {
        if (!Account.loggedIn)
            return
        if (view === 1)
            Bili.refreshAllFavorites()
        else if (openFolderId > 0)
            Bili.loadFavoriteFolder(openFolderId, 1, true)
        else
            Bili.refreshFavorites()
    }

    Component.onCompleted: {
        accountLoggedIn = Account.loggedIn
        if (Account.loggedIn && Bili.favoriteFolders.count === 0)
            Bili.refreshFavorites()
    }

    Connections {
        target: Account
        function onProfileChanged() {
            const now = Account.loggedIn
            if (now === page.accountLoggedIn)
                return
            page.accountLoggedIn = now
            if (!now) {
                page.view = 0
                page.openFolderId = 0
                page.openFolderTitle = ""
                Bili.clearFavorites()
            } else if (page.visible) {
                if (page.view === 1)
                    Bili.refreshAllFavorites()
                else
                    page.refresh()
            }
        }
    }

    // 覆盖层页面必须自带不透明背景，否则会透出下面的「我的」页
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
                    onClicked: page.goBack()
                }
            }

            Text {
                anchors.verticalCenter: parent.verticalCenter
                width: Math.min(implicitWidth, page.width - Theme.px(140))
                text: page.pageTitle
                color: Theme.text
                font.pixelSize: Theme.px(16)
                font.bold: true
                elide: Text.ElideRight
            }
        }

        Rectangle {
            anchors.bottom: parent.bottom
            width: parent.width
            height: 1
            color: Theme.line
        }
    }

    // ------------------------------------------------------ 视图切换 ----
    // 只在收藏夹列表这一层显示；进了某个夹就隐藏，避免「夹内还在切视图」的歧义
    Item {
        id: segmentBar
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: backHeader.bottom
        height: visible ? Theme.px(52) : 0
        visible: Account.loggedIn && page.openFolderId === 0

        Rectangle {
            anchors.fill: parent
            color: Theme.card

            Rectangle {
                anchors.bottom: parent.bottom
                width: parent.width
                height: 1
                color: Theme.line
            }
        }

        Row {
            id: segmentRow
            x: page.sideMargin
            anchors.verticalCenter: parent.verticalCenter
            spacing: Theme.px(6)

            Repeater {
                model: [qsTr("收藏夹"), qsTr("视频")]

                delegate: Rectangle {
                    readonly property bool selected: page.view === index
                    width: Math.max(Theme.px(72), segLabel.implicitWidth + Theme.px(28))
                    height: Theme.px(30)
                    radius: height / 2
                    color: selected ? Theme.pink : Theme.bg
                    border.width: selected ? 0 : 1
                    border.color: Theme.line

                    Text {
                        id: segLabel
                        anchors.centerIn: parent
                        text: modelData
                        color: selected ? "white" : Theme.text
                        font.pixelSize: Theme.px(12)
                        font.bold: selected
                    }

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: page.switchView(index)
                    }
                }
            }
        }
    }

    // 未登录：两行提示 + 去登录
    Item {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: segmentBar.bottom
        anchors.bottom: parent.bottom
        visible: !Account.loggedIn

        Column {
            anchors.centerIn: parent
            spacing: Theme.px(10)

            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: qsTr("登录后可以查看云端收藏夹")
                color: Theme.sub
                font.pixelSize: Theme.px(13)
            }

            Rectangle {
                anchors.horizontalCenter: parent.horizontalCenter
                width: Theme.px(96)
                height: Theme.px(34)
                radius: height / 2
                color: Theme.pink

                Text {
                    anchors.centerIn: parent
                    text: qsTr("去登录")
                    color: "white"
                    font.pixelSize: Theme.px(13)
                }

                MouseArea {
                    anchors.fill: parent
                    onClicked: page.loginRequested()
                }
            }
        }
    }

    // ================= 收藏夹视图（列表 + 夹内视频） =================
    Flickable {
        id: folderList
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: segmentBar.bottom
        anchors.bottom: parent.bottom
        visible: Account.loggedIn && page.view === 0 && page.openFolderId === 0
        contentHeight: folderColumn.height + Theme.px(30)
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        Column {
            id: folderColumn
            x: page.sideMargin
            width: parent.width - page.sideMargin * 2
            spacing: Theme.px(8)

            Item { width: 1; height: Theme.px(10) }

            Repeater {
                model: Bili.favoriteFolders

                delegate: Rectangle {
                    id: folderRow
                    width: folderColumn.width
                    height: Theme.px(64)
                    radius: Theme.radius
                    color: folderMouse.containsMouse ? Theme.hover : Theme.card
                    border.width: 1
                    border.color: Theme.line

                    // 封面位：接口只给了标题与数量，没有封面图，用图标块占位
                    Rectangle {
                        id: thumb
                        x: Theme.px(10)
                        anchors.verticalCenter: parent.verticalCenter
                        width: Theme.px(44)
                        height: Theme.px(44)
                        radius: Theme.radiusSmall
                        color: Theme.pinkSoft

                        Glyph {
                            anchors.centerIn: parent
                            source: "assets/ic_folder.svg"
                            size: Theme.px(20)
                            color: Theme.pink
                        }
                    }

                    Column {
                        anchors.left: thumb.right
                        anchors.leftMargin: Theme.px(12)
                        anchors.right: folderArrow.left
                        anchors.rightMargin: Theme.px(10)
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.px(4)

                        Text {
                            width: parent.width
                            text: model.title
                            color: Theme.text
                            font.pixelSize: Theme.px(14)
                            elide: Text.ElideRight
                        }

                        Text {
                            text: model.count + qsTr(" 个视频")
                            color: Theme.sub
                            font.pixelSize: Theme.px(11)
                        }
                    }

                    Glyph {
                        id: folderArrow
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.px(12)
                        anchors.verticalCenter: parent.verticalCenter
                        source: "assets/ic_arrow.svg"
                        size: Theme.px(13)
                        color: Theme.faint
                    }

                    MouseArea {
                        id: folderMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: page.openFolder(model.fid, model.title)
                    }
                }
            }

            // 刷新失败 / 还没登录上
            Item {
                width: parent.width
                height: Theme.px(56)
                visible: !Bili.favoriteLoading && Bili.favoriteError.length > 0
                Text {
                    anchors.centerIn: parent
                    width: Math.min(parent.width - Theme.px(40), Theme.px(360))
                    horizontalAlignment: Text.AlignHCenter
                    text: Bili.favoriteError
                    color: Theme.sub
                    font.pixelSize: Theme.px(12)
                    wrapMode: Text.Wrap
                    MouseArea {
                        anchors.fill: parent
                        onClicked: page.refresh()
                    }
                }
            }

            Item {
                width: parent.width
                height: Theme.px(56)
                visible: Bili.favoriteLoading && Bili.favoriteFolders.count === 0
                Text {
                    anchors.centerIn: parent
                    text: qsTr("正在同步云端收藏夹…")
                    color: Theme.sub
                    font.pixelSize: Theme.px(12)
                }
            }

            Item {
                width: parent.width
                height: Theme.px(56)
                visible: !Bili.favoriteLoading && Bili.favoriteError.length === 0
                         && Bili.favoriteFolders.count === 0
                Text {
                    anchors.centerIn: parent
                    text: qsTr("账号下还没有收藏夹")
                    color: Theme.sub
                    font.pixelSize: Theme.px(12)
                }
            }
        }
    }

    // ================= 夹内视频 / 全部收藏 =================
    Flickable {
        id: videoList
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: segmentBar.bottom
        anchors.bottom: parent.bottom
        visible: Account.loggedIn && (page.view === 1 || page.openFolderId > 0)
        contentHeight: videoColumn.height + Theme.px(30)
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        Column {
            id: videoColumn
            x: page.sideMargin
            width: parent.width - page.sideMargin * 2
            spacing: Theme.px(10)

            Item { width: 1; height: Theme.px(10) }

            CompVideoGrid {
                width: parent.width
                varModel: false
                visible: page.view === 1 ? Bili.allFavorites.count > 0
                                         : Bili.favoriteVideos.count > 0
                model: page.view === 1 ? Bili.allFavorites : Bili.favoriteVideos
                minCellWidth: page.cellMinWidth
                onItemActivated: (video) => page.videoRequested(video.bvid)
            }

            Rectangle {
                width: parent.width
                height: Theme.px(34)
                radius: Theme.radiusSmall
                color: Theme.pinkSoft
                visible: page.view === 1
                         ? (Bili.allFavoritesHasMore && !Bili.allFavoritesLoading)
                         : (Bili.favoriteHasMore && !Bili.favoriteLoading)
                Text {
                    anchors.centerIn: parent
                    text: qsTr("加载更多")
                    color: Theme.pinkDark
                    font.pixelSize: Theme.px(12)
                }
                MouseArea {
                    anchors.fill: parent
                    onClicked: {
                        if (page.view === 1)
                            Bili.loadMoreAllFavorites()
                        else
                            Bili.loadMoreFavoriteVideos()
                    }
                }
            }

            Item {
                width: parent.width
                height: Theme.px(56)
                visible: page.view === 1
                         ? (Bili.allFavoritesLoading && Bili.allFavorites.count === 0)
                         : (Bili.favoriteLoading && Bili.favoriteVideos.count === 0)
                Text {
                    anchors.centerIn: parent
                    text: qsTr("正在加载…")
                    color: Theme.sub
                    font.pixelSize: Theme.px(12)
                }
            }

            Item {
                width: parent.width
                height: Theme.px(56)
                visible: page.view === 1
                         ? (!Bili.allFavoritesLoading && Bili.allFavoritesError.length > 0)
                         : (!Bili.favoriteLoading && Bili.favoriteError.length > 0)
                Text {
                    anchors.centerIn: parent
                    width: Math.min(parent.width - Theme.px(40), Theme.px(360))
                    horizontalAlignment: Text.AlignHCenter
                    text: page.view === 1 ? Bili.allFavoritesError : Bili.favoriteError
                    color: Theme.sub
                    font.pixelSize: Theme.px(12)
                    wrapMode: Text.Wrap
                    MouseArea {
                        anchors.fill: parent
                        onClicked: page.refresh()
                    }
                }
            }

            Item {
                width: parent.width
                height: Theme.px(56)
                visible: page.view === 1
                         ? (!Bili.allFavoritesLoading && Bili.allFavoritesError.length === 0
                            && Bili.allFavorites.count === 0)
                         : (!Bili.favoriteLoading && Bili.favoriteError.length === 0
                            && Bili.favoriteVideos.count === 0)
                Text {
                    anchors.centerIn: parent
                    text: page.view === 1 ? qsTr("还没有收藏任何视频") : qsTr("这个收藏夹还是空的")
                    color: Theme.sub
                    font.pixelSize: Theme.px(12)
                }
            }
        }
    }

    // 标题栏右侧「刷新」：跟随当前视图
    Rectangle {
        anchors.right: parent.right
        anchors.rightMargin: page.sideMargin
        anchors.top: parent.top
        anchors.topMargin: Theme.px(15)
        width: Theme.px(52)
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
            onClicked: page.refresh()
        }
    }
}
