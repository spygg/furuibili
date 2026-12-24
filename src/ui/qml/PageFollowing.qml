import QtQuick
import BiliQml

// 我的关注（官方同款两层结构）：
//   第一层列出已关注的 UP 主；
//   点进某位 UP 主后，第二层展示 TA 的最新投稿。
// 未登录时给出登录引导；登录后由 Bili.loadFollowing() 拉关注列表，
// Bili.loadUserVideos(mid, name) 拉某位 UP 主的最新投稿，均复用共享 Cookie 罐。
Item {
    id: page
    property bool wide: false
    signal videoRequested(string bvid)
    signal loginRequested()

    property bool initialized: false

    // 0 = 关注列表，1 = 某位 UP 主的投稿
    property bool showUserVideos: false
    property real selectedMid: 0
    property string selectedName: ""
    property string selectedFace: ""
    property string selectedSign: ""

    readonly property int sideMargin: wide ? 28 : Theme.margin
    readonly property int cellMinWidth: width >= Theme.px(1000) ? Theme.px(262)
                                             : (width >= 640 ? Theme.px(204) : Theme.px(158))

    function ensureLoaded() {
        if (!Account.loggedIn) {
            initialized = false
            return
        }
        if (!initialized) {
            initialized = true
            Bili.loadFollowing()
        }
    }

    function openUser(user) {
        const mid = Number(user.mid || 0)
        if (mid <= 0)
            return
        selectedMid = mid
        selectedName = String(user.name || "")
        selectedFace = String(user.face || "")
        selectedSign = String(user.sign || "")
        showUserVideos = true
        Bili.recordUserVisit(mid)
        Bili.loadUserVideos(mid, selectedName)
    }

    // 返回关注列表；返回 true 表示这次返回已被页面消化
    function backToFollowing() {
        if (!showUserVideos)
            return false
        showUserVideos = false
        return true
    }

    // 给 Main 的返回键用：看某位 UP 主的投稿时先退回关注列表
    function handleBackKey() {
        return backToFollowing()
    }

    function refresh() {
        if (!Account.loggedIn)
            return
        if (showUserVideos && selectedMid > 0)
            Bili.loadUserVideos(selectedMid, selectedName)
        else
            Bili.loadFollowing()
    }

    function resetUserView() {
        showUserVideos = false
        selectedMid = 0
        selectedName = ""
        selectedFace = ""
        selectedSign = ""
    }

    Component.onCompleted: ensureLoaded()
    onVisibleChanged: if (visible) ensureLoaded()
    Connections {
        target: Account
        function onProfileChanged() {
            // 登录 / 退出后重新判定：退出时清掉列表，登录时拉一次。
            // profileChanged 在关注/粉丝数刷新时也会再发一次，用 initialized 挡住重复请求。
            if (!Account.loggedIn) {
                initialized = false
                resetUserView()
                Bili.resetFollowing()
                Bili.userVideos.clear()
            } else if (visible && !initialized) {
                initialized = true
                Bili.loadFollowing()
            }
        }
    }

    // ==================================================== 关注列表（第一层） ====
    // 关注列表用 ListView 虚拟化：关注数很多时也只创建可见区域的 UP 主卡片。
    ListView {
        id: userList
        anchors.fill: parent
        visible: !page.showUserVideos
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        spacing: Theme.px(10)
        leftMargin: page.sideMargin
        rightMargin: page.sideMargin
        bottomMargin: Theme.px(28)
        model: Bili.following

        header: Column {
            width: userList.width - userList.leftMargin - userList.rightMargin
            spacing: Theme.px(10)

            Item { width: 1; height: Theme.px(6) }

            // 标题 + 刷新
            Item {
                width: parent.width
                height: Theme.px(28)

                Text {
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("我的关注")
                    color: Theme.text
                    font.pixelSize: Theme.px(16)
                    font.bold: true
                }

                Item {
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    width: refreshRow.width
                    height: refreshRow.height
                    visible: Account.loggedIn

                    Row {
                        id: refreshRow
                        spacing: Theme.px(3)
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("刷新")
                            color: Theme.sub
                            font.pixelSize: Theme.px(11)
                        }
                        Glyph {
                            anchors.verticalCenter: parent.verticalCenter
                            source: "assets/ic_arrow.svg"
                            size: Theme.px(11)
                            color: Theme.sub
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        onClicked: page.refresh()
                    }
                }
            }

            Text {
                width: parent.width
                visible: Account.loggedIn
                text: Bili.followingTotal > 0
                      ? qsTr("已关注 %1 位 UP 主 · 点击查看 TA 的最新投稿").arg(Bili.followingTotal)
                      : qsTr("点击 UP 主查看 TA 的最新投稿")
                color: Theme.sub
                font.pixelSize: Theme.px(11)
                wrapMode: Text.Wrap
            }

            // 排序切换：0 推荐排序（最近更新） / 1 最常访问 / 2 最近关注
            Row {
                width: parent.width
                spacing: Theme.px(8)
                visible: Account.loggedIn

                Repeater {
                    model: [qsTr("推荐排序"), qsTr("最常访问"), qsTr("最近关注")]

                    Rectangle {
                        required property int index
                        required property string modelData
                        width: chipText.width + Theme.px(18)
                        height: Theme.px(26)
                        radius: height / 2
                        color: Bili.followingSortMode === index ? Theme.pink : Theme.card
                        border.width: 1
                        border.color: Bili.followingSortMode === index ? Theme.pink : Theme.line

                        Text {
                            id: chipText
                            anchors.centerIn: parent
                            text: parent.modelData
                            color: Bili.followingSortMode === parent.index ? "white" : Theme.sub
                            font.pixelSize: Theme.px(11)
                        }

                        MouseArea {
                            anchors.fill: parent
                            onClicked: Bili.setFollowingSortMode(parent.index)
                        }
                    }
                }
            }

            // 列表已经加载出来但刷新失败时，保留旧内容，只在上面提示一行
            Text {
                width: parent.width
                visible: Account.loggedIn && Bili.following.count > 0
                         && !Bili.followingLoading && Bili.followingError.length > 0
                text: Bili.followingError
                color: Theme.danger
                font.pixelSize: Theme.px(11)
                wrapMode: Text.Wrap
            }

        }

        delegate: Rectangle {
            width: userList.width - userList.leftMargin - userList.rightMargin
            height: Theme.px(68)
                    radius: Theme.radius
                    color: userMouse.containsMouse ? Theme.hover : Theme.card
                    border.width: 1
                    border.color: Theme.line

                    RoundedImage {
                        id: avatar
                        x: Theme.px(11)
                        anchors.verticalCenter: parent.verticalCenter
                        width: Theme.px(46)
                        height: width
                        radius: width / 2
                        placeholder: Theme.pinkSoft
                        source: model.face ? Bili.img(model.face) : ""
                    }

                    Column {
                        anchors.left: avatar.right
                        anchors.leftMargin: Theme.px(12)
                        anchors.right: arrow.left
                        anchors.rightMargin: Theme.px(10)
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.px(4)

                        Text {
                            width: parent.width
                            text: model.name
                            color: Theme.text
                            font.pixelSize: Theme.px(14)
                            elide: Text.ElideRight
                        }

                        Text {
                            width: parent.width
                            text: model.sign && model.sign.length > 0
                                  ? model.sign
                                  : (model.recentlyUpdated ? qsTr("最近有投稿更新") : qsTr("暂无签名"))
                            color: Theme.sub
                            font.pixelSize: Theme.px(11)
                            elide: Text.ElideRight
                        }
                    }

                    Glyph {
                        id: arrow
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.px(12)
                        anchors.verticalCenter: parent.verticalCenter
                        source: "assets/ic_arrow.svg"
                        size: Theme.px(13)
                        color: Theme.faint
                    }

                    MouseArea {
                        id: userMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: page.openUser({
                            mid: model.mid,
                            name: model.name,
                            face: model.face,
                            sign: model.sign
                        })
                    }
                }

        footer: Column {
            width: userList.width - userList.leftMargin - userList.rightMargin
            spacing: Theme.px(10)

            // 加载更多（关注人数通常不止一页）
            Rectangle {
                width: parent.width
                height: Theme.px(34)
                radius: Theme.radiusSmall
                color: Theme.pinkSoft
                visible: Bili.followingHasMore && !Bili.followingLoading
                         && Bili.following.count > 0

                Text {
                    anchors.centerIn: parent
                    text: qsTr("加载更多")
                    color: Theme.pinkDark
                    font.pixelSize: Theme.px(12)
                }

                MouseArea {
                    anchors.fill: parent
                    onClicked: Bili.loadMoreFollowing()
                }
            }

            Item {
                width: parent.width
                height: Theme.px(30)
                visible: Bili.followingLoading && Bili.following.count > 0
                Text {
                    anchors.centerIn: parent
                    text: qsTr("正在加载…")
                    color: Theme.sub
                    font.pixelSize: Theme.px(11)
                }
            }

            // 首次加载
            Item {
                width: parent.width
                height: Theme.px(170)
                visible: Account.loggedIn && Bili.followingLoading
                         && Bili.following.count === 0

                CompLoading {
                    anchors.centerIn: parent
                    running: Bili.followingLoading
                    text: qsTr("正在加载关注列表")
                }
            }

            // 空 / 失败
            Item {
                width: parent.width
                height: Theme.px(150)
                visible: Account.loggedIn && !Bili.followingLoading
                         && Bili.following.count === 0
                         && (Bili.followingError.length > 0
                             || Bili.followingTotal === 0)

                Column {
                    anchors.centerIn: parent
                    spacing: Theme.px(8)

                    Glyph {
                        anchors.horizontalCenter: parent.horizontalCenter
                        source: "assets/ic_star.svg"
                        size: Theme.px(30)
                        color: Theme.faint
                    }

                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        width: Math.min(page.width - Theme.px(40), Theme.px(360))
                        text: Bili.followingError.length > 0
                              ? Bili.followingError
                              : qsTr("还没有关注任何 UP 主")
                        color: Theme.sub
                        font.pixelSize: Theme.px(12)
                        wrapMode: Text.Wrap
                        horizontalAlignment: Text.AlignHCenter
                    }

                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        visible: Bili.followingError.length > 0
                        text: qsTr("点击重试")
                        color: Theme.pinkDark
                        font.pixelSize: Theme.px(11)

                        MouseArea {
                            anchors.fill: parent
                            anchors.margins: -4
                            onClicked: Bili.loadFollowing()
                        }
                    }
                }
            }

            // 未登录引导
            Item {
                width: parent.width
                height: Theme.px(200)
                visible: !Account.loggedIn

                Column {
                    anchors.centerIn: parent
                    spacing: Theme.px(14)

                    Glyph {
                        anchors.horizontalCenter: parent.horizontalCenter
                        source: "assets/ic_star.svg"
                        size: Theme.px(40)
                        color: Theme.faint
                    }
                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: qsTr("登录后查看你关注的 UP 主")
                        color: Theme.sub
                        font.pixelSize: Theme.px(13)
                    }
                    Rectangle {
                        anchors.horizontalCenter: parent.horizontalCenter
                        width: Theme.px(96)
                        height: Theme.px(32)
                        radius: height / 2
                        color: Theme.pink
                        Text {
                            anchors.centerIn: parent
                            text: qsTr("去登录")
                            color: "white"
                            font.pixelSize: Theme.px(12)
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: page.loginRequested()
                        }
                    }
                }
            }
        }
    }

    // ==================================================== 某位 UP 主的投稿 ====
    Flickable {
        id: userVideoList
        anchors.fill: parent
        visible: page.showUserVideos
        contentWidth: width
        contentHeight: userVideoColumn.height + Theme.px(28)
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        Column {
            id: userVideoColumn
            x: page.sideMargin
            width: parent.width - x * 2
            spacing: Theme.px(12)

            Item { width: 1; height: Theme.px(6) }

            // 返回 + UP 主信息 + 刷新
            Item {
                width: parent.width
                height: Theme.px(48)

                Item {
                    id: backButton
                    width: Theme.px(40)
                    height: Theme.px(40)
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter

                    Glyph {
                        anchors.centerIn: parent
                        source: "assets/ic_back.svg"
                        size: Theme.px(20)
                        color: Theme.text
                    }

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: page.backToFollowing()
                    }
                }

                RoundedImage {
                    id: userAvatar
                    anchors.left: backButton.right
                    anchors.verticalCenter: parent.verticalCenter
                    width: Theme.px(36)
                    height: width
                    radius: width / 2
                    placeholder: Theme.pinkSoft
                    source: page.selectedFace ? Bili.img(page.selectedFace) : ""
                }

                Column {
                    anchors.left: userAvatar.right
                    anchors.leftMargin: Theme.px(10)
                    anchors.right: userRefresh.left
                    anchors.rightMargin: Theme.px(10)
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.px(3)

                    Text {
                        width: parent.width
                        text: page.selectedName
                        color: Theme.text
                        font.pixelSize: Theme.px(15)
                        font.bold: true
                        elide: Text.ElideRight
                    }

                    Text {
                        width: parent.width
                        text: page.selectedSign.length > 0
                              ? page.selectedSign : qsTr("最新投稿")
                        color: Theme.sub
                        font.pixelSize: Theme.px(10)
                        elide: Text.ElideRight
                    }
                }

                Item {
                    id: userRefresh
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    width: Theme.px(52)
                    height: Theme.px(24)

                    Rectangle {
                        anchors.fill: parent
                        radius: height / 2
                        color: Theme.pinkSoft

                        Text {
                            anchors.centerIn: parent
                            text: qsTr("刷新")
                            color: Theme.pinkDark
                            font.pixelSize: Theme.px(11)
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: page.refresh()
                    }
                }
            }

            CompVideoGrid {
                width: parent.width
                visible: Bili.userVideos.count > 0
                model: Bili.userVideos
                minCellWidth: page.cellMinWidth
                onItemActivated: (video) => page.videoRequested(video.bvid)
            }

            // 加载更多
            Rectangle {
                width: parent.width
                height: Theme.px(34)
                radius: Theme.radiusSmall
                color: Theme.pinkSoft
                visible: Bili.userVideosHasMore && !Bili.userVideosLoading
                         && Bili.userVideos.count > 0

                Text {
                    anchors.centerIn: parent
                    text: qsTr("加载更多")
                    color: Theme.pinkDark
                    font.pixelSize: Theme.px(12)
                }

                MouseArea {
                    anchors.fill: parent
                    onClicked: Bili.loadMoreUserVideos()
                }
            }

            Item {
                width: parent.width
                height: Theme.px(30)
                visible: Bili.userVideosLoading && Bili.userVideos.count > 0
                Text {
                    anchors.centerIn: parent
                    text: qsTr("正在加载…")
                    color: Theme.sub
                    font.pixelSize: Theme.px(11)
                }
            }

            // 首次加载
            Item {
                width: parent.width
                height: Theme.px(150)
                visible: Bili.userVideosLoading && Bili.userVideos.count === 0

                CompLoading {
                    anchors.centerIn: parent
                    running: Bili.userVideosLoading
                    text: qsTr("正在加载投稿")
                }
            }

            // 失败 / 空
            Item {
                width: parent.width
                height: Theme.px(140)
                visible: !Bili.userVideosLoading && Bili.userVideos.count === 0

                Column {
                    anchors.centerIn: parent
                    spacing: Theme.px(8)

                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        width: Math.min(page.width - Theme.px(40), Theme.px(360))
                        text: Bili.userVideosError.length > 0
                              ? Bili.userVideosError
                              : qsTr("TA 还没有投稿")
                        color: Theme.sub
                        font.pixelSize: Theme.px(12)
                        wrapMode: Text.Wrap
                        horizontalAlignment: Text.AlignHCenter
                    }

                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        visible: Bili.userVideosError.length > 0
                        text: qsTr("点击重试")
                        color: Theme.pinkDark
                        font.pixelSize: Theme.px(11)

                        MouseArea {
                            anchors.fill: parent
                            anchors.margins: -4
                            onClicked: Bili.loadUserVideos(page.selectedMid, page.selectedName)
                        }
                    }
                }
            }
        }
    }
}
