import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import BiliQml

Item {
    id: bar
    property bool wide: false
    property bool showSearch: true
    property real extraTop: 0
    property string title: ""
    signal searchRequested(string keyword)
    signal searchOpened()
    signal settingsRequested()
    signal loginRequested()

    // 横屏/宽屏时稍微收紧，避免顶部栏占用过多纵向空间
    implicitHeight: Theme.px(bar.wide ? 48 : 56) + extraTop
    height: implicitHeight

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

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: bar.wide ? 28 : Theme.margin
        anchors.rightMargin: bar.wide ? 28 : Theme.margin
        anchors.topMargin: bar.extraTop
        spacing: Theme.px(12)

        // 品牌区
        Row {
            spacing: Theme.px(8)
            visible: !bar.wide
            Image {
                source: "assets/logo.svg"
                sourceSize: Qt.size(56, 56)
                width: Theme.px(28)
                height: Theme.px(28)
                anchors.verticalCenter: parent.verticalCenter
            }
            Text {
                text: qsTr("福瑞哔哩")
                font.pixelSize: Theme.px(19)
                font.bold: true
                color: Theme.text
                anchors.verticalCenter: parent.verticalCenter
            }
        }

        Text {
            visible: bar.wide
            text: bar.title
            color: Theme.text
            font.pixelSize: Theme.px(18)
            font.bold: true
            Layout.preferredWidth: Theme.px(76)
        }

        Item { Layout.fillWidth: true; visible: bar.wide || !bar.showSearch }

        // 搜索框（搜索页自己带输入框，这里让位，避免同屏两个搜索栏）
        Rectangle {
            visible: bar.showSearch
            Layout.fillWidth: !bar.wide
            Layout.preferredWidth: bar.wide ? 520 : -1
            Layout.minimumWidth: Theme.px(140)
            height: Theme.px(bar.wide ? 34 : 38)
            radius: height / 2
            color: Theme.bg
            border.width: field.activeFocus ? 1 : 0
            border.color: Theme.pink

            Row {
                anchors.fill: parent
                anchors.leftMargin: Theme.px(14)
                anchors.rightMargin: Theme.px(10)
                spacing: Theme.px(6)

                Glyph {
                    source: "assets/ic_search.svg"
                    size: Theme.px(16)
                    color: Theme.sub
                    anchors.verticalCenter: parent.verticalCenter
                }

                TextField {
                    id: field
                    width: parent.width - Theme.px(26)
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
                    // 顶部搜索框一聚焦就进搜索页（搜索页自带输入框，避免同屏两个框）
                    onActiveFocusChanged: {
                        if (activeFocus)
                            bar.searchOpened()
                    }
                    onAccepted: {
                        if (text.trim().length > 0)
                            bar.searchRequested(text.trim())
                    }
                }
            }
        }

        Item { Layout.fillWidth: bar.wide }

        // 头像：已登录显示头像，未登录显示「未」；点击进登录页/账号页
        Item {
            width: Theme.px(34)
            height: Theme.px(34)
            Layout.alignment: Qt.AlignVCenter

            Rectangle {
                anchors.fill: parent
                radius: width / 2
                color: Theme.pinkSoft
                border.width: Account.loggedIn ? 0 : 1
                border.color: Theme.pink
                visible: !Account.loggedIn

                Text {
                    anchors.centerIn: parent
                    text: "未"
                    font.pixelSize: Theme.px(13)
                    color: Theme.pink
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

            MouseArea {
                anchors.fill: parent
                onClicked: bar.loginRequested()
            }
        }
    }
}
