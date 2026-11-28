import QtQuick
import BiliQml

Item {
    id: card
    property var video: ({})
    property bool horizontal: false   // 车机列表模式：左图右文
    signal clicked()

    readonly property bool highlighted: GridView.isCurrentItem && (GridView.view && GridView.view.activeFocus)

    height: horizontal ? Theme.px(88) : Math.round(width * 9 / 16) + Theme.px(56)

    // 封面
    RoundedImage {
        id: coverBox
        visible: !card.horizontal
        width: parent.width
        height: Math.round(width * 9 / 16)
        radius: Theme.radiusSmall
        source: card.video.cover ? Bili.cover(card.video.cover, 480) : ""

        // 时长
        Rectangle {
            visible: (card.video.duration || "") !== ""
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.margins: 6
            height: Theme.px(17)
            width: durText.width + Theme.px(10)
            radius: 4
            color: "#99000000"

            Text {
                id: durText
                anchors.centerIn: parent
                text: card.video.duration || ""
                color: "white"
                font.pixelSize: Theme.px(10)
            }
        }
    }

    // 标题
    Text {
        id: title
        visible: !card.horizontal
        anchors.top: coverBox.bottom
        anchors.topMargin: Theme.px(7)
        width: parent.width
        text: card.video.title || ""
        color: Theme.text
        font.pixelSize: Theme.px(13)
        lineHeight: 1.32
        wrapMode: Text.Wrap
        maximumLineCount: 2
        elide: Text.ElideRight
        clip: true
        height: Theme.px(35)
    }

    // 副信息
    Row {
        visible: !card.horizontal
        anchors.top: title.bottom
        anchors.topMargin: Theme.px(3)
        width: parent.width
        spacing: Theme.px(6)

        Text {
            text: card.video.up || ""
            color: Theme.sub
            font.pixelSize: Theme.px(10)
            elide: Text.ElideRight
            width: Math.min(implicitWidth, parent.width - playText.width - Theme.px(16))
        }

        Text {
            id: playText
            text: "▶ " + (card.video.play || "0")
            color: Theme.faint
            font.pixelSize: Theme.px(10)
        }
    }

    // 横版封面
    RoundedImage {
        id: hCover
        visible: card.horizontal
        width: Theme.px(134)
        height: Theme.px(76)
        radius: Theme.radiusSmall
        anchors.verticalCenter: parent.verticalCenter
        source: card.video.cover ? Bili.cover(card.video.cover, 320) : ""

        Rectangle {
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.margins: 4
            height: Theme.px(15)
            width: hdur.width + 8
            radius: 3
            color: "#99000000"
            Text {
                id: hdur
                anchors.centerIn: parent
                text: card.video.duration || ""
                color: "white"
                font.pixelSize: Theme.px(9)
            }
        }
    }

    Column {
        visible: card.horizontal
        anchors.left: hCover.right
        anchors.leftMargin: Theme.px(10)
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        spacing: Theme.px(4)

        Text {
            width: parent.width
            text: card.video.title || ""
            color: Theme.text
            font.pixelSize: Theme.px(13)
            wrapMode: Text.Wrap
            maximumLineCount: 2
            elide: Text.ElideRight
            lineHeight: 1.25
        }
        Text {
            text: (card.video.up || "") + "   " + (card.video.play || "0") + " 播放"
            color: Theme.sub
            font.pixelSize: Theme.px(10)
            elide: Text.ElideRight
            width: parent.width
        }
    }

    // 键盘 / 车机焦点框
    Rectangle {
        visible: card.highlighted
        anchors.fill: parent
        anchors.margins: -5
        radius: Theme.radius
        color: "transparent"
        border.width: 2
        border.color: Theme.pink
    }

    MouseArea {
        anchors.fill: parent
        onClicked: card.clicked()
    }

    scale: highlighted ? 1.03 : 1.0
    Behavior on scale { NumberAnimation { duration: 120 } }
}
