import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import BiliQml

ApplicationWindow {
    id: window
    visible: true
    width: 1180
    height: 820
    minimumWidth: 360
    minimumHeight: 520
    color: Theme.bg
    title: qsTr("福瑞哔哩")

    // 桌面去系统边框，标题栏与缩放热区自绘；移动端保留系统窗口
    flags: Platform.framelessSupported ? (Qt.Window | Qt.FramelessWindowHint) : Qt.Window

    readonly property bool framed: Platform.framelessSupported
    readonly property bool mobile: Platform.isMobile
    readonly property var insets: SafeArea.margins
    readonly property real safeTop: mobile && insets ? insets.top : 0
    readonly property real safeBottom: mobile && insets ? insets.bottom : 0

    readonly property var tabTitles: [qsTr("首页"), qsTr("关注"), qsTr("消息"),
                                      qsTr("我的")]

    // 形态断点：
    //   车机横屏 1920x720、分屏（横屏一半）960x720 → 左侧 rail + 多列网格
    //   车机竖屏 720x1920、手机 430x920        → 底部标签栏 + 单/双列
    // 光看宽度不够：720 宽的竖屏会被误判成宽屏，所以再加一条「宽大于高」的条件。
    readonly property bool wide: (width >= 900 && width >= height * 1.02)
                                 || (Platform.carMode && width >= 700)

    property int currentTab: 0
    // 覆盖层当前页面的副标题（标题栏右上角「· 详情 / 设置 / 登录」）
    property string overlayTitle: ""
    // 视频页全屏：隐藏自绘标题栏（含 overlay 的顶部让位），否则横屏时顶上
    // 还留着一条窗口标题栏，看起来就是「全屏了还有信息栏」
    property bool playerFullscreen: false

    function applyScale() {
        Theme.uiScale = Platform.carMode ? 1.14 : 1.0
    }

    Component.onCompleted: applyScale()

    function openVideo(bvid) {
        if (!bvid || bvid.length === 0)
            return
        overlayTitle = qsTr("详情")
        console.log("[nav] 打开视频 " + bvid + "，depth=" + overlay.depth)
        overlay.push(videoComponent, { "bvid": bvid })
    }

    // 已缓存列表进入：网络详情照常加载，播放走本地文件（离线可用）
    function openCachedVideo(file, bvid) {
        if (!file || file.length === 0)
            return
        overlayTitle = qsTr("详情")
        overlay.push(videoComponent, { "bvid": bvid || "", "localFile": file })
    }

    function openSearch(keyword) {
        overlayTitle = qsTr("搜索")
        console.log("[nav] 打开搜索，depth=" + overlay.depth)
        overlay.push(searchComponent, keyword ? { "keyword": keyword } : {})
    }

    function openSettings() {
        overlayTitle = qsTr("设置")
        console.log("[nav] 打开设置，depth=" + overlay.depth)
        overlay.push(settingsComponent, {})
    }

    function openLogin() {
        overlayTitle = Account.loggedIn ? qsTr("账号") : qsTr("登录")
        console.log("[nav] 打开登录，depth=" + overlay.depth)
        overlay.push(loginComponent, {})
    }

    // 离线缓存（下载/已缓存）从「我的」页进入，不再是独立一级 tab
    function openDownloads() {
        overlayTitle = qsTr("离线缓存")
        console.log("[nav] 打开离线缓存，depth=" + overlay.depth)
        overlay.push(downloadComponent, {})
    }

    // 排障用（--weblogin）：登录页 + 直接打开内置网页登录层
    function openWebLogin() {
        openLogin()
        overlay.currentItem.openWebLogin()
    }

    // 开放 API 用：/select-tab?index=N
    function selectTab(index) {
        const i = Number(index)
        if (i >= 0 && i < window.tabTitles.length)
            window.currentTab = i
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        TitleBar {
            visible: window.framed && !window.playerFullscreen
            Layout.fillWidth: true
            // 必须钉死 min/pref/max：矮窗口下 ColumnLayout 会把标题栏压成 0 高，
            // 结果「无边框窗口没有标题栏」，drag 区也没了。
            Layout.preferredHeight: visible ? implicitHeight : 0
            Layout.minimumHeight: visible ? implicitHeight : 0
            Layout.maximumHeight: visible ? implicitHeight : 0
            subtitle: overlay.depth > 1 ? ("· " + window.overlayTitle)
                                        : ("· " + window.tabTitles[window.currentTab])
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            spacing: 0

            // ---------------- 车机 / 平板侧边栏 ----------------
            Rectangle {
                id: rail
                visible: window.wide
                Layout.preferredWidth: visible ? Theme.px(92) : 0
                Layout.fillHeight: true
                color: Theme.card

                Rectangle {
                    anchors.right: parent.right
                    width: 1
                    height: parent.height
                    color: Theme.line
                }

                Item {
                    id: railLogo
                    width: parent.width
                    height: Theme.px(84)

                    Column {
                        anchors.centerIn: parent
                        spacing: Theme.px(4)
                        Image {
                            source: "assets/logo.svg"
                            sourceSize: Qt.size(72, 72)
                            width: Theme.px(34)
                            height: Theme.px(34)
                            anchors.horizontalCenter: parent.horizontalCenter
                        }
                        Text {
                            text: "bilibili"
                            color: Theme.pink
                            font.pixelSize: Theme.px(10)
                            font.bold: true
                            anchors.horizontalCenter: parent.horizontalCenter
                        }
                    }
                }

                CompNavBar {
                    id: railNav
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: railLogo.bottom
                    anchors.bottom: railAccount.top
                    wide: true
                    current: window.currentTab
                    onSelected: (index) => window.currentTab = index
                }

                // 车机/桌面侧栏底部：账号入口（头像 + 昵称 / 未登录提示）
                Item {
                    id: railAccount
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: railSettings.top
                    height: Theme.px(58)

                    Column {
                        anchors.centerIn: parent
                        spacing: Theme.px(5)

                        RoundedImage {
                            width: Theme.px(30)
                            height: Theme.px(30)
                            radius: width / 2
                            source: Account.loggedIn && Account.userFace.length > 0
                                    ? Bili.img(Account.userFace) : ""
                            placeholder: Theme.pinkSoft
                            anchors.horizontalCenter: parent.horizontalCenter
                        }

                        Text {
                            text: Account.loggedIn ? Account.userName : qsTr("未登录")
                            color: Account.loggedIn ? Theme.text : Theme.sub
                            font.pixelSize: Theme.px(10)
                            elide: Text.ElideRight
                            width: Theme.px(74)
                            horizontalAlignment: Text.AlignHCenter
                            anchors.horizontalCenter: parent.horizontalCenter
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        onClicked: {
                            if (Account.loggedIn)
                                window.currentTab = 3
                            else
                                window.openLogin()
                        }
                    }
                }

                Item {
                    id: railSettings
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: Theme.px(62)

                    Column {
                        anchors.centerIn: parent
                        spacing: Theme.px(3)
                        Glyph {
                            source: "assets/ic_setting.svg"
                            size: Theme.px(20)
                            color: Theme.sub
                            anchors.horizontalCenter: parent.horizontalCenter
                        }
                        Text {
                            text: qsTr("设置")
                            color: Theme.sub
                            font.pixelSize: Theme.px(10)
                            anchors.horizontalCenter: parent.horizontalCenter
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        onClicked: window.openSettings()
                    }
                }
            }

            // ---------------- 主内容 ----------------
            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumWidth: 0
                Layout.minimumHeight: 0

                ColumnLayout {
                    anchors.fill: parent
                    spacing: 0

                    CompTopBar {
                        Layout.fillWidth: true
                        wide: window.wide
                        extraTop: window.safeTop
                        showSearch: true
                        title: window.tabTitles[window.currentTab]
                        onSearchOpened: window.openSearch()
                        onSearchRequested: (keyword) => window.openSearch(keyword)
                        onSettingsRequested: window.openSettings()
                        onLoginRequested: window.openLogin()
                    }

                    StackLayout {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Layout.minimumHeight: 0
                        currentIndex: window.currentTab

                        PageHome {
                            id: homePage
                            wide: window.wide
                            onVideoRequested: (bvid) => window.openVideo(bvid)
                        }

                        PageFollowing {
                            id: followingPage
                            wide: window.wide
                            onVideoRequested: (bvid) => window.openVideo(bvid)
                            onLoginRequested: window.openLogin()
                        }

                        PageMessage {
                            id: messagePage
                            wide: window.wide
                            onVideoRequested: (bvid) => window.openVideo(bvid)
                            onLoginRequested: window.openLogin()
                        }

                        PageMine {
                            id: minePage
                            wide: window.wide
                            onVideoRequested: (bvid) => window.openVideo(bvid)
                            onSettingsRequested: window.openSettings()
                            onLoginRequested: window.openLogin()
                            // 离线缓存入口 → 覆盖层；动态/关注/粉丝统计 → 关注页
                            onDownloadRequested: window.openDownloads()
                            onFollowingRequested: window.currentTab = 1
                        }
                    }

                    CompNavBar {
                        Layout.fillWidth: true
                        Layout.preferredHeight: window.wide ? 0 : Theme.px(58) + window.safeBottom
                        visible: !window.wide
                        wide: false
                        current: window.currentTab
                        onSelected: (index) => window.currentTab = index
                    }
                }
            }
        }
    }

    // 桌面无边框窗口的八向缩放热区（最大化时不需要）
    ResizeHandle {
        visible: window.framed && window.visibility !== Window.Maximized
    }

    Item {
        id: keyRoot
        anchors.fill: parent
        focus: true
        z: -1

        Keys.onReleased: (event) => {
            if (event.key === Qt.Key_Back) {
                if (overlay.depth > 1)
                    overlay.pop()
                else if (window.currentTab !== 0)
                    window.currentTab = 0
                event.accepted = true
            }
        }
    }

    // ---------------- 覆盖层（视频 / 设置 / 登录） ----------------
    StackView {
        id: overlay
        anchors.fill: parent
        // 桌面无边框窗口：覆盖层要从标题栏下面开始，否则登录/设置页会把
        // 自绘标题栏一起盖住，窗口既不能拖也没有关闭按钮。
        // 视频全屏时标题栏已隐藏，覆盖层也跟着顶到窗口最上沿。
        anchors.topMargin: (window.framed && !window.playerFullscreen)
                           ? Theme.px(Theme.titleBarHeight) : 0
        // 必须有一个「基底」item：Qt 的 StackView 不会 pop 掉栈里最后一个元素，
        // 早期写成 initialItem: null 时 depth 只有 1，于是 pop() 静默失效 ——
        // 表现就是「所有页面的返回按钮都点不动」。基底是个空 Item，看不见也吃不到点击。
        initialItem: Item {}
        visible: depth > 1
        focus: visible
        // 覆盖层激活时焦点从这里走，底下那层收不到返回键
        Keys.onReleased: (event) => {
            if (event.key === Qt.Key_Back && overlay.depth > 1) {
                overlay.pop()
                event.accepted = true
            }
        }

        pushEnter: Transition {
            NumberAnimation { property: "x"; from: overlay.width; to: 0; duration: 260; easing.type: Easing.OutCubic }
        }
        pushExit: Transition {
            NumberAnimation { property: "x"; from: 0; to: 0; duration: 260 }
        }
        popEnter: Transition {
            NumberAnimation { property: "x"; from: 0; to: 0; duration: 260 }
        }
        popExit: Transition {
            // 被弹出的页面从 0 滑到右侧屏外（早期写成 from: width → to: 0，页面会
            // 反而从右边滑进来再消失，看着像「返回按钮没反应」）
            NumberAnimation { property: "x"; from: 0; to: overlay.width; duration: 220; easing.type: Easing.InCubic }
        }
    }

    Component {
        id: videoComponent
        PageVideo {
            id: videoPage
            onBackRequested: {
                console.log("[nav] 视频页返回，depth=" + overlay.depth)
                overlay.pop()
            }
            // 全屏状态要通知窗口：隐藏标题栏 / 让 overlay 顶到最上沿。
            // 页面销毁（返回键弹出）时窗口可能还挂在全屏态，复位一下。
            onFullscreenToggled: (on) => { window.playerFullscreen = on }
            Component.onCompleted: videoPage.destroyed.connect(
                function() { window.playerFullscreen = false })
        }
    }

    Component {
        id: searchComponent
        PageSearch {
            wide: window.wide
            onBackRequested: {
                console.log("[nav] 搜索页返回，depth=" + overlay.depth)
                overlay.pop()
            }
            onVideoRequested: (bvid) => window.openVideo(bvid)
            Component.onCompleted: {
                if (keyword)
                    startSearch(keyword)
            }
        }
    }

    Component {
        id: settingsComponent
        PageSettings {
            onBackRequested: {
                console.log("[nav] 设置页返回，depth=" + overlay.depth)
                overlay.pop()
            }
        }
    }

    Component {
        id: downloadComponent
        PageDownload {
            wide: window.wide
            onBackRequested: {
                console.log("[nav] 离线缓存返回，depth=" + overlay.depth)
                overlay.pop()
            }
            onVideoRequested: (bvid) => window.openVideo(bvid)
            onPlayCached: (file, bvid) => window.openCachedVideo(file, bvid)
        }
    }

    Component {
        id: loginComponent
        PageLogin {
            onBackRequested: {
                console.log("[nav] 登录页返回，depth=" + overlay.depth)
                overlay.pop()
            }
            onLoggedIn: {
                overlay.pop()
                // 登录后推荐流会变成个性化内容，顺手刷新一次
                Bili.refreshHome()
            }
        }
    }
}
