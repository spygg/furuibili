import QtQuick
import BiliQml

// 我的关注：展示已关注 UP 主的最新视频动态（B 站动态 feed 的 video 类型）。
// 未登录时给出登录引导；登录后由 Bili.loadFollowing() 拉取，复用共享 Cookie 罐。
Item {
    id: page
    property bool wide: false
    signal videoRequested(string bvid)
    signal loginRequested()

    property bool initialized: false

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

    Component.onCompleted: ensureLoaded()
    onVisibleChanged: if (visible) ensureLoaded()
    Connections {
        target: Account
        function onProfileChanged() {
            // 登录 / 退出后重新判定：退出时清掉列表，登录时拉一次
            if (!Account.loggedIn) {
                initialized = false
                Bili.following.clear()
            } else if (visible) {
                initialized = true
                Bili.loadFollowing()
            }
        }
    }

    Flickable {
        anchors.fill: parent
        contentWidth: width
        contentHeight: column.height + Theme.px(28)
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        Column {
            id: column
            x: page.wide ? 28 : Theme.margin
            width: parent.width - x * 2
            spacing: Theme.px(12)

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
                        onClicked: Bili.loadFollowing()
                    }
                }
            }

            Text {
                width: parent.width
                visible: Account.loggedIn
                text: qsTr("已关注 UP 主的最新投稿")
                color: Theme.sub
                font.pixelSize: Theme.px(11)
            }

            CompVideoGrid {
                width: parent.width
                visible: Account.loggedIn && Bili.following.count > 0
                model: Bili.following
                minCellWidth: page.cellMinWidth
                onItemActivated: (video) => page.videoRequested(video.bvid)
            }

            CompLoading {
                width: parent.width
                running: Bili.followingLoading
                visible: Bili.followingLoading
                text: qsTr("正在加载关注动态")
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
                        text: qsTr("登录后查看关注 UP 主的最新投稿")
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

            // 已登录但为空 / 加载失败
            Item {
                width: parent.width
                height: Theme.px(120)
                visible: Account.loggedIn && !Bili.followingLoading
                         && (Bili.following.count === 0 || Bili.followingError.length > 0)

                Column {
                    anchors.centerIn: parent
                    spacing: Theme.px(8)
                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        width: Math.min(page.width - Theme.px(40), Theme.px(360))
                        text: Bili.followingError.length > 0
                              ? Bili.followingError
                              : qsTr("关注动态还是空的，去关注几个 UP 主吧")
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
        }
    }
}
