import QtQuick
import QtQuick.Window
import BiliQml

// 桌面自绘标题栏：拖动 / 双击最大化 / 窗口按钮。
// 只在 Platform.framelessSupported（桌面）时被 Main.qml 创建，移动端不出现。
Rectangle {
    id: root

    implicitHeight: Theme.px(Theme.titleBarHeight)
    color: Theme.card

    readonly property var win: Window.window
    readonly property bool isMac: Platform.titleBarStyle === "mac"
    readonly property bool maximized: win && win.visibility === Window.Maximized
    property string subtitle: ""

    signal closeRequested()

    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 1
        color: Theme.line
    }

    // 拖动区铺满整条标题栏；窗口按钮声明在后面自然盖住它。
    // startSystemMove() 在 Wayland / 少数 X11 环境下会返回 false，
    // 这时退化成手算窗口坐标，否则无边框窗口在这些平台上完全拖不动。
    MouseArea {
        id: dragArea
        anchors.fill: parent
        acceptedButtons: Qt.LeftButton
        property bool manualMove: false
        property point pressGlobal
        property point windowPos

        onPressed: function (mouse) {
            if (!root.win)
                return
            manualMove = !Platform.startSystemMove(root.win)
            // 用屏幕全局坐标：mouse.x 是相对窗口内的局部坐标，窗口移动后局部坐标
            // 同步减小，用 windowPos + (mouse.x - pressPos) 会让窗口原地打转/回弹。
            pressGlobal = dragArea.mapToGlobal(Qt.point(mouse.x, mouse.y))
            windowPos = Qt.point(root.win.x, root.win.y)
        }
        onPositionChanged: function (mouse) {
            if (!pressed || !manualMove || !root.win)
                return
            const g = dragArea.mapToGlobal(Qt.point(mouse.x, mouse.y))
            root.win.x = windowPos.x + (g.x - pressGlobal.x)
            root.win.y = windowPos.y + (g.y - pressGlobal.y)
        }
        onDoubleClicked: {
            if (root.win)
                Platform.toggleMaximize(root.win)
        }
    }

    // macOS 交通灯
    Row {
        visible: root.isMac
        anchors.left: parent.left
        anchors.leftMargin: Theme.px(12)
        anchors.verticalCenter: parent.verticalCenter
        spacing: Theme.px(8)

        Repeater {
            model: [
                { c: "#FF5F57", g: "✕", act: "close" },
                { c: "#FEBC2E", g: "−", act: "min" },
                { c: "#28C840", g: "＋", act: "max" }
            ]

            delegate: Rectangle {
                width: Theme.px(12)
                height: Theme.px(12)
                radius: width / 2
                color: modelData.c
                anchors.verticalCenter: parent.verticalCenter

                Text {
                    anchors.centerIn: parent
                    text: dotHover.containsMouse ? modelData.g : ""
                    color: "#5A1A16"
                    font.pixelSize: Theme.px(8)
                    font.bold: true
                }

                MouseArea {
                    id: dotHover
                    anchors.fill: parent
                    hoverEnabled: true
                    onClicked: {
                        if (modelData.act === "close")
                            Platform.closeWindow(root.win)
                        else if (modelData.act === "min")
                            Platform.minimize(root.win)
                        else
                            Platform.toggleMaximize(root.win)
                    }
                }
            }
        }
    }

    // 品牌区（macOS 要给左边的交通灯让位）
    Row {
        anchors.left: parent.left
        anchors.leftMargin: Theme.px(root.isMac ? 78 : 14)
        anchors.verticalCenter: parent.verticalCenter
        spacing: Theme.px(7)

        Image {
            source: "assets/logo.svg"
            sourceSize: Qt.size(32, 32)
            width: Theme.px(16)
            height: Theme.px(16)
            anchors.verticalCenter: parent.verticalCenter
        }

        Text {
            text: qsTr("福瑞哔哩")
            color: Theme.text
            font.pixelSize: Theme.px(12)
            font.bold: true
            anchors.verticalCenter: parent.verticalCenter
        }

        Text {
            visible: root.subtitle.length > 0
            text: root.subtitle
            color: Theme.faint
            font.pixelSize: Theme.px(11)
            anchors.verticalCenter: parent.verticalCenter
        }
    }

    // Windows / Linux 方形窗口按钮
    Row {
        visible: !root.isMac
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        height: parent.height

        Repeater {
            model: [
                { icon: "assets/ic_min.svg", act: "min", danger: false },
                { icon: "assets/ic_max.svg", act: "max", danger: false },
                { icon: "assets/ic_close.svg", act: "close", danger: true }
            ]

            delegate: Rectangle {
                width: Theme.px(44)
                height: root.height
                color: btnHover.containsMouse
                       ? (modelData.danger ? "#E81123" : Theme.hover)
                       : "transparent"

                Glyph {
                    anchors.centerIn: parent
                    source: modelData.icon
                    size: Theme.px(14)
                    color: btnHover.containsMouse && modelData.danger ? "#FFFFFF" : Theme.sub
                }

                MouseArea {
                    id: btnHover
                    anchors.fill: parent
                    hoverEnabled: true
                    onClicked: {
                        if (modelData.act === "close")
                            Platform.closeWindow(root.win)
                        else if (modelData.act === "min")
                            Platform.minimize(root.win)
                        else
                            Platform.toggleMaximize(root.win)
                    }
                }
            }
        }
    }
}
