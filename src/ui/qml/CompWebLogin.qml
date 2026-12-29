import QtQuick
import QtQuick.Controls
import BiliQml
import QtWebView

// 官网真实登录页（内嵌 WebView）—— 密码登录遇到验证码 / 风控（-105）时的出路。
//
// 为什么不在客户端里自己画验证码：B 站的人机校验是 gaia / geetest 行为式挑战
//（滑动拼图），没有公开的本地实现，只有官网页面本身过得去。用户在真实页面里
// 完成登录（含验证码），登录态 SESSDATA 是 HttpOnly，document.cookie 读不到，
// 这里从平台原生 CookieManager（Android JNI）或 WebView2 Cookie 桥（Windows
// 自编译插件）轮询读回，交给 Account.importWebCookies() 注入应用 Cookie 罐。
//
// 原生窗口约束：WebView 是原生子窗口，QML 的 clip 管不住它 —— 本组件必须被
// Loader 整块创建 / 销毁（关闭时 active=false），不能只置 visible=false。
Item {
    id: root

    // 用官网登录页主域名轮询：登录成功后 SESSDATA / bili_jct 落在 .bilibili.com
    readonly property string pollUrl: "https://passport.bilibili.com"

    signal finished()
    signal closed()

    property string lastInFlightCookie: ""
    property string failedCookie: ""
    property double lastFailAt: 0

    function pollCookies() {
        if (root.lastInFlightCookie !== "")
            return
        const cookies = WebLogin.cookiesForUrl(root.pollUrl)
        if (cookies.length === 0 || cookies.indexOf("SESSDATA=") < 0)
            return
        const m = /(?:^|;\s*)SESSDATA=([^;]+)/.exec(cookies)
        if (!m || m[1].length < 8)
            return
        if (cookies === root.failedCookie && Date.now() - root.lastFailAt < 8000)
            return
        root.lastInFlightCookie = cookies
        // 不在此处立即 root.finished()：等 Account 写罐后请求 nav 确认 isLogin 再关闭
        Account.importWebCookies(cookies)
    }

    Connections {
        target: Account
        function onWebLoginImportFailed(message) {
            root.failedCookie = root.lastInFlightCookie
            root.lastFailAt = Date.now()
            root.lastInFlightCookie = ""
        }
        function onLoginSucceeded() {
            pollTimer.stop()
            root.finished()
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
                    onClicked: root.closed()
                }
            }

            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("官网登录")
                color: Theme.text
                font.pixelSize: Theme.px(16)
                font.bold: true
            }
        }

        Text {
            anchors.right: parent.right
            anchors.rightMargin: Theme.px(14)
            anchors.verticalCenter: parent.verticalCenter
            text: web.loading ? qsTr("加载中…")
                           : (Account.busy ? qsTr("正在验证登录状态…") : qsTr("完成登录后自动返回"))
            color: Theme.sub
            font.pixelSize: Theme.px(11)
        }

        // 加载进度细条
        Rectangle {
            anchors.bottom: parent.bottom
            width: parent.width * web.loadProgress / 100
            height: 2
            color: Theme.pink
            visible: web.loading
        }
    }

    // ---------------- 官网页面本体 ----------------
    WebView {
        id: web
        anchors.top: header.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        url: "https://passport.bilibili.com/login"

        onLoadingChanged: function(loadRequest) {
            if (loadRequest.status === WebView.LoadSucceededStatus)
                root.pollCookies()
        }
    }

    // Cookie 轮询：SESSDATA 是 HttpOnly，页面加载完成事件不可靠（可能有跳转），
    // 用 1 秒一轮的定时器兜底；轮到即停，导入后整层关闭。
    Timer {
        id: pollTimer
        interval: 1000
        repeat: true
        running: true
        onTriggered: root.pollCookies()
    }

    Component.onCompleted: if (!WebLogin.available)
        console.log("[weblogin] 平台 WebView 后端不可用，网页登录不可用")
    Component.onDestruction: pollTimer.stop()
}
