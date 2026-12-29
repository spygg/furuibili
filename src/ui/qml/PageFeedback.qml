import QtQuick
import QtQuick.Controls
import BiliQml

// 意见反馈：正文必填，照片与最近日志可选，先走系统邮件应用发送。
// 发送逻辑在 FeedbackManager（core/feedbackmanager.cpp），本页只负责收集输入与反馈状态。
Item {
    id: page
    property bool wide: false
    signal backRequested()

    function photoUrl(path) {
        if (!path)
            return ""
        if (path.indexOf("file:") === 0 || path.indexOf("qrc:") === 0)
            return path
        return "file://" + (path.charAt(0) === "/" ? "" : "/") + path
    }

    Rectangle {
        anchors.fill: parent
        color: Theme.bg
    }

    // ---------- 顶栏（与设置 / 支持我一致）----------
    Item {
        id: header
        width: parent.width
        height: Theme.px(54)

        Rectangle {
            anchors.fill: parent
            color: Theme.card
        }

        Row {
            anchors.left: parent.left
            anchors.leftMargin: Theme.px(6)
            anchors.verticalCenter: parent.verticalCenter
            spacing: Theme.px(2)

            Item {
                width: Theme.px(40)
                height: Theme.px(40)
                Glyph {
                    anchors.centerIn: parent
                    source: "assets/ic_back.svg"
                    size: Theme.px(20)
                    color: Theme.text
                }
                MouseArea {
                    anchors.fill: parent
                    onClicked: page.backRequested()
                }
            }

            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("意见反馈")
                color: Theme.text
                font.pixelSize: Theme.px(16)
                font.bold: true
            }
        }

        Rectangle {
            anchors.bottom: parent.bottom
            width: parent.width
            height: 1
            color: Theme.line
        }
    }

    Flickable {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: header.bottom
        anchors.bottom: parent.bottom
        contentWidth: width
        contentHeight: contentColumn.height + Theme.px(36)
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        Column {
            id: contentColumn
            width: Math.min(parent.width - Theme.px(28), Theme.px(760))
            anchors.horizontalCenter: parent.horizontalCenter
            spacing: Theme.px(14)

            // ---------- 引子 ----------
            Rectangle {
                width: parent.width
                height: introColumn.height + Theme.px(32)
                radius: Theme.radius
                color: Theme.card

                Column {
                    id: introColumn
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.topMargin: Theme.px(16)
                    anchors.leftMargin: Theme.px(16)
                    anchors.rightMargin: Theme.px(16)
                    spacing: Theme.px(6)

                    Text {
                        width: parent.width
                        text: qsTr("把问题告诉我")
                        color: Theme.pink
                        font.pixelSize: Theme.px(16)
                        font.bold: true
                    }
                    Text {
                        width: parent.width
                        text: qsTr("遇到闪退、播放异常，或者想提点建议，都可以写在这里。附上截图或最近日志能帮我更快定位。")
                        color: Theme.sub
                        font.pixelSize: Theme.px(12)
                        lineHeight: 1.5
                        wrapMode: Text.Wrap
                    }
                    Text {
                        width: parent.width
                        text: qsTr("反馈将作为邮件发送到 %1。设备装有邮件应用时会直接调起邮箱；没装也没关系，可以复制内容后手动发给我。").arg(Feedback.email)
                        color: Theme.faint
                        font.pixelSize: Theme.px(11)
                        wrapMode: Text.Wrap
                    }
                }
            }

            // ---------- 正文 ----------
            Text {
                text: qsTr("反馈内容")
                color: Theme.sub
                font.pixelSize: Theme.px(14)
                font.bold: true
            }

            Rectangle {
                width: parent.width
                height: Theme.px(180)
                radius: Theme.radius
                color: Theme.card
                border.width: 1
                border.color: Theme.line

                TextArea {
                    id: bodyEdit
                    anchors.fill: parent
                    anchors.margins: Theme.px(10)
                    color: Theme.text
                    placeholderText: qsTr("例如：在车机上点播放后黑屏，复现步骤是……")
                    placeholderTextColor: Theme.faint
                    font.pixelSize: Theme.px(13)
                    wrapMode: TextEdit.Wrap
                    selectByMouse: true
                    background: Rectangle { color: "transparent" }
                }

                Text {
                    anchors.right: parent.right
                    anchors.rightMargin: Theme.px(12)
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: Theme.px(8)
                    text: bodyEdit.text.length + " 字"
                    color: Theme.faint
                    font.pixelSize: Theme.px(10)
                }
            }

            // ---------- 照片 ----------
            Text {
                text: qsTr("照片（可选，可多选）")
                color: Theme.sub
                font.pixelSize: Theme.px(14)
                font.bold: true
            }

            Rectangle {
                width: parent.width
                height: photoFlow.height + Theme.px(24)
                radius: Theme.radius
                color: Theme.card

                Flow {
                    id: photoFlow
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: Theme.px(12)
                    spacing: Theme.px(10)

                    Repeater {
                        model: Feedback.photos

                        Item {
                            width: Theme.px(78)
                            height: Theme.px(78)

                            Rectangle {
                                anchors.fill: parent
                                radius: Theme.px(6)
                                color: Theme.bg
                                Image {
                                    anchors.fill: parent
                                    anchors.margins: Theme.px(2)
                                    source: page.photoUrl(modelData)
                                    sourceSize: Qt.size(Theme.px(160), Theme.px(160))
                                    fillMode: Image.PreserveAspectCrop
                                    asynchronous: true
                                    smooth: true
                                }
                            }

                            Item {
                                anchors.top: parent.top
                                anchors.right: parent.right
                                width: Theme.px(22)
                                height: Theme.px(22)
                                Rectangle {
                                    anchors.centerIn: parent
                                    width: Theme.px(18)
                                    height: Theme.px(18)
                                    radius: width / 2
                                    color: "#99000000"
                                }
                                Text {
                                    anchors.centerIn: parent
                                    text: "×"
                                    color: "white"
                                    font.pixelSize: Theme.px(14)
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    onClicked: Feedback.removePhoto(index)
                                }
                            }
                        }
                    }

                    // 添加按钮永远在最后
                    Item {
                        width: Theme.px(78)
                        height: Theme.px(78)
                        Rectangle {
                            anchors.fill: parent
                            radius: Theme.px(6)
                            color: "transparent"
                            border.width: 1
                            border.color: Theme.line
                        }
                        Text {
                            anchors.centerIn: parent
                            text: qsTr("＋ 添加")
                            color: Theme.pink
                            font.pixelSize: Theme.px(12)
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: Feedback.pickPhotos()
                        }
                    }
                }
            }

            // ---------- 日志开关 ----------
            Rectangle {
                width: parent.width
                height: Theme.px(68)
                radius: Theme.radius
                color: Theme.card

                Column {
                    anchors.left: parent.left
                    anchors.leftMargin: Theme.px(14)
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.px(3)

                    Text {
                        text: qsTr("附带最近日志")
                        color: Theme.text
                        font.pixelSize: Theme.px(13)
                    }
                    Text {
                        text: Feedback.logSizeText + qsTr("（含设备型号与版本，可保护隐私关闭）")
                        color: Theme.faint
                        font.pixelSize: Theme.px(10)
                    }
                }

                CompSwitch {
                    id: attachLog
                    anchors.right: parent.right
                    anchors.rightMargin: Theme.px(14)
                    anchors.verticalCenter: parent.verticalCenter
                    checked: true
                }

                MouseArea {
                    anchors.left: parent.left
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    width: parent.width - Theme.px(80)
                    onClicked: attachLog.checked = !attachLog.checked
                }
            }

            // 状态提示放在发送按钮上方：出问题时第一眼就能看到，不用往下翻
            Text {
                id: statusText
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                color: Theme.faint
                font.pixelSize: Theme.px(11)
                wrapMode: Text.Wrap
            }

            // ---------- 发送 ----------
            Rectangle {
                width: parent.width
                height: Theme.px(46)
                radius: Theme.radius
                color: bodyEdit.text.trim().length > 0 ? Theme.pink : Theme.line
                opacity: bodyEdit.text.trim().length > 0 ? 1 : 0.6

                Text {
                    anchors.centerIn: parent
                    text: qsTr("通过邮件发送")
                    color: "white"
                    font.pixelSize: Theme.px(14)
                    font.bold: true
                }

                MouseArea {
                    anchors.fill: parent
                    enabled: bodyEdit.text.trim().length > 0
                    onClicked: Feedback.send(bodyEdit.text, attachLog.checked)
                }
            }

            // 退路：设备上没有邮件应用时，复制内容自己发
            Rectangle {
                width: parent.width
                height: Theme.px(42)
                radius: Theme.radius
                color: "transparent"
                border.width: 1
                border.color: Theme.line

                Text {
                    anchors.centerIn: parent
                    text: qsTr("复制反馈内容")
                    color: bodyEdit.text.trim().length > 0 ? Theme.sub : Theme.faint
                    font.pixelSize: Theme.px(13)
                }

                MouseArea {
                    anchors.fill: parent
                    enabled: bodyEdit.text.trim().length > 0
                    onClicked: Feedback.copyToClipboard(bodyEdit.text)
                }
            }
        }
    }

    Connections {
        target: Feedback
        function onStatusMessage(text) {
            statusText.text = text
        }
    }
}
