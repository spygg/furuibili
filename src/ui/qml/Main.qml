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
    title: qsTr("福瑞哔哩哔哩")

    // 桌面去系统边框，标题栏与缩放热区自绘；移动端保留系统窗口
    flags: Platform.framelessSupported ? (Qt.Window | Qt.FramelessWindowHint) : Qt.Window

    readonly property bool framed: Platform.framelessSupported
    readonly property bool mobile: Platform.isMobile
    readonly property var insets: SafeArea.margins
    readonly property real safeTop: mobile && insets ? insets.top : 0
    readonly property real safeBottom: mobile && insets ? insets.bottom : 0

    readonly property var tabTitles: [qsTr("首页"), qsTr("排行"), qsTr("搜索"),
                                      qsTr("下载"), qsTr("我的")]

    // 形态断点：
    //   车机横屏 1920x720、分屏（横屏一半）960x720 → 左侧 rail + 多列网格
    //   车机竖屏 720x1920、手机 430x920        → 底部标签栏 + 单/双列
    // 光看宽度不够：720 宽的竖屏会被误判成宽屏，所以再加一条「宽大于高」的条件。
    readonly property bool wide: (width >= 900 && width >= height * 1.02)
                                 || (Settings.carMode && width >= 700)

    property int currentTab: 0

    function applyScale() {
        Theme.uiScale = Settings.carMode ? 1.14 : 1.0
    }

    Component.onCompleted: applyScale()
    Connections {
        target: Settings
        function onCarModeChanged() { window.applyScale() }
    }

    function openVideo(bvid) {
        if (!bvid || bvid.length === 0)
            return
        overlay.push(videoComponent, { "bvid": bvid })
    }

    function openSettings() {
        overlay.push(settingsComponent, {})
    }

    function openLogin() {
        overlay.push(loginComponent, {})
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        TitleBar {
            visible: window.framed
            Layout.fillWidth: true
            // 必须钉死 min/pref/max：矮窗口下 ColumnLayout 会把标题栏压成 0 高，
            // 结果「无边框窗口没有标题栏」，drag 区也没了。
            Layout.preferredHeight: window.framed ? implicitHeight : 0
            Layout.minimumHeight: window.framed ? implicitHeight : 0
            Layout.maximumHeight: window.framed ? implicitHeight : 0
            subtitle: overlay.depth > 0 ? qsTr("· 详情") : ("· " + window.tabTitles[window.currentTab])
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
                                window.currentTab = 4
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
                        showSearch: window.currentTab !== 2
                        title: window.tabTitles[window.currentTab]
                        onSearchRequested: (keyword) => {
                            window.currentTab = 2
                            searchPage.startSearch(keyword)
                        }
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
                            onRankRequested: (rid) => {
                                window.currentTab = 1
                                rankPage.selectRid(rid)
                            }
                        }

                        PageRank {
                            id: rankPage
                            wide: window.wide
                            onVideoRequested: (bvid) => window.openVideo(bvid)
                        }

                        PageSearch {
                            id: searchPage
                            wide: window.wide
                            onVideoRequested: (bvid) => window.openVideo(bvid)
                        }

                        PageDownload {
                            id: downloadPage
                            wide: window.wide
                            onVideoRequested: (bvid) => window.openVideo(bvid)
                        }

                        PageMine {
                            id: minePage
                            wide: window.wide
                            onVideoRequested: (bvid) => window.openVideo(bvid)
                            onSettingsRequested: window.openSettings()
                            onLoginRequested: window.openLogin()
                            onDownloadRequested: window.currentTab = 3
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
                if (overlay.depth > 0)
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
        anchors.topMargin: window.framed ? Theme.px(Theme.titleBarHeight) : 0
        visible: depth > 0
        focus: visible
        initialItem: null
        // 覆盖层激活时焦点从这里走，底下那层收不到返回键
        Keys.onReleased: (event) => {
            if (event.key === Qt.Key_Back && overlay.depth > 0) {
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
            NumberAnimation { property: "x"; from: overlay.width; to: 0; duration: 260; easing.type: Easing.OutCubic }
        }
    }

    Component {
        id: videoComponent
        PageVideo {
            onBackRequested: overlay.pop()
        }
    }

    Component {
        id: settingsComponent
        PageSettings {
            onBackRequested: overlay.pop()
        }
    }

    Component {
        id: loginComponent
        PageLogin {
            onBackRequested: overlay.pop()
            onLoggedIn: overlay.pop()
        }
    }
}
