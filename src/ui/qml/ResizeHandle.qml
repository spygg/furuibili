import QtQuick
import QtQuick.Window
import BiliQml

// 无边框窗口的边缘缩放热区。
// 放在窗口最上层、四边与四角各一条透明条带，按下即把缩放交给窗口系统
// （startSystemResize），比自己手算 geometry 准，也不会和系统动画抢。
Item {
    id: root
    anchors.fill: parent
    z: 9999

    readonly property var win: Window.window
    readonly property int thickness: Theme.px(5)
    readonly property int corner: Theme.px(14)

    // 透明但能吃鼠标
    component Grip: MouseArea {
        property int edges: 0
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton
        cursorShape: {
            switch (edges) {
            case Qt.LeftEdge: return Qt.SizeHorCursor
            case Qt.RightEdge: return Qt.SizeHorCursor
            case Qt.TopEdge: return Qt.SizeVerCursor
            case Qt.BottomEdge: return Qt.SizeVerCursor
            case Qt.LeftEdge | Qt.TopEdge: return Qt.SizeFDiagCursor
            case Qt.RightEdge | Qt.BottomEdge: return Qt.SizeFDiagCursor
            case Qt.RightEdge | Qt.TopEdge: return Qt.SizeBDiagCursor
            case Qt.LeftEdge | Qt.BottomEdge: return Qt.SizeBDiagCursor
            default: return Qt.ArrowCursor
            }
        }
        onPressed: function (mouse) {
            if (root.win && mouse.button === Qt.LeftButton)
                Platform.startSystemResize(root.win, edges)
        }
    }

    // 四边
    Grip { edges: Qt.LeftEdge;   anchors.left: parent.left;  anchors.top: parent.top;    anchors.bottom: parent.bottom; width: root.thickness }
    Grip { edges: Qt.RightEdge;  anchors.right: parent.right; anchors.top: parent.top;    anchors.bottom: parent.bottom; width: root.thickness }
    Grip { edges: Qt.TopEdge;    anchors.top: parent.top;    anchors.left: parent.left;  anchors.right: parent.right;  height: root.thickness }
    Grip { edges: Qt.BottomEdge; anchors.bottom: parent.bottom; anchors.left: parent.left; anchors.right: parent.right; height: root.thickness }

    // 四角（覆盖在边条之上，优先命中）
    Grip { edges: Qt.LeftEdge | Qt.TopEdge;     anchors.left: parent.left;   anchors.top: parent.top;    width: root.corner; height: root.corner; z: 1 }
    Grip { edges: Qt.RightEdge | Qt.TopEdge;    anchors.right: parent.right; anchors.top: parent.top;    width: root.corner; height: root.corner; z: 1 }
    Grip { edges: Qt.LeftEdge | Qt.BottomEdge;  anchors.left: parent.left;   anchors.bottom: parent.bottom; width: root.corner; height: root.corner; z: 1 }
    Grip { edges: Qt.RightEdge | Qt.BottomEdge; anchors.right: parent.right; anchors.bottom: parent.bottom; width: root.corner; height: root.corner; z: 1 }
}
