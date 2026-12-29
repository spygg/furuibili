import QtQuick
import QtQuick.Effects
import BiliQml

// 圆角图片：B 站封面统一 8~12px 圆角，这里用 MultiEffect 遮罩一次完成
Item {
    id: root
    property string source: ""
    property int radius: 10
    property int fillMode: Image.PreserveAspectCrop
    property bool asynchronous: true
    property color placeholder: Theme.line
    property real imageOpacity: 1.0
    property bool rounded: radius > 0

    Rectangle {
        anchors.fill: parent
        radius: root.radius
        color: root.placeholder
    }

    Image {
        id: img
        anchors.fill: parent
        source: root.source
        fillMode: root.fillMode
        asynchronous: root.asynchronous
        cache: true
        visible: !root.rounded
        opacity: root.imageOpacity
        sourceSize.width: Math.max(1, width * 2)
        sourceSize.height: Math.max(1, height * 2)
        layer.enabled: root.rounded
        layer.smooth: true
    }

    MultiEffect {
        anchors.fill: parent
        source: img
        visible: root.rounded && img.status === Image.Ready
        maskEnabled: true
        maskSource: mask
        // 注意不在 MultiEffect 自身再开 layer.enabled：它本身是着色节点，再开 layer
        // 会强制每张封面多渲染到一张离屏 FBO 纹理再贴图，多一倍显存与渲染 pass。
    }

    Rectangle {
        id: mask
        anchors.fill: parent
        radius: root.radius
        color: "white"
        visible: false
        layer.enabled: true
    }
}
