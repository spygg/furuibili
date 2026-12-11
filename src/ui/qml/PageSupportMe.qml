import QtQuick
import BiliQml

// 支持我：作者收款码展示页。
// 图片走 qrc:/support/*（见 src/supportme/supportme.qrc），离线可用、不依赖网络。
Item {
    id: page
    property bool wide: false
    readonly property real qrWidth: page.wide ? Theme.px(190)
                                              : Math.min(contentColumn.width - Theme.px(40), Theme.px(250))
    signal backRequested()

    Rectangle {
        anchors.fill: parent
        color: Theme.bg
    }

    // ---------- 顶栏（与设置页一致）----------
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
                text: qsTr("支持我")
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
            spacing: Theme.px(16)

            // ---------- 引子 ----------
            Rectangle {
                width: parent.width
                // Rectangle 不会按子项自动撑高，显式取内容高度（QML 这块踩过多次）
                height: introColumn.height + Theme.px(36)
                radius: Theme.radius
                color: Theme.card

                Column {
                    id: introColumn
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.topMargin: Theme.px(18)
                    spacing: Theme.px(8)

                    Text {
                        width: parent.width
                        text: qsTr("请我喝杯咖啡")
                        color: Theme.pink
                        font.pixelSize: Theme.px(17)
                        font.bold: true
                    }

                    Text {
                        width: parent.width
                        text: qsTr("福瑞哔哩是我一个人利用业余时间敲出来的，从播放、弹幕到下载和车机适配，每一处细节都在慢慢打磨。如果它让你刷得更顺手一点，欢迎请我喝杯咖啡——你的每一份支持，都是我继续更新下去的动力。")
                        color: Theme.text
                        font.pixelSize: Theme.px(13)
                        lineHeight: 1.55
                        wrapMode: Text.Wrap
                    }

                    Text {
                        width: parent.width
                        text: qsTr("金额随意。也欢迎把使用中的问题和建议告诉我，每一条反馈我都会认真看。")
                        color: Theme.faint
                        font.pixelSize: Theme.px(11)
                        wrapMode: Text.Wrap
                    }
                }
            }

            // ---------- 收款码 ----------
            Text {
                text: qsTr("扫码支持")
                color: Theme.sub
                font.pixelSize: Theme.px(14)
                font.bold: true
            }

            Grid {
                width: parent.width
                columns: page.wide ? 2 : 1
                spacing: Theme.px(14)

                // 微信
                Rectangle {
                    width: page.wide ? Math.min((parent.width - Theme.px(14)) / 2, Theme.px(300))
                                     : parent.width
                    height: wechatColumn.height + Theme.px(28)
                    radius: Theme.radius
                    color: Theme.card

                    Column {
                        id: wechatColumn
                        anchors.horizontalCenter: parent.horizontalCenter
                        anchors.top: parent.top
                        anchors.topMargin: Theme.px(14)
                        spacing: Theme.px(8)

                        Text {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: qsTr("微信支付")
                            color: Theme.text
                            font.pixelSize: Theme.px(13)
                            font.bold: true
                        }

                        Rectangle {
                            width: page.qrWidth + Theme.px(12)
                            // 按图片宽度算高（原图约 1317x1791，比例 1.36），
                            // 不能用卡片宽度算：窄屏时卡片会比图片宽很多，留出一大块空白
                            height: page.qrWidth * 1.42 + Theme.px(12)
                            color: "white"
                            radius: Theme.px(6)

                            Image {
                                anchors.centerIn: parent
                                width: page.qrWidth
                                height: parent.height - Theme.px(10)
                                source: "qrc:/support/supportme/wechatpay.jpg"
                                fillMode: Image.PreserveAspectFit
                                smooth: true
                                asynchronous: true
                            }
                        }

                        Text {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: qsTr("用微信扫一扫")
                            color: Theme.faint
                            font.pixelSize: Theme.px(11)
                        }
                    }
                }

                // 支付宝
                Rectangle {
                    width: page.wide ? Math.min((parent.width - Theme.px(14)) / 2, Theme.px(300))
                                     : parent.width
                    height: alipayColumn.height + Theme.px(28)
                    radius: Theme.radius
                    color: Theme.card

                    Column {
                        id: alipayColumn
                        anchors.horizontalCenter: parent.horizontalCenter
                        anchors.top: parent.top
                        anchors.topMargin: Theme.px(14)
                        spacing: Theme.px(8)

                        Text {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: qsTr("支付宝")
                            color: Theme.text
                            font.pixelSize: Theme.px(13)
                            font.bold: true
                        }

                        Rectangle {
                            width: page.qrWidth + Theme.px(12)
                            // 按图片宽度算高（原图约 1317x1791，比例 1.36），
                            // 不能用卡片宽度算：窄屏时卡片会比图片宽很多，留出一大块空白
                            height: page.qrWidth * 1.42 + Theme.px(12)
                            color: "white"
                            radius: Theme.px(6)

                            Image {
                                anchors.centerIn: parent
                                width: page.qrWidth
                                height: parent.height - Theme.px(10)
                                source: "qrc:/support/supportme/aipay.jpg"
                                fillMode: Image.PreserveAspectFit
                                smooth: true
                                asynchronous: true
                            }
                        }

                        Text {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: qsTr("用支付宝扫一扫")
                            color: Theme.faint
                            font.pixelSize: Theme.px(11)
                        }
                    }
                }
            }

            Text {
                width: parent.width
                text: qsTr("谢谢你读到这里。无论是否打赏，都希望这个客户端能陪你多看几集好番。")
                color: Theme.faint
                font.pixelSize: Theme.px(11)
                wrapMode: Text.Wrap
                horizontalAlignment: Text.AlignHCenter
            }
        }
    }
}
