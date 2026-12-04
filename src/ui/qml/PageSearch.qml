import QtQuick
import QtQuick.Controls
import BiliQml

Item {
    id: page
    property bool wide: false
    signal videoRequested(string bvid)
    signal backRequested()

    property string keyword: ""
    // 联想下拉是否悬浮在列表上：用来让鼠标移进下拉时不因失焦而隐藏
    property bool suggestHovered: false
    // 主动填充输入框（点联想/历史/热词）时不要再触发一轮联想
    property bool suppressSuggest: false

    // 卡片最小宽度分档：宽屏大卡 / 720 宽 3 列 / 手机 2 列
    readonly property int cellMinWidth: width >= Theme.px(1000) ? Theme.px(262)
                                             : (width >= 640 ? Theme.px(204) : Theme.px(158))

    readonly property var hotWords: [
        "原神", "演唱会", "考研数学", "罗翔", "汽车评测", "纪录片",
        "装机", "美食探店", "街舞", "电影解说", "数码测评", "钢琴"
    ]

    // 搜索页现在是覆盖层，必须自己铺不透明背景，否则会透出底下的 tab 页面。
    Rectangle {
        anchors.fill: parent
        color: Theme.bg
    }

    function startSearch(text) {
        var kw = (text || "").trim()
        if (kw.length === 0)
            return
        suggestTimer.stop()
        Bili.clearSuggestions()   // 收起联想并丢弃在途响应
        page.suppressSuggest = true
        field.text = kw
        page.suppressSuggest = false
        keyword = kw
        Settings.pushSearchHistory(kw)
        Bili.search(kw, 1)
    }

    // 输入停顿后请求 B 站 suggest 接口；空输入清空联想
    Timer {
        id: suggestTimer
        interval: 260
        repeat: false
        onTriggered: {
            var kw = field.text.trim()
            if (kw.length === 0)
                Bili.clearSuggestions()
            else
                Bili.suggest(kw)
        }
    }

    Column {
        anchors.fill: parent
        spacing: 0

        // 搜索输入
        Item {
            width: parent.width
            height: Theme.px(58)

            // 返回：搜索页是覆盖层，需要显式返回按钮（同设置页/登录页）
            Item {
                anchors.left: parent.left
                anchors.leftMargin: page.wide ? 28 : Theme.margin
                anchors.verticalCenter: parent.verticalCenter
                width: Theme.px(34)
                height: Theme.px(34)
                z: 2
                Glyph {
                    anchors.centerIn: parent
                    source: "assets/ic_back.svg"
                    size: Theme.px(19)
                    color: Theme.text
                }
                MouseArea {
                    anchors.fill: parent
                    onClicked: page.backRequested()
                }
            }

            Rectangle {
                id: suggestAnchor
                anchors.fill: parent
                anchors.leftMargin: (page.wide ? 28 : Theme.margin) + Theme.px(40)
                anchors.rightMargin: page.wide ? 28 : Theme.margin
                anchors.topMargin: Theme.px(9)
                anchors.bottomMargin: Theme.px(9)
                radius: height / 2
                color: Theme.card
                border.width: field.activeFocus ? 1 : 0
                border.color: Theme.pink

                Row {
                    anchors.fill: parent
                    anchors.leftMargin: Theme.px(14)
                    anchors.rightMargin: Theme.px(6)
                    spacing: Theme.px(6)

                    Glyph {
                        source: "assets/ic_search.svg"
                        size: Theme.px(16)
                        color: Theme.sub
                        anchors.verticalCenter: parent.verticalCenter
                    }

                    TextField {
                        id: field
                        width: parent.width - Theme.px(88)
                        height: parent.height
                        placeholderText: qsTr("搜索视频、UP主")
                        placeholderTextColor: Theme.sub
                        color: Theme.text
                        font.pixelSize: Theme.px(13)
                        background: null
                        padding: 0
                        leftPadding: 0
                        selectByMouse: true
                        verticalAlignment: TextInput.AlignVCenter
                        onAccepted: page.startSearch(text)
                        onTextChanged: {
                            if (!page.suppressSuggest)
                                suggestTimer.restart()
                        }
                        Component.onCompleted: forceActiveFocus()
                    }

                    Rectangle {
                        width: Theme.px(62)
                        height: Theme.px(30)
                        radius: height / 2
                        color: Theme.pink
                        anchors.verticalCenter: parent.verticalCenter

                        Text {
                            anchors.centerIn: parent
                            text: qsTr("搜索")
                            color: "white"
                            font.pixelSize: Theme.px(12)
                        }

                        MouseArea {
                            anchors.fill: parent
                            onClicked: page.startSearch(field.text)
                        }
                    }
                }

                // 搜索联想下拉（Bili.suggest → Bili.searchSuggestions）
                Popup {
                    id: suggestPopup
                    x: 0
                    y: suggestAnchor.height + Theme.px(8)
                    width: suggestAnchor.width
                    padding: 0
                    margins: 0
                    modal: false
                    focus: false
                    dim: false
                    closePolicy: Popup.NoAutoClose
                    visible: Bili.searchSuggestions.count > 0
                             && field.text.trim().length > 0
                             && (field.activeFocus || page.suggestHovered)

                    background: Rectangle {
                        radius: Theme.radius
                        color: Theme.card
                        border.width: 1
                        border.color: Theme.line
                    }

                    contentItem: ListView {
                        id: suggestList
                        width: suggestPopup.width - Theme.px(2)
                        implicitHeight: Math.min(Bili.searchSuggestions.count * Theme.px(38), Theme.px(38) * 10)
                        height: implicitHeight
                        clip: true
                        model: Bili.searchSuggestions
                        boundsBehavior: Flickable.StopAtBounds

                        delegate: Item {
                            width: suggestList.width
                            height: Theme.px(38)

                            Rectangle {
                                anchors.fill: parent
                                color: suggestMouse.containsMouse ? Theme.bg : "transparent"
                            }

                            Glyph {
                                source: "assets/ic_search.svg"
                                size: Theme.px(14)
                                color: Theme.sub
                                anchors.left: parent.left
                                anchors.leftMargin: Theme.px(14)
                                anchors.verticalCenter: parent.verticalCenter
                            }

                            Text {
                                anchors.left: parent.left
                                anchors.leftMargin: Theme.px(36)
                                anchors.right: parent.right
                                anchors.rightMargin: Theme.px(12)
                                anchors.verticalCenter: parent.verticalCenter
                                text: model.text
                                color: Theme.text
                                font.pixelSize: Theme.px(13)
                                elide: Text.ElideRight
                            }

                            MouseArea {
                                id: suggestMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                onClicked: page.startSearch(model.keyword)
                            }
                        }
                    }

                    HoverHandler {
                        onHoveredChanged: page.suggestHovered = hovered
                    }
                }
            }
        }

        // 结果
        Flickable {
            id: resultFlick
            width: parent.width
            height: parent.height - Theme.px(58)
            contentWidth: width
            contentHeight: resultColumn.height + Theme.px(30)
            clip: true
            boundsBehavior: Flickable.StopAtBounds

            Column {
                id: resultColumn
                x: page.wide ? 28 : Theme.margin
                width: parent.width - x * 2
                spacing: Theme.px(14)

                // 未搜索时的引导
                Column {
                    width: parent.width
                    spacing: Theme.px(14)
                    visible: Bili.searchResults.count === 0 && !Bili.searchLoading && page.keyword === ""

                    Item { width: 1; height: Theme.px(4) }

                    Item {
                        width: parent.width
                        height: Theme.px(20)
                        visible: Settings.searchHistory.length > 0

                        Text {
                            anchors.left: parent.left
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("搜索历史")
                            color: Theme.text
                            font.pixelSize: Theme.px(14)
                            font.bold: true
                        }

                        Text {
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("清空")
                            color: Theme.sub
                            font.pixelSize: Theme.px(12)

                            MouseArea {
                                anchors.fill: parent
                                anchors.margins: -Theme.px(10)
                                onClicked: Settings.clearSearchHistory()
                            }
                        }
                    }

                    Flow {
                        width: parent.width
                        spacing: Theme.px(8)
                        visible: Settings.searchHistory.length > 0

                        Repeater {
                            model: Settings.searchHistory
                            delegate: Rectangle {
                                width: hText.width + Theme.px(24)
                                height: Theme.px(30)
                                radius: height / 2
                                color: Theme.card

                                Text {
                                    id: hText
                                    anchors.centerIn: parent
                                    text: modelData
                                    color: Theme.text
                                    font.pixelSize: Theme.px(12)
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    onClicked: page.startSearch(modelData)
                                }
                            }
                        }
                    }

                    Text {
                        text: qsTr("大家都在搜")
                        color: Theme.text
                        font.pixelSize: Theme.px(14)
                        font.bold: true
                    }

                    Flow {
                        width: parent.width
                        spacing: Theme.px(8)

                        Repeater {
                            model: page.hotWords
                            delegate: Rectangle {
                                width: hotText.width + Theme.px(24)
                                height: Theme.px(30)
                                radius: height / 2
                                color: Theme.pinkSoft

                                Text {
                                    id: hotText
                                    anchors.centerIn: parent
                                    text: modelData
                                    color: Theme.pinkDark
                                    font.pixelSize: Theme.px(12)
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    onClicked: page.startSearch(modelData)
                                }
                            }
                        }
                    }
                }

                // 结果列表
                CompVideoGrid {
                    width: parent.width
                    model: Bili.searchResults
                    minCellWidth: page.cellMinWidth
                    onItemActivated: (video) => page.videoRequested(video.bvid)
                }

                CompLoading {
                    width: parent.width
                    running: Bili.searchLoading
                    visible: Bili.searchLoading
                    text: qsTr("正在搜索")
                }

                Item {
                    width: parent.width
                    height: Theme.px(48)
                    visible: Bili.searchResults.count > 0 && Bili.searchHasMore && !Bili.searchLoading

                    Rectangle {
                        anchors.centerIn: parent
                        width: Theme.px(120)
                        height: Theme.px(34)
                        radius: height / 2
                        color: Theme.card
                        border.width: 1
                        border.color: Theme.line

                        Text {
                            anchors.centerIn: parent
                            text: qsTr("加载更多")
                            color: Theme.text
                            font.pixelSize: Theme.px(12)
                        }

                        MouseArea {
                            anchors.fill: parent
                            onClicked: Bili.search(page.keyword, Bili.searchPage + 1)
                        }
                    }
                }

                Item {
                    width: parent.width
                    height: Theme.px(60)
                    visible: Bili.searchResults.count === 0 && !Bili.searchLoading && page.keyword !== ""

                    Text {
                        anchors.centerIn: parent
                        text: qsTr("没有找到与「%1」相关的视频").arg(page.keyword)
                        color: Theme.sub
                        font.pixelSize: Theme.px(12)
                    }
                }
            }
        }
    }
}
