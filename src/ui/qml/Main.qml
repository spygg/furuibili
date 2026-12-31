import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window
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
    // 安全区：不用 Qt 的 SafeArea —— 它在「状态栏 + 挖孔」机型上会把两者相加，
    // 顶部平白多出一个状态栏高度，横屏还会把同一个值同时塞进 left/top。
    // 这里直接取平台侧读到的 WindowInsets，并且系统栏与挖孔**取 max 不相加**：
    // 灵动岛本身就在状态栏区域内，相加必然补过头。
    readonly property real safeTop: mobile ? Math.max(Platform.insetTop, Platform.cutoutTop) : 0
    readonly property real safeBottom: mobile ? Math.max(Platform.insetBottom,
                                                         Platform.cutoutBottom) : 0
    // 横屏挖孔在左/右（竖屏时这两个值通常是 0）
    readonly property real safeLeft: mobile ? Math.max(Platform.insetLeft, Platform.cutoutLeft) : 0
    readonly property real safeRight: mobile ? Math.max(Platform.insetRight,
                                                        Platform.cutoutRight) : 0

    // 车机兜底：部分车机（比亚迪等）的状态栏由车机自己那层绘制并盖在应用窗口上，
    // WindowInsets 的 statusBars / 挖孔 / Qt safeArea 全报 0 —— 应用无从得知顶栏
    // 被盖住了多少，首页顶部的搜索框与「推荐 / 排行」会被压掉一半，此时补 48dp。
    // 手机/平板/模拟器至少会报 statusBarTop 或 osSafeTop，不会误命中。
    //
    // 只要系统报过状态栏高度（statusBarTop > 0），顶部让位就交给 C++ 的差额算法：
    // 它按「窗口上沿 y」量实际让出了多少，报 32dp 就补 32dp（车机 1280x660@0,0 那台）；
    // 已由 Qt safeArea 或 ROM 表面下移让出的，差额算作 0 不再补。这里再叠一层会把
    // 后两种情形补成双份空白，所以一律返回 0。
    //
    // 注意这里用原始 dp，不跟 uiScale 放大：系统栏不是界面元素。
    readonly property real carTopFallback: {
        // 只在车机形态启用：手机全屏旋转的过渡期 WindowInsets 会短暂全报 0，
        // 若不加形态限制会误命中「车机自绘栏」兜底，首页顶上凭空多出 48dp 空白。
        if (!mobile || !Platform.isAndroid || !Platform.carMode || playerFullscreen)
            return 0
        if (Platform.insetTop > 0 || Platform.osSafeTop > 0 || Platform.cutoutTop > 0)
            return 0
        if (Platform.statusBarTop > 0)
            return 0
        return Platform.insetsReady ? 48 : 0
    }
    onCarTopFallbackChanged: if (carTopFallback > 0)
        console.log("[安全区] 车机未上报任何顶部 inset，补 " + carTopFallback + "dp 兜底")

    // 外壳实际让出的边距。抽成具名属性有两个用处：
    //   1) ColumnLayout 的 anchors 与日志读同一份值，不会「绑的是一套、打的是另一套」；
    //   2) 排障时能把「C++ 算出的 inset」「QML 落地值」两行对起来看 —— 车机现场
    //      没有 adb，只能靠日志分清是「系统没报」「报了 C++ 没补」还是「补了 QML 没用上」。
    readonly property real shellTop: (mobile && !playerFullscreen) ? Platform.insetTop : 0
    readonly property real shellBottom: mobile && !playerFullscreen ? Platform.insetBottom : 0
    readonly property real shellLeft: mobile ? Platform.insetLeft : 0
    readonly property real shellRight: mobile ? Platform.insetRight : 0
    // 内容区顶端到屏幕顶端的实际距离（= 顶部 padding + 外壳上边距）：被系统栏盖住时，
    // 这个数会明显小于系统上报的状态栏高度。
    readonly property real contentTop: (typeof window.topPadding === "undefined" ? 0
                                                                               : window.topPadding)
                                       + shellTop
    onContentTopChanged: if (mobile)
        console.log("[安全区] QML 落地: 内容顶端=" + Math.round(contentTop)
                    + "dp（topPadding=" + Math.round(typeof window.topPadding === "undefined"
                                                     ? 0 : window.topPadding)
                    + " 外壳上边距=" + Math.round(shellTop)
                    + " 车机兜底=" + Math.round(carTopFallback)
                    + "）")

    // 旋转、进出分屏、软键盘显隐都会改安全区，系统不会主动通知 Qt，这里显式补一次。
    // 窗口尺寸变化覆盖了旋转与分屏；visible 变化覆盖「从后台回来」那一趟。
    onVisibleChanged: if (mobile && visible) Platform.refreshInsets(window)

    readonly property var tabTitles: [qsTr("首页"), qsTr("关注"), qsTr("消息"),
                                      qsTr("我的")]

    // ---------------- 形态（车机 / 平板 / 手机共用一套判定） ----------------
    // 三档形态全部由「当前窗口尺寸」推出来，所以旋转、被系统分屏、拖动窗口都能跟上：
    //   landscape  全屏横屏 1920x720：左侧 rail + 多列网格 + 1.15 倍字号
    //   split      分屏（横屏的一半宽，约 960x720）：rail 收窄、字号回落到 1.0、
    //              元素间距按真实宽度重算，不会把「半个窗口」当成大屏硬塞大号元素
    //   portrait   竖屏 720x1920 / 手机 430x920：底部标签栏 + 单/双列
    //
    // 光看宽度不够：720 宽的竖屏会被误判成宽屏，所以再加一条「宽大于高」的条件。
    readonly property real aspect: width / Math.max(1, height)
    // 侧栏 ↔ 底部导航是结构性切换，加 40px 迟滞：拖动窗口在阈值附近时不来回跳
    property bool wideByWidth: false
    readonly property bool wide: wideByWidth
                                 || (Platform.carMode && width >= 700 && aspect > 1)
    // 分屏：仍然是横向，但宽度只有全屏的一半上下 —— 侧栏和字号都要收一档
    readonly property bool split: wide && width < 1180
    readonly property bool landscapeForm: wide && !split

    function updateForm() {
        const next = wideByWidth ? (width >= 860 && aspect >= 1.0)
                                 : (width >= 900 && aspect >= 1.02)
        if (next !== wideByWidth)
            wideByWidth = next
    }

    // 字号缩放跟着形态走：车机横屏放大 1.15，分屏/竖屏回落，桌面恒 1.0。
    // 必须在形态变化时重算 —— 早期只在启动时算一次，进分屏或旋转后字号就卡在旧值上了。
    readonly property real uiScaleTarget: !Platform.carMode ? 1.0
                                          : (landscapeForm ? 1.15 : (split ? 1.0 : 1.06))
    onUiScaleTargetChanged: Theme.uiScale = uiScaleTarget

    onWidthChanged: {
        updateForm()
        // 旋转 / 进分屏都会改窗口尺寸，安全区跟着变；系统不通知 Qt，这里补一次
        if (mobile)
            Platform.refreshInsets(window)
    }
    onHeightChanged: {
        updateForm()
        if (mobile)
            Platform.refreshInsets(window)
    }

    // 接管 Qt 6.9+ ApplicationWindow 的自动安全区内边距。
    //
    // 窗口已经由 FuruiActivity 改成「内容画进状态栏与挖孔」（LAYOUT_FULLSCREEN +
    // 挖孔模式 ALWAYS），所以整页必须由我们按 WindowInsets 补一次内边距，否则
    // 顶栏会钻到状态栏下面、被灵动岛压住。
    //
    // 这里显式赋值覆盖 Qt 那条 safeAreaMargins 绑定，好处有二：
    //   · 键盘弹出时 Android 会把 IME 高度也算进 safeArea.top（实测 40→96dp），
    //     跟着 Qt 走就是「点搜索框整页往下跳一截」；我们的值只取状态栏/挖孔。
    //   · 口径唯一：osSafe* 与页面里用的 safeTop/safeBottom 同源，不会出现
    //     「padding 让一次、QML 又补一次」的双倍空白。
    // 全屏播放例外：整页铺满（含挖孔区），由 CompPlayerBar 自己按 cutout* 让开。
    //
    // 必须运行时探测：Qt5 的 ApplicationWindow 没有 topPadding，声明式写法会直接
    // 「Cannot assign to non-existent property」把整页加载搞挂（本项目踩过一次）。
    function bindSafeAreaPadding() {
        if (typeof window.topPadding === "undefined")
            return
        // 照 free_music_hunyuan 的分工：
        //   · topPadding 绑 osSafeTop（= Qt safeArea 的冻结值）。显式赋值覆盖 Qt 那条
        //     自动绑定，键盘弹出时不再把 IME 高度当成状态栏把整页推下去；数值与 Qt
        //     自己让的相同，不会双倍。
        //   · 其余 padding 清零，差额（inset*）由下面的外壳 anchors 让。
        // 全屏播放例外：整页铺满（含挖孔区），由 CompPlayerBar 自己按 cutout* 让开。
        // 沉浸页例外：视频页（PageVideo.immersive）铺满窗口做沉浸式 —— 状态栏透明
        // （SystemUi 手机路径），视频从 y=0 起与官方一致；topPadding 若照常让出
        // 状态栏高度，播放器/信息区整体下移一截，看起来就是「太靠下」。
        window.topPadding = Qt.binding(function() {
            // carTopFallback 只在顶部三类 inset 全为 0（顶部压根没让位）时才非 0，
            // 与 osSafeTop 互斥，不会叠加出双倍空白。
            return (mobile && !playerFullscreen && !overlayImmersive)
                    ? (Platform.osSafeTop + carTopFallback) : 0
        })
        window.leftPadding = 0
        window.rightPadding = 0
        window.bottomPadding = 0
    }

    Component.onCompleted: {
        bindSafeAreaPadding()
        updateForm()
        Theme.uiScale = uiScaleTarget
        if (mobile)
            Platform.refreshInsets(window)
    }

    property int currentTab: 0
    // 四个一级 Tab 页按需实例化：首次切到对应 tab 时才创建，避免启动时把
    // 首页/关注/消息/我的 的整棵 QML 树和图片全部加载进来。
    property bool followingLoaded: false
    property bool messageLoaded: false
    property bool mineLoaded: false
    onCurrentTabChanged: {
        if (currentTab === 1)
            followingLoaded = true
        else if (currentTab === 2)
            messageLoaded = true
        else if (currentTab === 3)
            mineLoaded = true
    }
    // 覆盖层当前页面的副标题（标题栏右上角「· 详情 / 设置 / 登录」）
    property string overlayTitle: ""
    // 视频页全屏：隐藏自绘标题栏（含 overlay 的顶部让位），否则横屏时顶上
    // 还留着一条窗口标题栏，看起来就是「全屏了还有信息栏」
    property bool playerFullscreen: false
    // 覆盖层栈顶是否是沉浸页（PageVideo 声明 immersive: true）：沉浸页要铺满
    // 窗口（含状态栏区域），bindSafeAreaPadding 据此把 topPadding 归零
    readonly property bool overlayImmersive: {
        const item = overlay.currentItem
        return overlay.visible && !!item && item.immersive === true
    }
    // 覆盖层要不要跟外壳吃同一套安全区。
    // 设置 / 登录 / 搜索这些页自己不做状态栏让位，覆盖层又不吃 ColumnLayout 的
    // anchors（它是平级、直接铺满窗口），于是车机上 32dp 的自绘信息栏会压住设置页
    // 顶栏 —— 首页已经让开了，设置页却还钻在信息栏下面。沉浸页（视频）例外：
    // 那时 topPadding 已归零，由 PageVideo 自己按 statusBarTop 让开。
    readonly property bool overlayNeedsInset: !playerFullscreen && !overlayImmersive

    // ---------------- 后台播放 ----------------
    // 关闭窗口：开着「后台播放」且系统托盘可用时，只隐藏窗口 —— 进程和播放器都还在，
    // 声音继续；托盘菜单负责恢复/退出。关掉这个开关就是传统的「关窗即退出」。
    property bool trayHintShown: false

    onClosing: (close) => {
        if (Settings.backgroundPlay && Tray.available) {
            close.accepted = false
            Tray.hideWindow()
            if (!trayHintShown) {
                trayHintShown = true
                Tray.notify(qsTr("已最小化到托盘，音乐继续播放；右键托盘图标可退出"))
            }
        }
    }

    // 关掉后台播放时，最小化即暂停（否则窗口看不见了声音还在放，用户找不到开关）
    onVisibilityChanged: {
        if (!Settings.backgroundPlay && visibility === Window.Minimized)
            pauseCurrentPlayback()
    }

    function pauseCurrentPlayback() {
        const item = overlay.currentItem
        if (item && typeof item.pausePlayback === "function")
            item.pausePlayback()
    }

    // 托盘菜单「播放 / 暂停」：转给栈顶视频页
    function toggleCurrentPlayback() {
        const item = overlay.currentItem
        if (item && typeof item.togglePlayback === "function")
            item.togglePlayback()
    }

    // 系统媒体命令（灵动岛/通知栏/耳机/车机的播放按钮）经 MediaSession 回传。
    // 只有当前栈顶是视频页才响应——避免主界面上点通知播放键时报错。
    Connections {
        target: (typeof MediaSession !== "undefined") ? MediaSession : null
        function onCommand(action, position) {
            const item = overlay.currentItem
            const usable = item && typeof item.pausePlayback === "function"
            switch (action) {
            case 1: // 播放（确保播放，不是切换）
                if (usable && typeof item.playIfPaused === "function")
                    item.playIfPaused()
                break
            case 2: // 暂停
                if (usable)
                    item.pausePlayback()
                break
            case 3: // 下一集
                if (usable && typeof item.nextPlayback === "function") item.nextPlayback()
                break
            case 4: // 上一集
                if (usable && typeof item.prevPlayback === "function") item.prevPlayback()
                break
            case 5: // 跳转（毫秒）
                if (usable && typeof item.seekTo === "function") item.seekTo(position)
                break
            case 6: // 停止
                if (usable) item.pausePlayback()
                break
            }
        }
    }

    function openVideo(bvid) {
        if (!bvid || bvid.length === 0)
            return
        overlayTitle = qsTr("详情")
        console.log("[nav] 打开视频 " + bvid + "，depth=" + overlay.depth)
        overlay.push(videoComponent, { "bvid": bvid })
    }

    // 启动续播：正常启动时回到上次未看完的视频 / 合集剧集（带本地播放进度）
    function resumeLastPlayback() {
        if (!Settings.autoResume || overlay.depth > 1)
            return false
        var last = Settings.lastPlayback()
        if (!last || !last.bvid)
            return false
        console.log("[resume] 启动续播 " + last.bvid + " @ "
                    + Math.round(Number(last.posMs) || 0))
        openVideo(last.bvid)
        return true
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

    // 支持我：作者收款码（微信 / 支付宝），从「我的」页进入
    function openSupportMe() {
        overlayTitle = qsTr("支持我")
        console.log("[nav] 打开支持我，depth=" + overlay.depth)
        overlay.push(supportComponent, {})
    }

    // 意见反馈：正文 + 可选照片 + 可选最近日志，走系统邮件应用
    function openFeedback() {
        overlayTitle = qsTr("意见反馈")
        console.log("[nav] 打开意见反馈，depth=" + overlay.depth)
        // 每次进入都是一张干净的表单：上次未发出去的照片不该跟着进新反馈
        Feedback.clearPhotos()
        overlay.push(feedbackComponent)
    }

    function openLogin() {
        overlayTitle = Account.loggedIn ? qsTr("账号") : qsTr("登录")
        console.log("[nav] 打开登录，depth=" + overlay.depth)
        overlay.push(loginComponent, {})
    }

    // 我的收藏：独立页面（收藏夹 / 视频 两个视图），从「我的」页进入
    function openFavorites() {
        overlayTitle = qsTr("我的收藏")
        console.log("[nav] 打开收藏，depth=" + overlay.depth)
        overlay.push(favoritesComponent, {})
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

    // 排障用（--fullscreen）：视频页直接进全屏，配合 --shot 做全屏视觉回归
    function debugFullscreen() {
        const item = overlay.currentItem
        if (item && typeof item.toggleFullscreen === "function")
            item.toggleFullscreen()
    }

    // 视觉回归（--popup speed|quality）：打开播放页对应弹窗，配合 --shot 截图
    function debugOpenPopup(name) {
        const item = overlay.currentItem
        if (item && typeof item.debugPopup === "function")
            item.debugPopup(name)
    }

    // 开放 API 用：/select-tab?index=N
    function selectTab(index) {
        const i = Number(index)
        if (i >= 0 && i < window.tabTitles.length)
            window.currentTab = i
    }

    // 开放 API 用：/theme?mode=light|dark|system
    function setThemeMode(mode) {
        Theme.mode = String(mode)
    }

    function toggleTheme() {
        Theme.toggleDark()
    }

    // 统一的返回键处理：先关覆盖层，再退出关注页第二层，最后回到首页。
    // 返回 false 表示已经在首页顶层，交给系统（Android 上就是退出应用）。
    function handleBackNavigation() {
        if (overlay.depth > 1) {
            overlay.pop()
            return true
        }
        if (window.currentTab === 1 && followingLoader.item
                && followingLoader.item.handleBackKey())
            return true
        if (window.currentTab !== 0) {
            window.currentTab = 0
            return true
        }
        return false
    }

    ColumnLayout {
        anchors.fill: parent
        // Keys 事件会从当前焦点项沿父链冒泡到这里。Android 的返回键落在
        // GridView 之类的子项上时，只有祖先项能稳定收到，所以处理逻辑不能只放在
        // 与页面平级的 keyRoot 里（那样按返回会直接把 Activity 结束掉）。
        Keys.onReleased: (event) => {
            if (event.key === Qt.Key_Back && window.handleBackNavigation())
                event.accepted = true
        }
        // 差额安全区（照 free_music_hunyuan 的外壳）：osSafe* 是 Qt 已让出的量
        // （走上面的 padding），inset* 是补齐缺口的部分（差额），两者相加 = 完整
        // 系统栏。横屏挖孔在左右、手势条在底，都由这里让开。
        anchors.topMargin: window.shellTop
        anchors.bottomMargin: window.shellBottom
        anchors.leftMargin: window.shellLeft
        anchors.rightMargin: window.shellRight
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
            // 分屏时窗口只有全屏的一半宽，rail 再占 92px 就太奢侈了，收窄到 72
            Rectangle {
                id: rail
                visible: window.wide
                Layout.preferredWidth: visible ? Theme.px(window.split ? 72 : 92) : 0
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
                    height: Theme.px(window.split ? 58 : 84)

                    Column {
                        anchors.centerIn: parent
                        spacing: Theme.px(4)
                        Image {
                            source: "assets/logo.svg"
                            sourceSize: Qt.size(72, 72)
                            width: Theme.px(window.split ? 26 : 34)
                            height: Theme.px(window.split ? 26 : 34)
                            anchors.horizontalCenter: parent.horizontalCenter
                        }
                        Text {
                            // 分屏时 rail 只有 72px，"bilibili" 这行会撑破边，直接省掉
                            visible: !window.split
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
                            // 跟着 rail 宽度走：分屏时 rail 只有 72px，写死 74 会压出边界
                            width: parent.width - Theme.px(6)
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
                        // 安全区已经由窗口 padding 让过（见 bindSafeAreaPadding），
                        // 顶栏这里再补就是双倍 —— 留着参数只为车机/桌面自绘标题栏的场景。
                        extraTop: 0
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

                        Loader {
                            id: homeLoader
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            active: true
                            sourceComponent: homeComponent
                        }

                        Loader {
                            id: followingLoader
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            active: window.currentTab === 1 || window.followingLoaded
                            sourceComponent: followingComponent
                        }

                        Loader {
                            id: messageLoader
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            active: window.currentTab === 2 || window.messageLoaded
                            sourceComponent: messageComponent
                        }

                        Loader {
                            id: mineLoader
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            active: window.currentTab === 3 || window.mineLoaded
                            sourceComponent: mineComponent
                        }
                    }

                    CompNavBar {
                        Layout.fillWidth: true
                        // 底部安全区同样由窗口 padding 让过，这里不再加 safeBottom
                        Layout.preferredHeight: window.wide ? 0 : Theme.px(58)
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
            if (event.key === Qt.Key_Back && window.handleBackNavigation())
                event.accepted = true
        }
    }

    // ---------------- 覆盖层（视频 / 设置 / 登录） ----------------
    StackView {
        id: overlay
        anchors.fill: parent
        // 桌面无边框窗口：覆盖层要从标题栏下面开始，否则登录/设置页会把
        // 自绘标题栏一起盖住，窗口既不能拖也没有关闭按钮。
        // 视频全屏时标题栏已隐藏，覆盖层也跟着顶到窗口最上沿。
        // 移动端再叠一层外壳安全区：覆盖层是窗口的平级项，拿不到 ColumnLayout
        // 的 anchors.topMargin，不自己让就会钻到系统栏/车机信息栏下面（v1.3.20
        // 首页修好、设置页仍被压住就是这个原因）。
        anchors.topMargin: (window.framed && !window.playerFullscreen)
                           ? Theme.px(Theme.titleBarHeight)
                           : (window.overlayNeedsInset ? window.shellTop : 0)
        anchors.bottomMargin: window.overlayNeedsInset ? window.shellBottom : 0
        // 必须有一个「基底」item：Qt 的 StackView 不会 pop 掉栈里最后一个元素，
        // 早期写成 initialItem: null 时 depth 只有 1，于是 pop() 静默失效 ——
        // 表现就是「所有页面的返回按钮都点不动」。基底是个空 Item，看不见也吃不到点击。
        initialItem: Item {}
        visible: depth > 1
        focus: visible
        // 覆盖层激活时焦点从这里走，底下那层收不到返回键
        // 返回键只在这里统一处理：页面内的 Keys.onPressed 若也 pop，
        // 同一次按键的 press + release 会连续弹出两层（嵌套页尤其明显）。
        Keys.onReleased: (event) => {
            if (event.key === Qt.Key_Back || event.key === Qt.Key_Escape) {
                const item = overlay.currentItem
                if (item && typeof item.handleBackKey === "function"
                           && item.handleBackKey()) {
                    // 页面自己消化了（例如收藏页从「某个收藏夹」回到收藏夹列表、全屏选集抽屉）
                } else if (item && item.fullscreen === true
                        && typeof item.toggleFullscreen === "function") {
                    item.toggleFullscreen()
                } else if (overlay.depth > 1) {
                    overlay.pop()
                } else if (window.currentTab !== 0) {
                    window.currentTab = 0
                }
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
        id: homeComponent
        PageHome {
            anchors.fill: parent
            wide: window.wide
            onVideoRequested: (bvid) => window.openVideo(bvid)
        }
    }

    Component {
        id: followingComponent
        PageFollowing {
            anchors.fill: parent
            wide: window.wide
            onVideoRequested: (bvid) => window.openVideo(bvid)
            onLoginRequested: window.openLogin()
        }
    }

    Component {
        id: messageComponent
        PageMessage {
            anchors.fill: parent
            wide: window.wide
            onVideoRequested: (bvid) => window.openVideo(bvid)
            onLoginRequested: window.openLogin()
        }
    }

    Component {
        id: mineComponent
        PageMine {
            anchors.fill: parent
            wide: window.wide
            onVideoRequested: (bvid) => window.openVideo(bvid)
            onSettingsRequested: window.openSettings()
            onSupportRequested: window.openSupportMe()
            onFeedbackRequested: window.openFeedback()
            onLoginRequested: window.openLogin()
            // 离线缓存入口 → 覆盖层；动态/关注/粉丝统计 → 关注页
            onDownloadRequested: window.openDownloads()
            onFavoritesRequested: window.openFavorites()
            onFollowingRequested: window.currentTab = 1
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
            // 页面销毁时 PageVideo 会在 Component.onDestruction 里把系统窗口拉回
            // 普通态，并 emit fullscreenToggled(false) 让这里复位窗口标记；否则
            // 回到首页后窗口仍按全屏排版，标题栏却已经画出来了。
            onFullscreenToggled: (on) => { window.playerFullscreen = on }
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
        id: supportComponent
        PageSupportMe {
            wide: window.wide
            onBackRequested: {
                console.log("[nav] 支持我页返回，depth=" + overlay.depth)
                overlay.pop()
            }
        }
    }

    Component {
        id: feedbackComponent
        PageFeedback {
            wide: window.wide
            onBackRequested: {
                console.log("[nav] 意见反馈页返回，depth=" + overlay.depth)
                overlay.pop()
            }
        }
    }

    Component {
        id: favoritesComponent
        PageFavorites {
            wide: window.wide
            onBackRequested: {
                console.log("[nav] 收藏页返回，depth=" + overlay.depth)
                overlay.pop()
            }
            onVideoRequested: (bvid) => window.openVideo(bvid)
            onLoginRequested: window.openLogin()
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
