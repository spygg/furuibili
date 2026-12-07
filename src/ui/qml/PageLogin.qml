import QtQuick
import QtQuick.Controls
import BiliQml

// 登录页：扫码登录（passport 出码 + 轮询）+ 账号密码登录（与官网同一套 RSA 流程），
// 已登录时直接显示账号卡片。二维码是本机用 QrProvider 画出来的，不需要任何 SDK。
Item {
    id: page

    readonly property bool wide: width >= 900
    readonly property bool logged: Account.loggedIn
    readonly property string state: Account.qrState

    // 0 = 扫码，1 = 密码
    property int mode: 0
    property string accountText: ""
    property string passwordText: ""

    signal backRequested()
    signal loggedIn()

    function doPasswordLogin() {
        if (Account.busy)
            return
        Account.loginWithPassword(accountText, passwordText)
    }

    // 内置网页登录：密码登录被风控拦（-105）或用户主动选择时打开。
    // WebView 是原生子窗口，必须由 Loader 整块创建/销毁。
    function openWebLogin() {
        if (!WebLogin.available)
            return
        webLoginLoader.active = true
    }

    function switchMode(next) {
        if (mode === next)
            return
        mode = next
        if (mode === 0) {
            if (!Account.loggedIn)
                Account.startQrLogin()
        } else {
            Account.cancelQrLogin()
        }
    }

    Component.onCompleted: {
        if (!Account.loggedIn && mode === 0)
            Account.startQrLogin()
    }
    Component.onDestruction: Account.cancelQrLogin()

    Connections {
        target: Account

        function onLoginSucceeded() {
            page.passwordText = ""
            webLoginLoader.active = false
            page.loggedIn()
        }

        // 密码登录回 -105：服务端要人机校验，自动切到官网页面（含验证码）
        function onVerificationRequired() {
            page.openWebLogin()
        }
    }

    Rectangle {
        anchors.fill: parent
        color: Theme.bg
    }

    // ---------------- 顶栏 ----------------
    Item {
        id: header
        width: parent.width
        height: Theme.px(52)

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
                text: page.logged ? qsTr("账号") : qsTr("登录")
                color: Theme.text
                font.pixelSize: Theme.px(16)
                font.bold: true
            }
        }
    }

    // ---------------- 内容 ----------------
    Flickable {
        id: flicker
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: header.bottom
        anchors.bottom: parent.bottom
        contentWidth: width
        contentHeight: body.height + Theme.px(40)
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        Column {
            id: body
            width: page.wide ? Math.min(Theme.px(420), parent.width - Theme.px(80))
                             : parent.width - Theme.margin * 2
            x: (parent.width - width) / 2
            // 内容不多时竖直居中，避免卡片孤零零挂在顶部、下方留一大片空白
            topPadding: Math.max(Theme.px(page.wide ? 40 : 20),
                                 (flicker.height - childrenRect.height) / 2)
            spacing: Theme.px(16)

            // ---------- 已登录：账号卡片 ----------
            Rectangle {
                width: parent.width
                visible: page.logged
                radius: Theme.radius
                color: Theme.card
                height: profileColumn.height + Theme.px(36)

                Column {
                    id: profileColumn
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: Theme.px(18)
                    spacing: Theme.px(14)

                    Row {
                        width: parent.width
                        spacing: Theme.px(14)

                        RoundedImage {
                            width: Theme.px(58)
                            height: Theme.px(58)
                            radius: width / 2
                            source: Account.userFace.length > 0 ? Bili.img(Account.userFace) : ""
                            placeholder: Theme.pinkSoft
                        }

                        Column {
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: Theme.px(6)
                            width: parent.width - Theme.px(72)

                            Row {
                                spacing: Theme.px(8)

                                Text {
                                    text: Account.userName
                                    color: Theme.text
                                    font.pixelSize: Theme.px(17)
                                    font.bold: true
                                }

                                Rectangle {
                                    visible: Account.vip
                                    width: Theme.px(34)
                                    height: Theme.px(16)
                                    radius: Theme.px(4)
                                    color: Theme.pinkSoft
                                    anchors.verticalCenter: parent.verticalCenter

                                    Text {
                                        anchors.centerIn: parent
                                        text: "大会员"
                                        color: Theme.pinkDark
                                        font.pixelSize: Theme.px(9)
                                    }
                                }
                            }

                            Text {
                                text: qsTr("UID %1 · LV%2").arg(Account.userMid).arg(Account.level)
                                color: Theme.sub
                                font.pixelSize: Theme.px(12)
                            }
                        }
                    }

                    Text {
                        width: parent.width
                        text: qsTr("登录态已保存在本机（SESSDATA 走 QSettings 持久化），下次启动自动恢复。")
                        color: Theme.faint
                        font.pixelSize: Theme.px(11)
                        wrapMode: Text.Wrap
                        lineHeight: 1.4
                    }

                    Rectangle {
                        width: parent.width
                        height: Theme.px(40)
                        radius: height / 2
                        color: Theme.bg
                        border.width: 1
                        border.color: Theme.line

                        Text {
                            anchors.centerIn: parent
                            text: qsTr("退出登录")
                            color: Theme.pinkDark
                            font.pixelSize: Theme.px(13)
                        }

                        MouseArea {
                            anchors.fill: parent
                            onClicked: logoutDialog.open()
                        }
                    }
                }
            }

            // ---------- 未登录：登录卡片 ----------
            Rectangle {
                width: parent.width
                visible: !page.logged
                radius: Theme.radius
                color: Theme.card
                height: loginColumn.height + Theme.px(36)

                Column {
                    id: loginColumn
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: Theme.px(18)
                    spacing: Theme.px(14)

                    // 分段切换：扫码 / 密码
                    Rectangle {
                        width: parent.width
                        height: Theme.px(38)
                        radius: height / 2
                        color: Theme.bg
                        border.width: 1
                        border.color: Theme.line

                        Row {
                            anchors.fill: parent
                            anchors.margins: Theme.px(3)
                            spacing: 0

                            Repeater {
                                model: [qsTr("扫码登录"), qsTr("密码登录")]

                                delegate: Rectangle {
                                    width: parent.width / 2
                                    height: parent.height
                                    radius: height / 2
                                    color: page.mode === index ? Theme.card : "transparent"

                                    Text {
                                        anchors.centerIn: parent
                                        text: modelData
                                        color: page.mode === index ? Theme.pinkDark : Theme.sub
                                        font.pixelSize: Theme.px(13)
                                        font.bold: page.mode === index
                                    }

                                    MouseArea {
                                        anchors.fill: parent
                                        onClicked: page.switchMode(index)
                                    }
                                }
                            }
                        }
                    }

                    // ---------------- 扫码 ----------------
                    Column {
                        width: parent.width
                        visible: page.mode === 0
                        spacing: Theme.px(14)

                        Text {
                            width: parent.width
                            text: qsTr("使用「哔哩哔哩」手机客户端扫码登录")
                            color: Theme.text
                            font.pixelSize: Theme.px(14)
                            font.bold: true
                            horizontalAlignment: Text.AlignHCenter
                        }

                        // 二维码本体 + 状态遮罩
                        Item {
                            width: Theme.px(220)
                            height: width
                            anchors.horizontalCenter: parent.horizontalCenter

                            Rectangle {
                                anchors.fill: parent
                                radius: Theme.radiusSmall
                                color: Theme.card
                                border.width: 1
                                border.color: Theme.line
                            }

                            Image {
                                id: qr
                                anchors.fill: parent
                                anchors.margins: Theme.px(10)
                                source: Account.qrImage
                                sourceSize.width: Theme.px(200)
                                sourceSize.height: Theme.px(200)
                                fillMode: Image.PreserveAspectFit
                                smooth: false
                                opacity: page.state === "scanned" || page.state === "expired" ? 0.25 : 1.0
                                visible: source != "" && page.state !== "loading"
                            }

                            CompLoading {
                                anchors.centerIn: parent
                                width: Theme.px(90)
                                height: Theme.px(70)
                                running: page.state === "loading"
                                visible: page.state === "loading"
                                text: qsTr("获取中")
                            }

                            // 已扫码待确认
                            Column {
                                anchors.centerIn: parent
                                spacing: Theme.px(8)
                                visible: page.state === "scanned"

                                Rectangle {
                                    width: Theme.px(46)
                                    height: width
                                    radius: width / 2
                                    color: Theme.pink
                                    anchors.horizontalCenter: parent.horizontalCenter

                                    Text {
                                        anchors.centerIn: parent
                                        text: "✓"
                                        color: "white"
                                        font.pixelSize: Theme.px(24)
                                        font.bold: true
                                    }
                                }

                                Text {
                                    text: qsTr("已扫码，请在手机上确认")
                                    color: Theme.text
                                    font.pixelSize: Theme.px(13)
                                    anchors.horizontalCenter: parent.horizontalCenter
                                }
                            }

                            // 过期 / 出错
                            Column {
                                anchors.centerIn: parent
                                spacing: Theme.px(10)
                                visible: page.state === "expired" || page.state === "error"

                                Text {
                                    text: page.state === "expired" ? qsTr("二维码已过期") : qsTr("获取失败")
                                    color: Theme.text
                                    font.pixelSize: Theme.px(13)
                                    anchors.horizontalCenter: parent.horizontalCenter
                                }

                                Rectangle {
                                    width: Theme.px(96)
                                    height: Theme.px(32)
                                    radius: height / 2
                                    color: Theme.pink
                                    anchors.horizontalCenter: parent.horizontalCenter

                                    Text {
                                        anchors.centerIn: parent
                                        text: qsTr("刷新")
                                        color: "white"
                                        font.pixelSize: Theme.px(12)
                                    }

                                    MouseArea {
                                        anchors.fill: parent
                                        onClicked: Account.startQrLogin()
                                    }
                                }
                            }
                        }

                        Text {
                            width: parent.width
                            text: Account.qrMessage
                            color: page.state === "error" ? Theme.pinkDark : Theme.sub
                            font.pixelSize: Theme.px(12)
                            horizontalAlignment: Text.AlignHCenter
                            wrapMode: Text.Wrap
                        }

                        Text {
                            width: parent.width
                            text: qsTr("登录后可看关注列表与收藏夹、解锁更高清晰度（未登录最高 720P）。")
                            color: Theme.faint
                            font.pixelSize: Theme.px(11)
                            wrapMode: Text.Wrap
                            lineHeight: 1.45
                        }
                    }

                    // ---------------- 密码 ----------------
                    Column {
                        width: parent.width
                        visible: page.mode === 1
                        spacing: Theme.px(12)

                        Text {
                            width: parent.width
                            text: qsTr("用哔哩哔哩账号登录")
                            color: Theme.text
                            font.pixelSize: Theme.px(14)
                            font.bold: true
                        }

                        // 账号
                        Rectangle {
                            width: parent.width
                            height: Theme.px(44)
                            radius: Theme.radiusSmall
                            color: Theme.bg
                            border.width: 1
                            border.color: accountField.activeFocus ? Theme.pink : Theme.line

                            TextField {
                                id: accountField
                                anchors.fill: parent
                                anchors.leftMargin: Theme.px(14)
                                anchors.rightMargin: Theme.px(14)
                                color: Theme.text
                                placeholderText: qsTr("手机号 / 邮箱")
                                placeholderTextColor: Theme.sub
                                font.pixelSize: Theme.px(13)
                                background: null
                                padding: 0
                                verticalAlignment: TextInput.AlignVCenter
                                selectByMouse: true
                                inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhEmailCharactersOnly
                                text: page.accountText
                                onTextChanged: page.accountText = text
                                onAccepted: passwordField.forceActiveFocus()
                            }
                        }

                        // 密码
                        Rectangle {
                            width: parent.width
                            height: Theme.px(44)
                            radius: Theme.radiusSmall
                            color: Theme.bg
                            border.width: 1
                            border.color: passwordField.activeFocus ? Theme.pink : Theme.line

                            TextField {
                                id: passwordField
                                anchors.fill: parent
                                anchors.leftMargin: Theme.px(14)
                                anchors.rightMargin: Theme.px(14)
                                color: Theme.text
                                placeholderText: qsTr("密码")
                                placeholderTextColor: Theme.sub
                                font.pixelSize: Theme.px(13)
                                background: null
                                padding: 0
                                echoMode: TextInput.Password
                                passwordCharacter: "•"
                                verticalAlignment: TextInput.AlignVCenter
                                selectByMouse: true
                                inputMethodHints: Qt.ImhHiddenText | Qt.ImhNoPredictiveText
                                text: page.passwordText
                                onTextChanged: page.passwordText = text
                                onAccepted: page.doPasswordLogin()
                            }
                        }

                        // 错误 / 状态
                        Text {
                            width: parent.width
                            visible: text.length > 0
                            text: Account.loginError
                            color: Theme.pinkDark
                            font.pixelSize: Theme.px(12)
                            wrapMode: Text.Wrap
                            lineHeight: 1.4
                        }

                        // 登录按钮
                        Rectangle {
                            id: pwdButton
                            // 账号密码都填了才「可提交」。未填完时按钮是浅粉底，
                            // 早期文字固定为白色 —— 白字压在浅粉上几乎看不见，
                            // 看起来像「按钮上没有字」。禁用态改用深粉字。
                            readonly property bool ready: page.accountText.length > 0
                                                          && page.passwordText.length > 0
                            width: parent.width
                            height: Theme.px(44)
                            radius: height / 2
                            color: (Account.busy || !ready) ? Theme.pinkSoft : Theme.pink

                            Text {
                                anchors.centerIn: parent
                                text: Account.busy ? qsTr("登录中…") : qsTr("登录")
                                color: (Account.busy || !pwdButton.ready) ? Theme.pinkDark : "white"
                                font.pixelSize: Theme.px(14)
                                font.bold: true
                            }

                            MouseArea {
                                anchors.fill: parent
                                enabled: !Account.busy
                                onClicked: page.doPasswordLogin()
                            }
                        }

                        Text {
                            width: parent.width
                            text: qsTr("密码在本机用服务端公钥（RSA / PKCS#1 v1.5）加密后提交，"
                                       + "不会明文传输，也不会保存在本地。若账号需要手机验证，请改用扫码登录。")
                            color: Theme.faint
                            font.pixelSize: Theme.px(11)
                            wrapMode: Text.Wrap
                            lineHeight: 1.45
                        }

                        Text {
                            text: qsTr("忘记密码 / 注册账号")
                            color: Theme.pink
                            font.pixelSize: Theme.px(12)
                            MouseArea {
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                onClicked: Qt.openUrlExternally("https://passport.bilibili.com/account/forget")
                            }
                        }

                        // 网页登录入口：客户端表单提交对陌生设备可能要人机校验
                        //（gaia/geetest 滑动拼图），官网页面里才能完成。平时密码
                        // 表单能过；被拦（-105）时也会自动跳到这里。
                        Rectangle {
                            visible: WebLogin.available
                            width: parent.width
                            height: Theme.px(40)
                            radius: height / 2
                            color: Theme.bg
                            border.width: 1
                            border.color: Theme.pink

                            Text {
                                anchors.centerIn: parent
                                text: qsTr("打开官网页面登录（含验证码，推荐）")
                                color: Theme.pinkDark
                                font.pixelSize: Theme.px(12)
                            }

                            MouseArea {
                                anchors.fill: parent
                                enabled: !Account.busy
                                onClicked: page.openWebLogin()
                            }
                        }

                        Text {
                            width: parent.width
                            text: qsTr("遇到「需要人机验证 / -105」时，点上面的按钮在官网页面里登录；"
                                       + "密码在本机用服务端公钥（RSA）加密后提交，不会明文传输、不会保存。")
                            color: Theme.faint
                            font.pixelSize: Theme.px(11)
                            wrapMode: Text.Wrap
                            lineHeight: 1.45
                        }
                    }
                }
            }
        }
    }

    // ---------------- 内置网页登录（覆盖整页，Loader 整块创建/销毁） ----------------
    Loader {
        id: webLoginLoader
        anchors.fill: parent
        active: false
        sourceComponent: CompWebLogin {
            onFinished: webLoginLoader.active = false
            onClosed: webLoginLoader.active = false
        }
    }

    // 退出登录确认：已登录状态下误触退出会丢掉登录态，先问一句
    CompConfirmDialog {
        id: logoutDialog
        title: qsTr("退出登录")
        message: qsTr("退出后需要重新登录才能查看关注、收藏与消息，确定继续吗？")
        confirmText: qsTr("退出")
        onConfirmed: Account.logout()
    }
}
