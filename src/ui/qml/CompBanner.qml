import QtQuick
import QtQuick.Controls
import QtQuick.Window
import BiliQml

// 首页轮播：取排行榜前 6 条，B 站风格的大图 + 渐变压字
Item {
    id: banner
    property var items: []
    property int currentIndex: 0
    readonly property bool windowActive: Window.window ? Window.window.active : true
    signal activated(var video)

    clip: true

    SwipeView {
        id: view
        anchors.fill: parent
        currentIndex: banner.currentIndex
        interactive: banner.items.length > 1

        Repeater {
            model: banner.items

            delegate: Item {
                width: view.width
                height: view.height

                RoundedImage {
                    anchors.fill: parent
                    radius: Theme.radius
                    source: modelData.cover ? Bili.cover(modelData.cover, 960) : ""
                    fillMode: Image.PreserveAspectCrop
                    placeholder: Theme.placeholder
                }

                Rectangle {
                    anchors.fill: parent
                    radius: Theme.radius
                    gradient: Gradient {
                        GradientStop { position: 0.0; color: "#00000000" }
                        GradientStop { position: 0.55; color: "#33000000" }
                        GradientStop { position: 1.0; color: "#CC000000" }
                    }
                }

                Column {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    anchors.margins: Theme.px(16)
                    spacing: Theme.px(4)

                    Text {
                        width: parent.width
                        text: modelData.title || ""
                        color: "white"
                        font.pixelSize: Theme.px(17)
                        font.bold: true
                        elide: Text.ElideRight
                        maximumLineCount: 1
                    }

                    Text {
                        width: parent.width
                        text: (modelData.up || "") + "   ·   " + (modelData.play || "0") + " 播放"
                        color: "#D9FFFFFF"
                        font.pixelSize: Theme.px(11)
                        elide: Text.ElideRight
                    }
                }

                MouseArea {
                    anchors.fill: parent
                    onClicked: banner.activated(modelData)
                }
            }
        }
    }

    // 指示器
    Row {
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: Theme.px(14)
        spacing: Theme.px(4)
        visible: banner.items.length > 1

        Repeater {
            model: banner.items.length
            delegate: Rectangle {
                width: banner.currentIndex === index ? Theme.px(14) : Theme.px(5)
                height: Theme.px(5)
                radius: height / 2
                color: banner.currentIndex === index ? "white" : "#80FFFFFF"
                Behavior on width { NumberAnimation { duration: 160 } }
            }
        }
    }

    Timer {
        interval: 5000
        running: banner.items.length > 1 && banner.visible && banner.windowActive
        repeat: true
        onTriggered: banner.currentIndex = (banner.currentIndex + 1) % banner.items.length
    }

    onCurrentIndexChanged: view.currentIndex = currentIndex
}
