import QtQuick
import BiliQml

// 消息中心：回复我的 / @我的 / 收到的赞。
// 三个分类都是需要登录的 web 接口（/x/msgfeed/*），未登录给登录引导。
Item {
    id: page
    property bool wide: false
    signal videoRequested(string bvid)
    signal loginRequested()

    property bool initialized: false

    readonly property int sideMargin: wide ? 28 : Theme.margin
    readonly property int headerHeight: Theme.px(50)

    readonly property var tabs: [
        { key: "reply", label: qsTr("回复我的") },
        { key: "at", label: qsTr("@我的") },
        { key: "like", label: qsTr("收到的赞") }
    ]

    function unreadOf(key) {
        if (key === "at")
            return Bili.unreadAt
        if (key === "like")
            return Bili.unreadLike
        return Bili.unreadReply
    }

    function actionOf(item) {
        if (item.kind === "like")
            return item.count > 1 ? qsTr("等 %1 人赞了").arg(item.count) : qsTr("赞了我的视频")
        if (item.kind === "at")
            return qsTr("提到了我")
        return qsTr("回复了我的评论")
    }

    function emptyText() {
        if (Bili.messageKind === "at")
            return qsTr("还没有人 @ 你")
        if (Bili.messageKind === "like")
            return qsTr("还没有收到新的赞")
        return qsTr("还没有人回复你")
    }

    function ensureLoaded() {
        if (!Account.loggedIn) {
            initialized = false
            return
        }
        Bili.refreshUnread()
        if (!initialized) {
            initialized = true
            Bili.loadMessages("reply")
        }
    }

    Component.onCompleted: ensureLoaded()
    onVisibleChanged: if (visible) ensureLoaded()

    Connections {
        target: Account
        function onProfileChanged() {
            if (!Account.loggedIn) {
                initialized = false
                Bili.messages.clear()
            } else if (visible) {
                ensureLoaded()
            }
        }
    }

    Column {
        anchors.fill: parent
        spacing: 0

        // ---------------- 分类 ----------------
        Item {
            width: parent.width
            height: page.headerHeight
            visible: Account.loggedIn

            Flickable {
                x: page.sideMargin
                anchors.verticalCenter: parent.verticalCenter
                width: parent.width - page.sideMargin * 2 - refreshItem.width - Theme.px(8)
                height: Theme.px(34)
                contentWidth: tabRow.width
                flickableDirection: Flickable.HorizontalFlick
                clip: true
                boundsBehavior: Flickable.StopAtBounds

                Row {
                    id: tabRow
                    spacing: Theme.px(8)

                    Repeater {
                        model: page.tabs

                        delegate: Rectangle {
                            readonly property bool active: Bili.messageKind === modelData.key

                            width: tabLabel.width + Theme.px(28)
                            height: Theme.px(32)
                            radius: height / 2
                            color: active ? Theme.pink : (tabMouse.pressed ? Theme.line : Theme.card)
                            border.width: active ? 0 : 1
                            border.color: Theme.line

                            Row {
                                anchors.centerIn: parent
                                spacing: Theme.px(5)

                                Text {
                                    id: tabLabel
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: modelData.label
                                    color: active ? "white" : Theme.text
                                    font.pixelSize: Theme.px(12)
                                    font.bold: active
                                }

                                // 未读小点：比数字更适合窄胶囊，也避免数字变化时抖动
                                Rectangle {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: Theme.px(6)
                                    height: width
                                    radius: width / 2
                                    color: active ? "white" : Theme.pink
                                    visible: page.unreadOf(modelData.key) > 0
                                }
                            }

                            MouseArea {
                                id: tabMouse
                                anchors.fill: parent
                                onClicked: Bili.loadMessages(modelData.key)
                            }
                        }
                    }
                }
            }

            Item {
                id: refreshItem
                anchors.right: parent.right
                anchors.rightMargin: page.sideMargin
                anchors.verticalCenter: parent.verticalCenter
                width: refreshRow.width
                height: Theme.px(28)

                Row {
                    id: refreshRow
                    anchors.centerIn: parent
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
                    onClicked: {
                        Bili.refreshUnread()
                        Bili.loadMessages(Bili.messageKind)
                    }
                }
            }
        }

        // ---------------- 列表 ----------------
        // 列表与空状态叠在同一块区域里：放进 Column 顺序排列的话，
        // 空状态会被挤到列表下方看不见。
        Item {
            id: listArea
            width: parent.width
            height: parent.height - page.headerHeight
            visible: Account.loggedIn

        ListView {
            id: list
            anchors.fill: parent
            clip: true
            spacing: Theme.px(8)
            leftMargin: page.sideMargin
            rightMargin: page.sideMargin
            topMargin: Theme.px(2)
            bottomMargin: Theme.px(20)
            boundsBehavior: Flickable.StopAtBounds
            model: Bili.messages

            onAtYEndChanged: {
                if (atYEnd && Bili.messageHasMore && !Bili.messageLoading
                        && Bili.messages.count > 0)
                    Bili.loadMoreMessages()
            }

            delegate: Item {
                readonly property string subText: {
                    if (model.title && model.title.length > 0)
                        return model.title
                    if (model.quote && model.quote.length > 0)
                        return qsTr("原评论：") + model.quote
                    return ""
                }

                width: list.width - list.leftMargin - list.rightMargin
                height: card.height + Theme.px(12)

                Rectangle {
                    id: card
                    width: parent.width
                    height: Math.max(rowContent.height, Theme.px(44)) + Theme.px(22)
                    radius: Theme.radius
                    color: rowMouse.containsMouse ? Theme.hover : Theme.card
                    border.width: 1
                    border.color: Theme.line

                    Row {
                        id: rowContent
                        x: Theme.px(12)
                        y: Theme.px(11)
                        width: parent.width - Theme.px(24)
                        spacing: Theme.px(10)

                        RoundedImage {
                            width: Theme.px(36)
                            height: Theme.px(36)
                            radius: width / 2
                            source: model.avatar ? Bili.img(model.avatar) : ""
                            placeholder: Theme.pinkSoft
                            anchors.top: parent.top
                        }

                        Column {
                            spacing: Theme.px(4)
                            width: parent.width - Theme.px(36) - Theme.px(10)
                                   - (thumb.visible ? thumb.width + Theme.px(10) : 0)

                            // 昵称 + 动作 + 时间
                            Item {
                                width: parent.width
                                height: Theme.px(18)

                                Text {
                                    id: nameText
                                    anchors.left: parent.left
                                    anchors.top: parent.top
                                    width: Math.min(implicitWidth, parent.width * 0.4)
                                    text: model.user.length > 0 ? model.user : qsTr("有人")
                                    color: Theme.pinkDark
                                    font.pixelSize: Theme.px(12)
                                    font.bold: true
                                    elide: Text.ElideRight
                                }

                                Text {
                                    id: timeText
                                    anchors.right: parent.right
                                    anchors.top: parent.top
                                    text: model.time
                                    color: Theme.faint
                                    font.pixelSize: Theme.px(10)
                                }

                                Text {
                                    anchors.left: nameText.right
                                    anchors.leftMargin: Theme.px(5)
                                    anchors.right: timeText.left
                                    anchors.rightMargin: Theme.px(5)
                                    anchors.top: parent.top
                                    text: page.actionOf({ kind: model.kind, count: model.count })
                                    color: Theme.sub
                                    font.pixelSize: Theme.px(11)
                                    elide: Text.ElideRight
                                }
                            }

                            Text {
                                width: parent.width
                                visible: model.text !== undefined && model.text.length > 0
                                text: model.text ? model.text : ""
                                color: Theme.text
                                font.pixelSize: Theme.px(12)
                                lineHeight: 1.25
                                wrapMode: Text.Wrap
                                maximumLineCount: 3
                                elide: Text.ElideRight
                            }

                            Text {
                                width: parent.width
                                visible: subText.length > 0
                                text: subText
                                color: Theme.faint
                                font.pixelSize: Theme.px(11)
                                wrapMode: Text.NoWrap
                                elide: Text.ElideRight
                            }
                        }

                        RoundedImage {
                            id: thumb
                            width: Theme.px(64)
                            height: Theme.px(40)
                            radius: Theme.radiusSmall
                            visible: model.cover !== undefined && model.cover.length > 0
                            source: visible ? Bili.cover(model.cover, 200) : ""
                            placeholder: Theme.line
                            anchors.top: parent.top
                        }
                    }

                    MouseArea {
                        id: rowMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        onClicked: {
                            if (model.bvid && model.bvid.length > 0)
                                page.videoRequested(model.bvid)
                        }
                    }
                }
            }

            // 底部状态：加载中 / 加载更多 / 到底
            footer: Item {
                width: list.width - list.leftMargin - list.rightMargin
                height: Theme.px(44)
                visible: Bili.messages.count > 0

                Text {
                    anchors.centerIn: parent
                    text: Bili.messageLoading ? qsTr("正在加载…")
                                              : (Bili.messageHasMore ? qsTr("继续下滑加载更多")
                                                                     : qsTr("没有更多了"))
                    color: Theme.sub
                    font.pixelSize: Theme.px(11)
                }
            }
        }

        // 空 / 加载失败
        Item {
            anchors.fill: parent
            visible: Bili.messages.count === 0

            Column {
                anchors.centerIn: parent
                spacing: Theme.px(10)

                CompLoading {
                    anchors.horizontalCenter: parent.horizontalCenter
                    running: Bili.messageLoading
                    visible: Bili.messageLoading
                    text: qsTr("正在加载消息")
                }

                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    visible: !Bili.messageLoading
                    width: Math.min(page.width - Theme.px(48), Theme.px(360))
                    text: Bili.messageError.length > 0 ? Bili.messageError : page.emptyText()
                    color: Theme.sub
                    font.pixelSize: Theme.px(12)
                    wrapMode: Text.Wrap
                    horizontalAlignment: Text.AlignHCenter
                }

                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    visible: !Bili.messageLoading
                    text: qsTr("点击重试")
                    color: Theme.pinkDark
                    font.pixelSize: Theme.px(11)
                    MouseArea {
                        anchors.fill: parent
                        anchors.margins: -4
                        onClicked: Bili.loadMessages(Bili.messageKind)
                    }
                }
            }
        }
        }

        // 未登录引导
        Item {
            width: parent.width
            height: parent.height
            visible: !Account.loggedIn

            Column {
                anchors.centerIn: parent
                spacing: Theme.px(14)

                Glyph {
                    anchors.horizontalCenter: parent.horizontalCenter
                    source: "assets/ic_message.svg"
                    size: Theme.px(40)
                    color: Theme.faint
                }
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: qsTr("登录后查看回复、@ 和点赞消息")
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
