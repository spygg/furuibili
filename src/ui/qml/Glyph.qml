import QtQuick
import QtQuick.Effects
import BiliQml

// 单色 SVG 图标 + 着色，供导航 / 按钮复用
Item {
    id: glyph
    property string source: ""
    property string color: Theme.sub
    property int size: 24
    property bool filled: true

    implicitWidth: size
    implicitHeight: size
    width: size
    height: size

    Image {
        id: img
        anchors.fill: parent
        source: glyph.source
        sourceSize: Qt.size(Math.max(1, glyph.size * 2), Math.max(1, glyph.size * 2))
        fillMode: Image.PreserveAspectFit
        smooth: true
        visible: false
    }

    MultiEffect {
        anchors.fill: img
        source: img
        colorization: 1.0
        colorizationColor: glyph.color
        opacity: glyph.opacity
        visible: glyph.source !== ""
        // 图标内容静态，缓存着色结果，避免每帧重跑着色 shader
        layer.enabled: true
    }
}
