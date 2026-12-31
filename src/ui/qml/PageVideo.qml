import QtQuick
import QtQuick.Controls
import QtQuick.Window
import QtMultimedia
import BiliQml

Item {
    id: page
    property string bvid: ""

    property var info: ({})
    property var pages: []
    property int pageIndex: 0
    property int commentPage: 0
    property bool fullscreen: false
    // 沉浸页：Main 据此把窗口 topPadding 归零（普通页让出状态栏），配合
    // SystemUi 手机路径的透明状态栏，视频从 y=0 铺满窗口（与官方一致）
    property bool immersive: true
    property bool controlsVisible: true
    property var danmakuItems: []
    property real posMs: 0
    property real durMs: 0
    property string qualityName: "720P"
    property int currentQn: 64
    property bool favorite: false
    // 收藏夹分类弹窗：每个收藏夹的勾选状态，以及提交中的防重入标记
    property var favChecks: []
    property bool favSubmitting: false
    property bool descExpanded: false
    property real pendingSeek: -1
    // 断流自愈状态：expectPlaying 区分「用户/系统主动暂停」与「异常掉线停播」
    property bool expectPlaying: false
    property bool recovering: false
    property int recoverAttempts: 0
    property real lastRecoverAt: 0
    property real lastAudioPlayAttemptAt: 0
    property int stoppedStuckMs: 0
    // 左右滑动调节进度的预览状态（参照 B 站官方手势）
    property bool swipeActive: false
    property real swipePreviewMs: 0
    property bool swipeForward: true
    // 当前视频的倍速：打开视频时按该视频记住的倍速恢复（没有则取默认倍速），
    // 在播放页调整只影响本视频，不会改掉其它视频的倍速。
    property real playbackRate: Settings.playbackRate
    // DASH 高清（1080P+）走音画分离：视频轨静音渲染，音频轨由 audioPlayer 单独播
    property bool dashAudio: false
    // 批量缓存弹窗里每个分P的勾选状态（整体重新赋值才能触发绑定更新）
    property var cacheChecks: []
    // 合集缓存弹窗里每集剧集的勾选状态
    property var seasonChecks: []
    // 当前视频是否属于 UGC 合集（ugc_season），且合集里有多集可缓存
    readonly property bool inSeason: !!(page.info && page.info.season && page.info.season.episodes && page.info.season.episodes.length > 1)
    // 本地缓存播放：非空时直接播文件，不走 resolvePlay 网络解析
    property string localFile: ""
    // 进全屏前窗口是不是最大化：退出全屏要还原成最大化，否则窗口会莫名变小
    property bool wasMaximized: false
    // 官方历史上报的「当前播放身份」。换片时 videoReady 会先把 info/pages 换成新视频，
    // 再用实时 info/currentPage 配旧 posMs 就会把新 cid 报上旧进度；记住真正在播的
    // aid/cid，等这一集收尾时还能用正确的身份补报。
    property real reportAid: 0
    property real reportCid: 0
    property real reportStartTs: 0
    // 这一集是否已经按「看完」报过：播完后的换片补报不要再重复发 progress=-1
    property bool reportEnded: false

    signal backRequested()
    // 名字不能用 fullscreenChanged：property bool fullscreen 自动生成的
    // 变更信号就叫 fullscreenChanged，重名会导致 QML 引擎拒绝加载整页
    signal fullscreenToggled(bool on)

    readonly property bool wide: width >= 900 && !fullscreen
    // 宽屏信息面板贴窗口顶端时，要自己让开系统状态栏/挖孔并留一点呼吸边距，
    // 否则平板上标题第一行会顶到状态栏下面（沉浸页 window topPadding 为 0）。
    readonly property real infoTopInset: (wide && !fullscreen)
                                         ? Math.max(Platform.statusBarTop, Platform.cutoutTop)
                                           + Theme.px(10)
                                         : 0
    readonly property real playerWidth: fullscreen ? width : (wide ? Math.round(width * 0.66) : width)
    readonly property real playerHeight: fullscreen
                                         ? height
                                         : Math.min(Math.round(playerWidth * 9 / 16),
                                                    wide ? height - Theme.px(20) : Math.round(height * 0.6))
    readonly property var currentPage: (pages && pages.length > pageIndex) ? pages[pageIndex] : null
    property real lastAudioSyncAt: 0
    property bool audioSeekPending: false

    onBvidChanged: {
        if (bvid === "")
            return
        // 从本地缓存切到相关推荐/其它视频时，localFile 只属于原视频，不能继续播
        if (localFile !== "" && info && info.bvid && String(info.bvid) !== bvid)
            localFile = ""
        Bili.loadVideo(bvid)
    }

    // ---------------- 播放器 ----------------
    // 系统输出设备：Qt 的 AudioOutput 只在创建时取一次默认设备，之后蓝牙 /
    // 有线耳机接入或断开都不会自动跟随，必须显式重设 device（FFmpeg 后端会
    // 释放旧 sink 并按新设备重建）。设备列表由 Qt 自己的 AudioDeviceCallback
    // 更新，这里多试几拍，避开系统路由尚未切完的窗口。
    MediaDevices { id: mediaDevices }

    Timer {
        id: audioRouteTimer
        interval: 300
        repeat: true
        property int ticks: 0
        onTriggered: {
            ticks++
            page.applyAudioRoute()
            if (ticks >= 4) {
                stop()
                ticks = 0
            }
        }
    }

    Connections {
        target: mediaDevices
        function onAudioOutputsChanged() {
            audioRouteTimer.ticks = 0
            audioRouteTimer.restart()
        }
    }

    // 主播放器：单文件模式播完整 mp4（有声音）；DASH 模式播视频轨（无音轨，静音）
    // 仅靠 volume=0 不够：Android 音频后端在切换输出设备/重建 sink 时可能忽略
    // 音量缩放，且部分车机 HAL 对 0 音量仍会写入一路音频数据；必须同时 muted，
    // 彻底不向系统混音器提交第二路声音（用户感知就是「两个声音叠加」）。
    MediaPlayer {
        id: player
        audioOutput: AudioOutput { id: mainAudio; muted: page.dashAudio }
        videoOutput: videoOut
        playbackRate: page.playbackRate

        onPositionChanged: {
            page.posMs = position
            page.syncAudio()
        }
        onDurationChanged: page.durMs = duration

        // 音频轨跟随主播放器的状态走（play / pause / stop 全在这联动）
        onPlaybackStateChanged: {
            if (playbackState === MediaPlayer.PlayingState) {
                page.expectPlaying = true
                recoverResetTimer.restart()
                if (page.dashAudio && audioPlayer.source.toString() !== "")
                    audioPlayer.play()
                page.pokeControls()
            } else if (playbackState === MediaPlayer.PausedState) {
                recoverResetTimer.stop()
                // 音频轨可能仍在加载/已起播：无条件暂停，避免主画面暂停后音频自己响起
                if (page.dashAudio && audioPlayer.playbackState !== MediaPlayer.StoppedState)
                    audioPlayer.pause()
                page.controlsVisible = true
            } else if (playbackState === MediaPlayer.StoppedState) {
                recoverResetTimer.stop()
                audioPlayer.stop()
                page.controlsVisible = true
            }
            // 播放时向系统申请音频焦点，暂停时释放：申请到之后别的应用出声
            // （来电、导航播报、另一个播放器）系统会通知我们，见下面的 Connections
            if (typeof Audio !== "undefined")
                Audio.setPlaying(playbackState === MediaPlayer.PlayingState)
            page.syncTray()
            page.syncMediaSession()
            page.syncKeepScreenOn()
        }

        // 自动播放（onPlayResolved / autoPlay）不走 togglePlay()，不会调用
        // pokeControls()，导致 hideTimer 从没启动、控制层常驻不隐藏。
        // 进入播放态时统一启动一次隐藏计时，手动播放时重复 restart 也无副作用。

        onMediaStatusChanged: {
            if (mediaStatus === MediaPlayer.LoadedMedia) {
                var resumed = page.pendingSeek >= 0
                if (resumed) {
                    player.setPosition(page.pendingSeek)
                    page.pendingSeek = -1
                }
                page.recovering = false
                recoverGuardTimer.stop()
                stallWatchdog.stuckMs = 0
                stallWatchdog.lastPos = page.posMs
                stallWatchdog.stallLevel = 0
                var shouldPlay = Settings.autoPlay || page.posMs > 0 || resumed
                page.expectPlaying = shouldPlay
                if (shouldPlay)
                    player.play()
            } else if (mediaStatus === MediaPlayer.EndOfMedia) {
                page.onPlaybackEnded()
            }
        }

        onErrorOccurred: (error, errorString) => page.onPlayerStreamError("video", errorString)
    }

    // DASH 音频轨播放器：只出声不渲染画面，与主播放器共用倍速，
    // 位置靠 syncAudio() 漂移校正对齐
    MediaPlayer {
        id: audioPlayer
        audioOutput: AudioOutput { id: auxAudio; muted: !page.dashAudio }
        playbackRate: page.playbackRate

        onErrorOccurred: (error, errorString) => page.onPlayerStreamError("audio", errorString)
        onMediaStatusChanged: {
            // 初次装载（含续播/切集后）只按当前视频位置对齐一次；此处 seek 完成后
            // 会再触发一次 LoadedMedia，靠清掉 audioSeekPending 保证不会自我递归。
            if (mediaStatus === MediaPlayer.LoadedMedia && page.audioSeekPending) {
                page.audioSeekPending = false
                page.lastAudioSyncAt = Date.now()
                audioPlayer.setPosition(Math.max(0, player.position))
            }
        }
    }

    // 音频焦点 / 耳机断开：系统说「该让出去了」就暂停。
    // 蓝牙或有线耳机断开时（ACTION_AUDIO_BECOMING_NOISY）不暂停，声音会突然从
    // 外放响起来；别的应用要出声（来电、导航播报）时同理，抢不过就该让开。
    Connections {
        target: (typeof Audio !== "undefined") ? Audio : null

        function onInterrupted(reason) {
            page.expectPlaying = false
            if (player.playbackState === MediaPlayer.PlayingState) {
                player.pause()
                if (page.dashAudio)
                    audioPlayer.pause()
                page.controlsVisible = true
            }
            page.showToast(reason)
        }

        // 蓝牙音频设备接入/断开：重设 AudioOutput.device，让声音跟随新设备
        function onBtAudioChanged() {
            page.onAudioRouteChanged()
        }
    }

    // 官方历史 / 跨端续播进度同步：播放中每 15 秒上报一次（官方客户端同款节流）。
    // 未登录时 C++ 侧静默跳过，本地历史不受影响。
    Timer {
        interval: 15000
        repeat: true
        running: player.playbackState === MediaPlayer.PlayingState && page.reportAid > 0
        onTriggered: Bili.reportProgress(page.reportAid, page.reportCid,
                                         Math.floor(page.posMs / 1000),
                                         Math.round(page.durMs / 1000),
                                         page.reportStartTs, 0)
    }

    // 手动暂停时补报一次进度。换片的 stop 不在这里报——那由 playPage 用
    // reportAid/reportCid 补报，避免拿新视频的 cid 配旧进度。
    Connections {
        target: player

        function onPlaybackStateChanged() {
            if (player.playbackState !== MediaPlayer.PausedState || page.reportAid <= 0)
                return
            // 暂停时同时落盘本地续播进度
            page.saveProgress()
            if (page.posMs > 5000)
                Bili.reportProgress(page.reportAid, page.reportCid,
                                    Math.floor(page.posMs / 1000),
                                    Math.round(page.durMs / 1000),
                                    page.reportStartTs, 2)
        }
    }

    // 旋转、进出全屏会让挖孔位置整个变（竖屏在顶部 ↔ 横屏在左右），
    // 系统不会通知 Qt，转完等一下再读一次 WindowInsets
    Timer {
        id: insetsTimer
        // 转屏动画 + Qt 重排需要时间，350ms 太早读到的还是旧方向的安全区
        interval: 600
        onTriggered: Platform.refreshInsets(page.Window.window)
    }

    // 窗口被系统/快捷键退出全屏（如 Esc、桌面窗口管理器）时同步页面状态，
    // 否则 playerFullscreen 仍为 true，标题栏与安全区会保持全屏布局。
    Connections {
        target: page.Window.window

        function onVisibilityChanged() {
            var w = page.Window.window
            if (!w || !page.fullscreen)
                return
            if (w.visibility === Window.Windowed || w.visibility === Window.Maximized) {
                page.fullscreen = false
                page.fullscreenToggled(false)
            }
        }
    }

    Connections {
        target: Bili

        function onVideoReady(data) {
            if (data.bvid !== page.bvid)
                return
            // 切相关推荐会复用同一个视频页：先把旧视频的进度落盘，再替换成新详情
            page.saveProgress()
            page.reportAid = 0
            page.reportCid = 0
            // 恢复上次看到的分P和进度（重启后续播 / 合集剧集续播）
            var prog = Settings.playbackProgress(data.bvid)
            // 合集：当前进的这一集没有进度，但同一合集里最近看过别的剧集 → 直接切到那一集续播
            if ((!prog || !(Number(prog.posMs) > 0))
                    && data.season && Number(data.season.id) > 0
                    && data.season.episodes && data.season.episodes.length > 0) {
                var sp = Settings.seasonProgress(Number(data.season.id))
                if (sp && sp.bvid && String(sp.bvid) !== String(data.bvid)
                        && Number(sp.posMs) > 0) {
                    var inSeason = false
                    for (var s = 0; s < data.season.episodes.length; s++) {
                        if (String(data.season.episodes[s].bvid) === String(sp.bvid)) {
                            inSeason = true
                            break
                        }
                    }
                    if (inSeason) {
                        console.log("[resume] 合集续播 " + data.bvid + " -> " + sp.bvid)
                        page.showToast(qsTr("续播合集：%1").arg(sp.title || sp.seasonTitle || ""))
                        page.bvid = String(sp.bvid)
                        return
                    }
                }
            }
            page.info = data
            page.pages = data.pages || []
            // 本地星标与云端收藏都算已收藏：从收藏列表点进来的视频不会再显示「收藏」
            page.favorite = Settings.isFavorite(data.bvid) || Bili.isFavoriteVideo(data.bvid)
            // 异步查询该视频在哪些云端收藏夹里，让按钮与弹窗勾选态反映真实收藏状态
            Bili.loadVideoFavoriteState(data.bvid, data.aid)
            Settings.addHistory({
                bvid: data.bvid,
                title: data.title,
                cover: data.cover,
                up: data.ownerName,
                play: data.view,
                duration: data.duration
            })
            page.commentPage = 1
            Bili.loadComments(data.aid, 1, 2)
            // 赞 / 币 / 关注状态跟着视频走，未登录时这个调用只清状态不发请求
            Bili.loadInteraction(data.bvid, data.ownerMid || 0)
            var startIndex = 0
            var startPos = 0
            if (prog && prog.posMs !== undefined && Number(prog.posMs) > 0) {
                startPos = Number(prog.posMs)
                var foundByCid = false
                var progCid = prog.cid !== undefined ? String(prog.cid) : ""
                if (progCid !== "" && progCid !== "0") {
                    for (var i = 0; i < page.pages.length; i++) {
                        if (String(page.pages[i].cid) === progCid) {
                            startIndex = i
                            foundByCid = true
                            break
                        }
                    }
                }
                if (!foundByCid && prog.pageIndex !== undefined && page.pages.length > 0) {
                    startIndex = Math.max(0, Math.min(page.pages.length - 1,
                                                     Number(prog.pageIndex) || 0))
                }
            }
            // 恢复这一集单独记住的倍速；没单独设过就用设置页的默认倍速
            var resumeCid = (prog && prog.cid !== undefined) ? (Number(prog.cid) || 0) : 0
            if (resumeCid <= 0 && page.pages.length > startIndex)
                resumeCid = Number(page.pages[startIndex].cid) || 0
            page.playbackRate = Settings.videoPlaybackRate(data.bvid, resumeCid,
                                                           Settings.playbackRate)
            page.playPage(startIndex, startPos, true)
            page.syncTray()
            page.syncMediaSession()
        }

        function onVideoFavoriteStateChanged() {
            if (!page.info || page.info.bvid !== Bili.favoriteStatusBvid)
                return
            page.favorite = Settings.isFavorite(page.info.bvid)
                            || Bili.videoFavoriteFids.length > 0
                            || Bili.isFavoriteVideo(page.info.bvid)
            favDialog.syncChecks()
        }

        // 收藏按钮：已收藏 → 直接取消收藏；未收藏 → 弹出收藏夹分类勾选
        function toggleFavoriteAction() {
            if (!Account.loggedIn) {
                page.showToast(qsTr("请先登录"))
                return
            }
            if (Bili.favoriteActionBusy || page.favSubmitting)
                return
            var fids = Bili.videoFavoriteFids.slice()
            if (fids.length > 0) {
                page.favSubmitting = true
                Bili.updateVideoFavorite(Number(page.info.aid), [], fids)
                return
            }
            var bvid = page.info ? page.info.bvid : ""
            if (bvid.length > 0 && Settings.isFavorite(bvid)) {
                // 仅剩本机星标（云端已不在收藏夹），直接清掉星标
                Settings.toggleFavorite({
                    bvid: bvid,
                    title: page.info.title,
                    cover: page.info.cover,
                    up: page.info.ownerName,
                    play: page.info.view,
                    duration: page.info.duration
                })
                page.favorite = false
                page.showToast(qsTr("已取消收藏"))
                return
            }
            favDialog.openForVideo()
        }

        function onFavoriteActionFinished(ok, message) {
            page.favSubmitting = false
            if (!ok) {
                page.showToast(String(message || "").length > 0
                               ? qsTr("收藏操作失败：%1").arg(message)
                               : qsTr("收藏操作失败"))
                return
            }
            // 本地星标与云端最终勾选态对齐，避免「我的」页和详情页状态打架
            var bvid = page.info ? page.info.bvid : ""
            if (bvid.length > 0) {
                var faved = Bili.videoFavoriteFids.length > 0
                var localFav = Settings.isFavorite(bvid)
                if (faved !== localFav) {
                    Settings.toggleFavorite({
                        bvid: bvid,
                        title: page.info.title,
                        cover: page.info.cover,
                        up: page.info.ownerName,
                        play: page.info.view,
                        duration: page.info.duration
                    })
                }
                page.favorite = faved || Bili.isFavoriteVideo(bvid)
            }
            favDialog.close()
            page.showToast(page.favorite ? qsTr("已加入收藏") : qsTr("已取消收藏"))
        }

        function onPlayResolved(result) {
            if (result.bvid && result.bvid !== page.bvid)
                return
            if (result.cid !== undefined && page.currentPage
                    && Number(result.cid) !== Number(page.currentPage.cid))
                return
            var qn = result.qn
            var name = ""
            var list = result.qualities || []
            for (var i = 0; i < list.length; i++) {
                if (list[i].qn === qn)
                    name = list[i].name
            }
            if (name !== "")
                page.qualityName = name
            page.currentQn = qn
            if (page.posMs > 2000)
                page.pendingSeek = page.posMs

            // DASH：视频轨静音渲染 + 音频轨单独播；单文件：一条流带音轨
            const hasAudio = result.audioUrl !== undefined
                    && String(result.audioUrl || "").length > 0
            // 先停旧音轨并清空 source，再切 dashAudio（解除主输出静音）并挂新音轨，
            // 避免旧音轨 sink 尚未异步停止时与新单文件流短暂重叠
            audioPlayer.stop()
            audioPlayer.source = ""
            page.dashAudio = hasAudio
            page.audioSeekPending = hasAudio
            if (hasAudio)
                audioPlayer.source = String(result.audioUrl)
            // 是否起播由 onMediaStatusChanged 依据 Settings.autoPlay 决定；
            // 这里无条件 play() 会让「进入视频自动播放」开关形同虚设。
            if (page.recovering)
                recoverGuardTimer.restart()
            player.source = result.url
        }

        function onCastUrlResolved(url) {
            // 局域网地址拿到后才推给电视，没连设备就别白取流
            if (!Cast.connected) {
                page.showToast(qsTr("请先选择投屏设备"))
                return
            }
            var title = page.info && page.info.title ? page.info.title : ""
            Cast.cast(url, title)
        }

        function onDanmakuReady(cid, items) {
            if (page.currentPage && Number(cid) !== Number(page.currentPage.cid))
                return
            page.danmakuItems = items
        }

        function onErrorOccurred(message) {
            // 自动恢复与退避重试期间，网络错误只记日志不反复弹错误 toast，
            // 避免断网几十秒内每 3 秒弹一次报错遮挡画面（恢复 toast 已单独提示）。
            if (page.expectPlaying && page.localFile === ""
                    && (page.recovering || recoverRetryTimer.running)) {
                console.warn("[player] 恢复期间取流报错（继续自动重试）：" + message)
                return
            }
            page.showToast(message)
        }
        function onPlayFailed(message) {
            if (page.localFile !== "")
                return
            console.warn("[player] resolvePlay 失败：" + message
                         + " expect=" + page.expectPlaying + " recovering=" + page.recovering)
            // 取流失败原实现只弹 toast 就停在原地；用户期望播放时自动退避重试
            if (!page.expectPlaying && !page.recovering)
                return
            page.recovering = false
            recoverGuardTimer.stop()
            page.schedulePlayUrlRetry()
        }
    }

    Connections {
        target: Cast
        function onErrorOccurred(message) {
            page.showToast(message)
        }
    }

    function playPage(index, startPos, skipSave) {
        if (!pages || index < 0 || index >= pages.length)
            return
        // 手动切分P / 换片前先落盘当前集的进度（从 videoReady 进来时调用方已保存过）
        if (!skipSave && page.reportAid > 0)
            page.saveProgress()
        // 换分P/换片前把当前进度补报一次官方历史。这里必须用 reportAid/reportCid：
        // 自动连播时 videoReady 已经把 info/pages 换成新视频，用实时值会错报。
        if (!page.reportEnded && page.reportAid > 0 && page.reportCid > 0 && posMs > 5000)
            Bili.reportProgress(page.reportAid, page.reportCid,
                                Math.floor(posMs / 1000),
                                Math.round(durMs / 1000),
                                page.reportStartTs, 0)
        pageIndex = index
        page.reportAid = page.info.aid
        page.reportCid = pages[index].cid
        page.reportStartTs = Math.floor(Date.now() / 1000)
        page.reportEnded = false
        var resumeMs = Number(startPos || 0)
        posMs = resumeMs > 0 ? resumeMs : 0
        durMs = 0
        pendingSeek = resumeMs > 0 ? resumeMs : -1
        page.recovering = false
        recoverGuardTimer.stop()
        page.recoverAttempts = 0
        page.expectPlaying = (Settings.autoPlay || resumeMs > 0)
        danmakuItems = []
        audioPlayer.stop()
        audioPlayer.source = ""
        player.stop()
        dashAudio = false
        if (resumeMs > 1000)
            page.showToast(qsTr("已续播至 %1").arg(page.formatMs(resumeMs)))
        // 已缓存视频：直接播本地文件（离线可用），网络详情仍照常加载
        if (page.localFile !== "") {
            page.qualityName = qsTr("本地")
            player.source = page.localFile
            page.expectPlaying = true
            player.play()
            return
        }
        Bili.resolvePlay(page.bvid, pages[index].cid, Settings.quality)
        if (Settings.danmakuEnabled)
            Bili.loadDanmaku(pages[index].cid)
    }

    function formatMs(ms) {
        var total = Math.floor(Math.max(0, ms) / 1000)
        var h = Math.floor(total / 3600)
        var m = Math.floor((total % 3600) / 60)
        var s = total % 60
        function pad(n) { return (n < 10 ? "0" : "") + n }
        return h > 0 ? (h + ":" + pad(m) + ":" + pad(s)) : (pad(m) + ":" + pad(s))
    }

    // 把当前播放位置写入本地进度（每 15 秒、暂停、切集、退出页面时调用）
    function saveProgress() {
        if (page.reportAid <= 0 || page.reportEnded)
            return
        if (!page.info || !page.info.bvid || !page.pages || page.pages.length === 0)
            return
        if (page.posMs < 1000 || page.durMs <= 0)
            return
        var cur = page.currentPage
        if (!cur)
            return
        var bvid = String(page.info.bvid)
        var cid = Number(cur.cid)
        // 接近片尾按看完处理：清掉续播点，下次从头开始
        if (page.posMs >= page.durMs - 3000 || page.posMs >= page.durMs * 0.98) {
            Settings.clearPlaybackProgress(bvid, cid)
            return
        }
        var seasonId = (page.info.season && page.info.season.id)
                       ? Number(page.info.season.id) : 0
        Settings.savePlaybackProgress({
            bvid: bvid,
            cid: cid,
            pageIndex: page.pageIndex,
            posMs: Math.floor(page.posMs),
            durMs: Math.floor(page.durMs),
            title: page.info.title || "",
            cover: page.info.cover || "",
            up: page.info.ownerName || "",
            duration: page.info.duration || "",
            part: cur.part || "",
            seasonId: seasonId,
            seasonTitle: seasonId > 0 ? (page.info.season.title || "") : ""
        })
    }

    function onPlaybackEnded() {
        page.expectPlaying = false
        // 先按「已看完」上报当前这一集（官方 progress=-1），再决定下一集。
        // EndOfMedia 之后 posMs 可能已被重置，用 durMs 作为进度更稳。
        reportFinished()
        // 播放模式：0=顺序 / 1=单集循环 / 2=列表循环（EndOfMedia 时已停，重播要显式拉起）
        if (Settings.playMode === 1) {
            replayCurrent()
            return
        }
        if (pages && pages.length > 0) {
            if (pageIndex + 1 < pages.length) {
                playPage(pageIndex + 1)
            } else if (Settings.playMode === 2) {
                playPage(0)   // 列表循环：最后一P播完回到P1（单P视频即重播本集）
            } else if (autoPlayNextRelated()) {
                // 顺序模式：分P播完自动连播相关推荐（系列剧常是独立 bvid 的一串）
            } else {
                // EndOfMedia 时 playbackState 已是 StoppedState，联动分支会停音频，
                // 这里再显式停一次兜底（音频轨偶尔比视频轨长一两秒）
                audioPlayer.stop()
                controlsVisible = true
            }
        } else if (autoPlayNextRelated()) {
            // 单P视频播完同样走连播
        } else {
            audioPlayer.stop()
            controlsVisible = true
        }
    }

    // 播放结束上报：进度直接取总时长，C++ 侧会转成官方的 progress=-1。
    function reportFinished() {
        if (page.reportEnded || page.reportAid <= 0 || page.reportCid <= 0)
            return
        var durSec = Math.round(durMs / 1000)
        if (durSec <= 0)
            durSec = durationSeconds()
        Bili.reportProgress(page.reportAid, page.reportCid, durSec, durSec,
                            page.reportStartTs, 4)
        page.reportEnded = true
        // 看完这一集就把它的续播点清掉
        if (page.info && page.info.bvid)
            Settings.clearPlaybackProgress(String(page.info.bvid), page.reportCid)
        posMs = 0   // 防止随后的 playPage 再补报一次
    }

    // info.duration 是「mm:ss / h:mm:ss」的展示串，播放器还没给出 durMs 时兜底用
    function durationSeconds() {
        var text = String(page.info.duration || "")
        var parts = text.split(":")
        if (parts.length === 3)
            return (+parts[0]) * 3600 + (+parts[1]) * 60 + (+parts[2])
        if (parts.length === 2)
            return (+parts[0]) * 60 + (+parts[1])
        return 0
    }

    // 顺序模式的自动连播：取相关推荐第一条接着播（切换走 page.bvid 赋值，
    // 会触发 loadVideo → videoReady → playPage(0) 的完整换片流程）。返回是否成功发起。
    function autoPlayNextRelated() {
        if (Settings.playMode !== 0 || Settings.autoPlay === false)
            return false
        if (!Bili.related || Bili.related.count <= 0)
            return false
        var next = Bili.related.get(0)
        if (!next || !next.bvid || next.bvid === page.bvid)
            return false
        showToast(qsTr("自动连播：%1").arg(next.title || ""))
        page.bvid = next.bvid
        return true
    }

    // 单集循环：视频/音频两条轨都从 0 重播（EndOfMedia 下 play() 本身会重头，
    // 但音频轨要显式对齐，避免偶尔从中间接着响）
    function replayCurrent() {
        page.expectPlaying = true
        player.setPosition(0)
        player.play()
        posMs = 0
        page.reportStartTs = Math.floor(Date.now() / 1000)
        page.reportEnded = false
        if (dashAudio && audioPlayer.source.toString() !== "") {
            audioPlayer.setPosition(0)
            audioPlayer.play()
        }
    }

    // 循环切换播放模式：顺序 → 单集循环 → 列表循环 → 顺序
    function cyclePlayMode() {
        var modes = [0, 1, 2]
        var names = [qsTr("顺序播放"), qsTr("单集循环"), qsTr("列表循环")]
        Settings.playMode = (Settings.playMode + 1) % 3
        showToast(names[Settings.playMode])
    }

    function togglePlay() {
        if (player.playbackState === MediaPlayer.PlayingState) {
            page.expectPlaying = false
            player.pause()
            if (dashAudio)
                audioPlayer.pause()
        } else {
            page.expectPlaying = true
            player.play()
            if (dashAudio)
                audioPlayer.play()
        }
        pokeControls()
    }

    // 音画同步：DASH 分离播放时音频轨可能漂移（网络抖动 / 各自缓冲）。
    // 只在音频未在缓冲时纠偏，且带 2s 冷却，绝不对仍在 BufferingMedia 的音轨反复 seek。
    function syncAudio() {
        if (!dashAudio || audioPlayer.source.toString() === "")
            return
        if (player.playbackState !== MediaPlayer.PlayingState)
            return
        if (audioPlayer.mediaStatus === MediaPlayer.LoadingMedia
                || audioPlayer.mediaStatus === MediaPlayer.BufferingMedia
                || audioPlayer.mediaStatus === MediaPlayer.StalledMedia)
            return
        if (audioPlayer.mediaStatus !== MediaPlayer.LoadedMedia) {
            if (audioPlayer.mediaStatus === MediaPlayer.InvalidMedia) {
                page.onPlayerStreamError("audio-invalid", "DASH 音轨进入 InvalidMedia")
                return
            }
            return
        }
        if (audioPlayer.playbackState !== MediaPlayer.PlayingState) {
            // 音频轨掉队未启动：对齐位置并重新拉起，而不是只 setPosition 等下一轮
            // 音轨短暂停顿时加冷却重启，避免每次位置回调（近每帧）反复 play()
            const nowMs = Date.now()
            if (nowMs - lastAudioPlayAttemptAt >= 2000) {
                lastAudioPlayAttemptAt = nowMs
                audioPlayer.setPosition(Math.max(0, player.position))
                audioPlayer.play()
            }
            return
        }
        if (Math.abs(audioPlayer.position - player.position) <= 350)
            return
        var now = Date.now()
        if (now - lastAudioSyncAt < 2000)
            return
        lastAudioSyncAt = now
        audioPlayer.setPosition(Math.max(0, player.position))
    }

    // 蓝牙音频输出变化：Android 不会把已建立的输出重路由到新设备。
    // 等系统默认设备稳定后重设 AudioOutput.device，Qt 会释放旧 sink 并按新
    // 设备重建，播放继续，不需要重开播放流（DASH 的独立音频轨同样适用）。
    function onAudioRouteChanged() {
        audioRouteTimer.ticks = 0
        audioRouteTimer.restart()
    }

    function applyAudioRoute() {
        var dev = mediaDevices.defaultAudioOutput
        if (!dev)
            return
        var changed = false
        if (mainAudio.device.id !== dev.id) {
            mainAudio.device = dev
            changed = true
        }
        if (auxAudio.device.id !== dev.id) {
            auxAudio.device = dev
            changed = true
        }
        if (!changed || player.playbackState !== MediaPlayer.PlayingState)
            return
        var on = (typeof Audio !== "undefined") && Audio.btAudioOn
        showToast(on ? qsTr("已切换到蓝牙耳机播放")
                     : qsTr("蓝牙已断开，已切回手机外放"))
    }

    function seekTo(ms) {
        player.setPosition(Math.max(0, ms))
        posMs = Math.max(0, ms)
        if (dashAudio)
            audioPlayer.setPosition(Math.max(0, ms))
        page.syncMediaSession()
        pokeControls()
    }

    function toggleFullscreen() {
        fullscreen = !fullscreen
        controlsVisible = true
        // 进真正的系统全屏：不然安卓的状态栏（时间/电量）一直占着顶上，
        // 看起来就是「横屏全屏了还显示顶部的信息栏」
        var win = page.Window.window
        if (win) {
            if (fullscreen) {
                // 记住进全屏前的窗口状态：从最大化进来的，退出时要还原成最大化，
                // 否则用户看到的就是「退个全屏窗口反而变小了」。
                wasMaximized = win.visibility === Window.Maximized
                win.showFullScreen()
            } else if (wasMaximized) {
                win.showMaximized()
            } else {
                win.showNormal()
            }
        }
        // Android 上 contentOrientation 只是建议方向，关闭自动旋转的手机点了
        // 全屏仍只竖屏铺满；必须由 Activity.setRequestedOrientation 真正转横屏。
        // 不要再写 contentOrientation：Qt 会据此另发一次方向请求，与 Java 侧
        // 的 SENSOR_LANDSCAPE / LANDSCAPE 兜底打架，部分 ROM 上反而转不成横屏。
        if (typeof Platform !== "undefined")
            Platform.setVideoOrientation(fullscreen)
        // 转屏后挖孔从顶部挪到左右（或反过来），重新读一次安全区
        insetsTimer.restart()
        fullscreenToggled(fullscreen)
        pokeControls()
    }

    // 后台播放：托盘菜单「播放 / 暂停」与最小化自动暂停都走这两个入口，
    // 名字与 Main.qml 里的动态调用（typeof item.togglePlayback === "function"）对应。
    function togglePlayback() {
        togglePlay()
        syncTray()
    }

    function pausePlayback() {
        page.expectPlaying = false
        if (player.playbackState === MediaPlayer.PlayingState) {
            player.pause()
            if (dashAudio)
                audioPlayer.pause()
            controlsVisible = true
        }
        syncTray()
    }

    // 系统媒体命令（灵动岛/通知/耳机）用的入口：确保是「播放」而不是切换
    function isPlaying() { return player.playbackState === MediaPlayer.PlayingState }
    function playIfPaused() {
        if (!isPlaying()) {
            togglePlay()
            syncTray()
        }
    }
    function nextPlayback() {
        if (pages && pages.length > 1)
            playPage((pageIndex + 1) % pages.length)
    }
    function prevPlayback() {
        if (pages && pages.length > 1)
            playPage((pageIndex - 1 + pages.length) % pages.length)
    }

    // 把「在放什么 / 放没放」推给系统托盘：窗口藏进托盘后这是唯一的状态提示
    function syncTray() {
        if (typeof Tray === "undefined")
            return
        Tray.setNowPlaying(page.info.title || "", player.playbackState === MediaPlayer.PlayingState)
    }

    // 灵动岛：把播放状态推给系统 MediaSession，ROM 会把媒体通知渲染成顶部挖孔区胶囊。
    // 副标题用 UP 主名（info.ownerName），与 B 站官方 App 的媒体卡片一致。
    function syncMediaSession() {
        if (typeof MediaSession === "undefined" || !MediaSession.supported)
            return
        const playing = player.playbackState === MediaPlayer.PlayingState
        MediaSession.update(page.info.title || qsTr("正在播放"),
                            page.info.ownerName || "",
                            page.info.cover || "",
                            page.durMs, page.posMs, playing,
                            page.bvid, page.playbackRate)
    }

    // 前台播放时保持屏幕常亮。这里只上报「视频页可见且在播」；应用切到后台时
    // C++ 会根据 applicationState 自动撤掉常亮，后台听歌不会白亮屏。
    function syncKeepScreenOn() {
        if (typeof Platform !== "undefined")
            Platform.setKeepScreenOn(page.visible
                                     && player.playbackState === MediaPlayer.PlayingState)
    }
    onVisibleChanged: syncKeepScreenOn()

    // 播放中定时刷进度：系统 PlaybackState 会按 speed 自行插值，5 秒矫正一次即可；
    // 切后台/锁屏后停掉定时器，播放/暂停/seek 等状态变化仍会立即同步。
    readonly property bool windowActive: Window.window ? Window.window.active : true
    onWindowActiveChanged: if (windowActive && player.playbackState === MediaPlayer.PlayingState)
                               page.syncMediaSession()

    Timer {
        id: mediaSessionTimer
        interval: 5000
        repeat: true
        running: (typeof MediaSession !== "undefined") && MediaSession.supported
                 && page.visible && page.windowActive
                 && (player.playbackState === MediaPlayer.PlayingState)
        onTriggered: page.syncMediaSession()
    }

    Component.onDestruction: {
        // 退出页面 / 关窗口前先把当前进度落盘，下次进来接着播
        if (typeof page.saveProgress === "function" && page.pages && page.pages.length > 0)
            page.saveProgress()
        // 页面退出时如果还停在系统全屏（直接关窗口 / 进程收尾前的兜底），
        // 把窗口拉回普通态并通知外层复位 playerFullscreen，否则窗口会留在
        // 全屏、自绘标题栏却不显示，既拖不动也关不掉。
        var win = page.Window.window
        if (win && win.visibility === Window.FullScreen) {
            if (page.wasMaximized)
                win.showMaximized()
            else
                win.showNormal()
        }
        // 页面销毁时播放器不会稳定地再触发一次 playbackStateChanged，
        // 这里显式停播并释放音频焦点，避免离开视频页后仍占着焦点/保持播放态。
        if (typeof Audio !== "undefined")
            Audio.setPlaying(false)
        player.stop()
        audioPlayer.stop()
        fullscreenToggled(false)
        if (typeof Tray !== "undefined")
            Tray.setNowPlaying("", false)
        if (typeof MediaSession !== "undefined")
            MediaSession.hide()
        if (typeof Platform !== "undefined") {
            Platform.setKeepScreenOn(false)
            // 全屏中直接退出页面（返回/切标签）时把 Activity 方向复位，否则会留在横屏
            Platform.setVideoOrientation(false)
        }
    }

    function pokeControls() {
        controlsVisible = true
        hideTimer.restart()
    }

    // 全屏返回键：选集抽屉打开时先收起抽屉，不直接退出全屏
    function handleBackKey() {
        if (episodeDrawer.opened) {
            episodeDrawer.close()
            return true
        }
        return false
    }

    function showToast(message) {
        toast.text = message
        toast.opacity = 1
        toastTimer.restart()
    }

    // 打开播放设置面板（官方同款：弹幕、倍速、循环模式、清晰度都收在这里）
    function openPlayerSettings() {
        controlsVisible = true
        playerSettingsPopup.open()
    }

    // 视觉回归（--popup speed|quality）：打开指定弹窗，配合 --shot 截图
    function debugPopup(name) {
        controlsVisible = true
        pokeControls()
        if (name === "speed")
            speedPopup.open()
        else if (name === "quality")
            qualityPopup.open()
    }

    // 循环切换播放倍速：1 → 1.25 → 1.5 → 2 → 0.75 → 1（只作用于当前视频）
    function cyclePlaybackRate() {
        var steps = [1.0, 1.25, 1.5, 2.0, 0.75]
        var i = steps.indexOf(page.playbackRate)
        setPlaybackRate(steps[(i + 1) % steps.length])
    }

    function setPlaybackRate(rate) {
        page.playbackRate = rate
        if (page.info && page.info.bvid && page.currentPage)
            Settings.setVideoPlaybackRate(String(page.info.bvid),
                                          Number(page.currentPage.cid), rate)
        showToast(rate === 1.0 ? qsTr("恢复正常速度") : qsTr("%1 倍速").arg(rate))
    }

    // 每隔 15 秒把当前播放位置落盘；暂停 / 切集 / 退出页面时另有一趟。
    // 不再 5 秒一写，减少 QSettings 序列化与磁盘刷写。
    Timer {
        id: progressSaveTimer
        interval: 15000
        repeat: true
        running: player.playbackState === MediaPlayer.PlayingState
        onTriggered: page.saveProgress()
    }

    Timer {
        id: hideTimer
        interval: 3800
        onTriggered: {
            if (player.playbackState === MediaPlayer.PlayingState && !seekDragging
                    && !page.swipeActive && !episodeDrawer.opened)
                page.controlsVisible = false
        }
    }

    Timer {
        id: toastTimer
        interval: 2200
        onTriggered: toast.opacity = 0
    }

    property bool seekDragging: false

    Rectangle {
        anchors.fill: parent
        color: Theme.bg
    }

    // 宽屏时左半屏做影院底色，右半屏保持浅色信息面板
    Rectangle {
        visible: page.wide || page.fullscreen
        x: 0
        y: 0
        width: page.fullscreen ? page.width : page.playerWidth
        height: page.height
        color: "#0B0B10"
    }

    // ---------------- 播放区 ----------------
    Item {
        id: playerShell
        // 非全屏：视频从顶部信息栏（状态栏）下方开始，顶部留出干净的信息栏；
        // 全屏：铺到窗口最顶沉浸播放。页面 immersive 已让 topPadding=0，
        // 这里只让一层，不会出现 v1.3.15「双重下移整页太靠下」的问题。
        x: 0
        y: page.wide ? Math.round((page.height - page.playerHeight) / 2)
                     : (page.fullscreen ? 0 : Platform.statusBarTop)
        width: page.playerWidth
        height: page.playerHeight

        Rectangle {
            anchors.fill: parent
            color: "#000000"
        }

        VideoOutput {
            id: videoOut
            anchors.fill: parent
            fillMode: VideoOutput.PreserveAspectFit
        }

        CompDanmaku {
            anchors.fill: parent
            anchors.topMargin: Theme.px(page.fullscreen ? 44 : 26)
            anchors.bottomMargin: Theme.px(54)
            items: page.danmakuItems
            positionMs: page.posMs
            playing: player.playbackState === MediaPlayer.PlayingState
            active: Settings.danmakuEnabled && page.danmakuItems.length > 0
            textOpacity: Settings.danmakuOpacity
            fontSize: Theme.px(Settings.danmakuFontSize)
        }

        // 点击切换控制层 / 双击切全屏 / 左右滑动调节进度（官方同款手势）
        MouseArea {
            id: playerGesture
            anchors.fill: parent
            // 全屏且控制层已淡出时把鼠标指针藏起来，否则画面上永远悬着一个箭头
            cursorShape: (page.fullscreen && !page.controlsVisible) ? Qt.BlankCursor
                                                                   : Qt.ArrowCursor
            property real startX: 0
            property real startY: 0
            property real seekStartMs: 0
            property real seekTargetMs: 0
            property bool swiping: false
            property bool moved: false

            onPressed: (mouse) => {
                startX = mouse.x
                startY = mouse.y
                seekStartMs = player.position
                seekTargetMs = seekStartMs
                swiping = false
                moved = false
            }

            onPositionChanged: (mouse) => {
                // Qt 6 的 touch move 事件里 mouse.pressed 是 undefined，
                // 必须用 MouseArea.pressed 判断手指是否仍按着，否则滑动永远识别不了。
                if (!playerGesture.pressed || page.durMs <= 0)
                    return
                var dx = mouse.x - startX
                var dy = mouse.y - startY
                if (!swiping) {
                    // 明确是横向滑动才识别为进度手势，避免误伤上下滑动/点击
                    if (Math.abs(dx) > Theme.px(20)
                            && Math.abs(dx) > Math.abs(dy) * 1.4) {
                        swiping = true
                        moved = true
                        seekTargetMs = seekStartMs
                        page.swipePreviewMs = seekStartMs
                        page.swipeActive = true
                    } else if (Math.abs(dy) > Theme.px(20)) {
                        moved = true
                        return
                    } else {
                        return
                    }
                }
                // 滑过整个播放区宽度 ≈ 快进/快退半个视频，手感与官方接近
                var deltaMs = dx / Math.max(1, width) * page.durMs * 0.5
                seekTargetMs = Math.max(0, Math.min(page.durMs, seekStartMs + deltaMs))
                page.swipePreviewMs = seekTargetMs
                page.swipeForward = dx >= 0
            }

            onReleased: (mouse) => {
                if (swiping) {
                    page.seekTo(seekTargetMs)
                    page.swipeActive = false
                }
                swiping = false
            }

            onCanceled: {
                swiping = false
                page.swipeActive = false
            }

            onClicked: {
                // 拖动结束如果引擎仍补发 clicked，不要误切换控制层
                if (moved) {
                    moved = false
                    return
                }
                page.controlsVisible = !page.controlsVisible
                if (page.controlsVisible)
                    page.pokeControls()
            }

            onDoubleClicked: page.toggleFullscreen()
        }

        // 播放设置入口：常驻右上角，不随控制层淡出。官方同款把弹幕开关收进设置面板，
        // 面板里同时能调弹幕样式、倍速、循环模式和清晰度。
        Rectangle {
            id: playerSettingsButton
            anchors.top: parent.top
            anchors.right: parent.right
            // 全屏时让开挖孔（横屏挖孔可能在右上角）；非全屏时壳已下移状态栏高度
            anchors.topMargin: Theme.px(12) + (page.fullscreen ? Platform.cutoutTop : 0)
            anchors.rightMargin: Theme.px(12) + (page.fullscreen ? Platform.cutoutRight : 0)
            width: Theme.px(34)
            height: Theme.px(34)
            radius: Theme.px(9)
            color: "#66000000"
            border.width: 1
            border.color: playerSettingsPopup.opened ? Theme.pink : "#55FFFFFF"

            Glyph {
                anchors.centerIn: parent
                source: "assets/ic_setting.svg"
                size: Theme.px(18)
                color: "white"
            }

            MouseArea {
                anchors.fill: parent
                onClicked: page.openPlayerSettings()
            }
        }

        // 全屏右上角系统时钟：画面盖住状态栏后就看不到时间了，常驻补一个
        // （播放设置按钮左侧；非全屏时状态栏本来就有时钟，不显示）。不随控制层淡出。
        Text {
            id: fullscreenClock
            visible: page.fullscreen
            anchors.top: parent.top
            anchors.right: parent.right
            anchors.topMargin: Theme.px(12) + (page.fullscreen ? Platform.cutoutTop : 0)
            anchors.rightMargin: Theme.px(12) + (page.fullscreen ? Platform.cutoutRight : 0)
                + Theme.px(42)
            height: Theme.px(34)
            verticalAlignment: Text.AlignVCenter
            text: Qt.formatDateTime(clockNow, "hh:mm")
            color: "#E6FFFFFF"
            // 白字在任何亮度的画面上都可见：黑色描边（与弹幕文字同款处理）
            style: Text.Outline
            styleColor: "#99000000"
            font.pixelSize: Theme.px(12)

            property date clockNow: new Date()
            Timer {
                interval: 15000
                repeat: true
                // running 随全屏翻转：进入全屏立即刷新一次（否则显示的是
                // 页面创建时刻的旧时间），之后每 15s 跟进；后台/失焦时不空转
                running: page.fullscreen && page.visible && page.windowActive
                triggeredOnStart: true
                onTriggered: fullscreenClock.clockNow = new Date()
            }
        }

        // 未开始播放时的提示
        CompLoading {
            anchors.centerIn: parent
            running: Bili.playLoading
            visible: player.playbackState !== MediaPlayer.PlayingState && Bili.playLoading
            text: qsTr("正在解析视频流")
        }

        CompPlayerBar {
            anchors.fill: parent
            playing: player.playbackState === MediaPlayer.PlayingState
            posMs: page.posMs
            durMs: page.durMs
            playMode: Settings.playMode
            fullscreen: page.fullscreen
            title: page.wide || page.fullscreen ? (page.info.title || "") : ""
            qualityName: page.qualityName
            playbackRate: page.playbackRate
            casting: Cast.connected
            controlsVisible: page.controlsVisible
            showQuality: true
            showEpisodes: page.fullscreen && (page.pages.length > 1 || page.inSeason)
            // 全屏是沉浸式（系统栏被隐藏），此时只剩挖孔还在挡视线：
            // 顶部让开灵动岛、左右让开横屏挖孔、底部让开手势条。
            // 非全屏时壳已从状态栏下方开始（见 playerShell），不用再补。
            safeTop: page.fullscreen ? Platform.cutoutTop : 0
            safeBottom: page.fullscreen ? Platform.cutoutBottom : 0
            safeLeft: page.fullscreen ? Platform.cutoutLeft : 0
            safeRight: page.fullscreen ? Platform.cutoutRight : 0

            onTogglePlay: page.togglePlay()
            onSeekTo: (ms) => {
                page.seekDragging = true
                page.seekTo(ms)
                page.seekDragging = false
            }
            onSettingsClicked: page.openPlayerSettings()
            onSpeedClicked: speedPopup.open()
            onLoopClicked: page.cyclePlayMode()
            onQualityClicked: qualityPopup.open()
            onCastClicked: castPopup.openWith()
            onEpisodesClicked: episodeDrawer.openWith()
            onFullscreenClicked: page.toggleFullscreen()
            onBackClicked: {
                if (episodeDrawer.opened)
                    episodeDrawer.close()
                else
                    page.toggleFullscreen()
            }
        }

        // 全屏右侧滑出选集列表（官方同款）：分P / 合集剧集一键切播，
        // 外层 clip 保证滑入/滑出动画不会溢出播放区。
        Item {
            anchors.fill: parent
            clip: true
            z: 29

            Rectangle {
                id: episodeScrim
                anchors.fill: parent
                color: "#77000000"
                opacity: episodeDrawer.opened ? 1 : 0
                visible: opacity > 0.01
                Behavior on opacity { NumberAnimation { duration: 200 } }

                MouseArea { anchors.fill: parent; onClicked: episodeDrawer.close() }
            }

            Item {
                id: episodeDrawer
                property bool opened: false
                property int tab: 0   // 0=分P / 1=合集
                readonly property int drawerWidth: Math.min(Theme.px(340),
                                                            Math.max(Theme.px(240), playerShell.width * 0.46))
                readonly property bool hasPages: page.pages.length > 1
                readonly property bool hasSeason: page.inSeason
                readonly property var seasonEpisodes: (page.info && page.info.season && page.info.season.episodes)
                                                      ? page.info.season.episodes : []
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.topMargin: page.fullscreen ? Platform.cutoutTop : 0
                anchors.bottomMargin: page.fullscreen ? Platform.cutoutBottom : 0
                width: drawerWidth
                x: opened ? (playerShell.width - drawerWidth) : playerShell.width
                Behavior on x { NumberAnimation { duration: 220; easing.type: Easing.OutCubic } }

                function openWith() {
                    tab = (hasPages && hasSeason) ? 0 : (hasSeason ? 1 : 0)
                    opened = true
                    pokeControls()
                }
                function close() { opened = false }

                Connections {
                    target: page
                    function onFullscreenChanged() {
                        if (!page.fullscreen)
                            episodeDrawer.close()
                    }
                }

                Rectangle {
                    anchors.fill: parent
                    color: Theme.card
                    border.width: 1
                    border.color: Theme.line
                }

                Column {
                    anchors.fill: parent
                    spacing: 0

                    // 标题
                    Item {
                        width: parent.width
                        height: Theme.px(48)

                        Text {
                            anchors.left: parent.left
                            anchors.leftMargin: Theme.px(16)
                            anchors.verticalCenter: parent.verticalCenter
                            text: (episodeDrawer.hasPages && episodeDrawer.hasSeason)
                                  ? qsTr("选集")
                                  : (episodeDrawer.hasSeason
                                     ? qsTr("合集选集（%1）").arg(episodeDrawer.seasonEpisodes.length)
                                     : qsTr("选集（%1）").arg(page.pages.length))
                            color: Theme.text
                            font.pixelSize: Theme.px(14)
                            font.bold: true
                        }

                        Text {
                            anchors.right: parent.right
                            anchors.rightMargin: Theme.px(16)
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("关闭")
                            color: Theme.pink
                            font.pixelSize: Theme.px(12)

                            MouseArea {
                                anchors.fill: parent
                                anchors.margins: -Theme.px(8)
                                onClicked: episodeDrawer.close()
                            }
                        }

                        Rectangle {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            anchors.leftMargin: Theme.px(16)
                            anchors.rightMargin: Theme.px(16)
                            height: 1
                            color: Theme.line
                        }
                    }

                    // 分P / 合集切换（两者都有时才显示）
                    Item {
                        id: episodeTabRow
                        width: parent.width
                        height: (episodeDrawer.hasPages && episodeDrawer.hasSeason) ? Theme.px(38) : 0
                        visible: height > 0

                        Row {
                            anchors.fill: parent
                            anchors.leftMargin: Theme.px(16)
                            spacing: Theme.px(18)

                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("分P（%1）").arg(page.pages.length)
                                color: episodeDrawer.tab === 0 ? Theme.pink : Theme.sub
                                font.pixelSize: Theme.px(12)
                                font.bold: episodeDrawer.tab === 0
                                MouseArea {
                                    anchors.fill: parent
                                    anchors.margins: -Theme.px(6)
                                    onClicked: episodeDrawer.tab = 0
                                }
                            }
                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("合集（%1）").arg(episodeDrawer.seasonEpisodes.length)
                                color: episodeDrawer.tab === 1 ? Theme.pink : Theme.sub
                                font.pixelSize: Theme.px(12)
                                font.bold: episodeDrawer.tab === 1
                                MouseArea {
                                    anchors.fill: parent
                                    anchors.margins: -Theme.px(6)
                                    onClicked: episodeDrawer.tab = 1
                                }
                            }
                        }
                        Rectangle {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            height: 1
                            color: Theme.line
                        }
                    }

                    ListView {
                        id: episodeList
                        width: parent.width
                        height: Math.max(0, episodeDrawer.height - Theme.px(48)
                                         - episodeTabRow.height - Theme.px(50))
                        clip: true
                        model: (episodeDrawer.tab === 1 && episodeDrawer.hasSeason)
                               ? episodeDrawer.seasonEpisodes : page.pages

                        delegate: Rectangle {
                            width: episodeList.width
                            height: Theme.px(44)
                            color: episodeRowMouse.containsMouse ? Theme.bg : "transparent"

                            readonly property bool current: (episodeDrawer.tab === 1 && episodeDrawer.hasSeason)
                                ? (page.info && String(page.info.bvid) === String(modelData.bvid))
                                : (page.pageIndex === index)

                            Rectangle {
                                anchors.left: parent.left
                                anchors.top: parent.top
                                anchors.bottom: parent.bottom
                                width: Theme.px(3)
                                color: Theme.pink
                                visible: current
                            }

                            Text {
                                anchors.left: parent.left
                                anchors.leftMargin: Theme.px(14)
                                anchors.right: currentTag.visible ? currentTag.left : parent.right
                                anchors.rightMargin: Theme.px(8)
                                anchors.verticalCenter: parent.verticalCenter
                                text: (episodeDrawer.tab === 1 && episodeDrawer.hasSeason)
                                      ? ((index + 1) + ". " + (modelData.title || ""))
                                      : ("P" + modelData.index + "  " + (modelData.part || ""))
                                color: current ? Theme.pink : Theme.text
                                font.pixelSize: Theme.px(12)
                                elide: Text.ElideRight
                            }

                            Text {
                                id: currentTag
                                anchors.right: parent.right
                                anchors.rightMargin: Theme.px(12)
                                anchors.verticalCenter: parent.verticalCenter
                                visible: current
                                text: qsTr("正在播放")
                                color: Theme.pink
                                font.pixelSize: Theme.px(10)
                            }

                            MouseArea {
                                id: episodeRowMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                onClicked: {
                                    episodeDrawer.close()
                                    if (episodeDrawer.tab === 1 && episodeDrawer.hasSeason) {
                                        if (!page.info || String(page.info.bvid) !== String(modelData.bvid))
                                            page.bvid = String(modelData.bvid)
                                    } else if (page.pageIndex !== index) {
                                        page.playPage(index)
                                    }
                                }
                            }
                        }
                    }

                    // 底部：缓存选集入口
                    Item {
                        width: parent.width
                        height: Theme.px(50)

                        Rectangle {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.leftMargin: Theme.px(16)
                            anchors.rightMargin: Theme.px(16)
                            height: 1
                            color: Theme.line
                        }

                        Text {
                            anchors.centerIn: parent
                            text: qsTr("缓存选集")
                            color: Theme.pink
                            font.pixelSize: Theme.px(12)
                        }

                        MouseArea {
                            anchors.fill: parent
                            onClicked: {
                                episodeDrawer.close()
                                if (episodeDrawer.tab === 1 && episodeDrawer.hasSeason)
                                    seasonPopup.openWith(true)
                                else
                                    cachePopup.openWith(true)
                            }
                        }
                    }
                }
            }
        }

        // 左右滑动时的进度预览气泡（« / » + 目标时间 + 当前/总时长）
        Rectangle {
            visible: page.swipeActive
            anchors.centerIn: parent
            width: Math.max(Theme.px(168), swipeHintText.implicitWidth + Theme.px(54))
            height: Theme.px(58)
            radius: Theme.px(14)
            color: "#D9000000"
            border.width: 1
            border.color: "#33FFFFFF"

            Row {
                anchors.centerIn: parent
                spacing: Theme.px(8)
                Text {
                    text: page.swipeForward ? "»" : "«"
                    color: "white"
                    font.pixelSize: Theme.px(20)
                    anchors.verticalCenter: parent.verticalCenter
                }
                Column {
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.px(2)
                    Text {
                        id: swipeHintText
                        text: page.formatMs(page.swipePreviewMs)
                        color: "white"
                        font.pixelSize: Theme.px(17)
                        font.bold: true
                    }
                    Text {
                        text: page.formatMs(page.posMs) + " / " + page.formatMs(page.durMs)
                        color: "#AAFFFFFF"
                        font.pixelSize: Theme.px(10)
                    }
                }
            }
        }
    }

    // 普通模式返回按钮。
    //
    // 曾把它放在 playerShell 里，宽屏时播放器是垂直居中的，按钮于是跟着漂到
    // 屏幕中部（1200x820 下 y≈131），又和播放器标题叠在一起 —— 看起来就像
    // 「这页没有返回按钮」。固定锚到页面左上角，任何尺寸下都在同一个位置。
    Item {
        id: backButton
        z: 20
        visible: !page.fullscreen
        width: Theme.px(40)
        height: Theme.px(40)
        anchors.left: parent.left
        anchors.top: parent.top
        // 非全屏时页面顶上还有系统状态栏色条（overlay 不吃外壳 insetTop），
        // 不补就会整颗埋进条里（挖孔机实测只露出底部一丝弧线）
        anchors.topMargin: Theme.px(12) + (page.fullscreen ? 0 : Platform.statusBarTop)
        anchors.leftMargin: Theme.px(12)

        Rectangle {
            anchors.fill: parent
            radius: width / 2
            // 35% 黑压在深色视频画面上几乎看不出圆底（实测真机/模拟器都一样），
            // 弹幕滚到左上角时按钮就像消失了一样：加深底色并补一圈半透明白描边。
            color: "#99000000"
            border.width: 1
            border.color: "#66FFFFFF"
        }

        Glyph {
            anchors.centerIn: parent
            source: "assets/ic_back.svg"
            size: Theme.px(20)
            color: "white"
        }

        MouseArea {
            anchors.fill: parent
            onClicked: page.backRequested()
        }
    }

    // ---------------- 信息区 ----------------
    Flickable {
        id: contentFlick
        x: page.wide ? page.playerWidth : 0
        // 非全屏：播放器壳从状态栏下方开始（见 playerShell），信息区跟着从壳底开始
        y: page.wide ? page.infoTopInset
                     : page.playerHeight + (page.fullscreen ? 0 : Platform.statusBarTop)
        width: page.wide ? page.width - page.playerWidth : page.width
        height: page.wide ? page.height - page.infoTopInset
                          : page.height - page.playerHeight
                            - (page.fullscreen ? 0 : Platform.statusBarTop)
        visible: !page.fullscreen
        contentWidth: width
        contentHeight: contentColumn.height + Theme.px(30)
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        Column {
            id: contentColumn
            x: page.wide ? Theme.px(18) : Theme.margin
            width: parent.width - x * 2
            spacing: Theme.px(12)

            Item { width: 1; height: Theme.px(4) }

            Text {
                width: parent.width
                text: page.info.title || qsTr("加载中…")
                color: Theme.text
                font.pixelSize: Theme.px(page.wide ? 17 : 16)
                font.bold: true
                wrapMode: Text.Wrap
                lineHeight: 1.35
            }

            // 统计
            Row {
                spacing: Theme.px(12)

                Text {
                    text: "▶ " + (page.info.view || "0")
                    color: Theme.sub
                    font.pixelSize: Theme.px(11)
                }
                Text {
                    text: qsTr("弹幕 %1").arg(page.info.danmaku || "0")
                    color: Theme.sub
                    font.pixelSize: Theme.px(11)
                }
                Text {
                    text: page.info.pubdate || ""
                    color: Theme.sub
                    font.pixelSize: Theme.px(11)
                }
            }

            // 操作
            Row {
                id: actionRow
                width: parent.width
                spacing: Theme.px(8)

                // 五个胶囊平分一行：手机 360dp 下每个约 60dp，
                // 「已收藏」+ 图标刚好放得下，不需要换行。
                readonly property real itemWidth: (width - spacing * 4) / 5

                // 点赞
                Rectangle {
                    width: actionRow.itemWidth
                    height: Theme.px(32)
                    radius: height / 2
                    color: Bili.videoLiked ? Theme.pinkSoft : Theme.card
                    border.width: 1
                    border.color: Bili.videoLiked ? Theme.pink : Theme.line
                    opacity: Bili.interactionBusy ? 0.6 : 1.0

                    Row {
                        anchors.centerIn: parent
                        spacing: Theme.px(4)
                        Glyph {
                            source: "assets/ic_like.svg"
                            size: Theme.px(12)
                            color: Bili.videoLiked ? Theme.pink : Theme.sub
                            anchors.verticalCenter: parent.verticalCenter
                        }
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text: Bili.videoLiked ? qsTr("已赞") : qsTr("点赞")
                            color: Bili.videoLiked ? Theme.pink : Theme.text
                            font.pixelSize: Theme.px(10)
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        onClicked: {
                            if (!Account.loggedIn) {
                                page.showToast(qsTr("请先登录"))
                                return
                            }
                            Bili.toggleVideoLike(page.info.bvid)
                        }
                    }
                }

                // 倍速（B 站投币接口现在要过 Gaia 风控，纯 HTTP 请求一律 -401，
                // 所以这一格放纯本地的播放控制，比一个点了就报错的按钮有用）
                Rectangle {
                    width: actionRow.itemWidth
                    height: Theme.px(32)
                    radius: height / 2
                    color: page.playbackRate !== 1.0 ? Theme.pinkSoft : Theme.card
                    border.width: 1
                    border.color: page.playbackRate !== 1.0 ? Theme.pink : Theme.line

                    Row {
                        anchors.centerIn: parent
                        spacing: Theme.px(4)
                        Glyph {
                            source: "assets/ic_speed.svg"
                            size: Theme.px(12)
                            color: page.playbackRate !== 1.0 ? Theme.pink : Theme.sub
                            anchors.verticalCenter: parent.verticalCenter
                        }
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text: page.playbackRate === 1.0
                                  ? qsTr("倍速")
                                  : ("" + page.playbackRate + "x")
                            color: page.playbackRate !== 1.0 ? Theme.pink : Theme.text
                            font.pixelSize: Theme.px(10)
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        onClicked: page.cyclePlaybackRate()
                    }
                }

                Rectangle {
                    width: actionRow.itemWidth
                    height: Theme.px(32)
                    radius: height / 2
                    color: page.favorite ? Theme.pinkSoft : Theme.card
                    border.width: 1
                    border.color: page.favorite ? Theme.pink : Theme.line

                    Row {
                        anchors.centerIn: parent
                        spacing: Theme.px(5)
                        Glyph {
                            source: "assets/ic_star.svg"
                            size: Theme.px(13)
                            color: page.favorite ? Theme.pink : Theme.sub
                            anchors.verticalCenter: parent.verticalCenter
                        }
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text: page.favorite ? qsTr("已收藏") : qsTr("收藏")
                            color: page.favorite ? Theme.pink : Theme.text
                            font.pixelSize: Theme.px(11)
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        onClicked: {
                            if (!Account.loggedIn) {
                                page.showToast(qsTr("请先登录"))
                                return
                            }
                            if (Bili.favoriteActionBusy || page.favSubmitting)
                                return
                            // 已收藏 → 直接取消收藏；未收藏 → 弹出收藏夹分类勾选
                            page.toggleFavoriteAction()
                        }
                    }
                }

                // 下载当前分P（走单文件 MP4 直链，带断点续传）
                Rectangle {
                    width: actionRow.itemWidth
                    height: Theme.px(32)
                    radius: height / 2
                    color: Theme.card
                    border.width: 1
                    border.color: Theme.line

                    Row {
                        anchors.centerIn: parent
                        spacing: Theme.px(5)
                        Glyph {
                            source: "assets/ic_download.svg"
                            size: Theme.px(13)
                            color: Theme.sub
                            anchors.verticalCenter: parent.verticalCenter
                        }
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("下载")
                            color: Theme.text
                            font.pixelSize: Theme.px(11)
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        onClicked: {
                            var qn = page.currentQn > 0 ? page.currentQn : Settings.quality
                            // 多P走「选集」弹窗的缓存模式（默认打开是选集观看）；单P直接入队
                            if (page.pages.length > 1) {
                                cachePopup.openWith(false)
                                return
                            }
                            Download.enqueue({
                                bvid: page.bvid,
                                cid: page.currentPage ? String(page.currentPage.cid) : "",
                                title: page.info.title || "",
                                cover: page.info.cover || "",
                                up: page.info.ownerName || "",
                                pageTitle: ""
                            }, qn)
                            page.showToast(qsTr("已加入缓存队列"))
                        }
                    }
                }

                Rectangle {
                    width: actionRow.itemWidth
                    height: Theme.px(32)
                    radius: height / 2
                    color: Theme.card
                    border.width: 1
                    border.color: Theme.line

                    Row {
                        anchors.centerIn: parent
                        spacing: Theme.px(5)
                        Glyph {
                            source: "assets/ic_arrow.svg"
                            size: Theme.px(12)
                            color: Theme.sub
                            anchors.verticalCenter: parent.verticalCenter
                        }
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("分享")
                            color: Theme.text
                            font.pixelSize: Theme.px(11)
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        onClicked: {
                            var link = "https://www.bilibili.com/video/" + page.info.bvid
                            Settings.copyText(link)
                            page.showToast(qsTr("已复制链接"))
                        }
                    }
                }
            }

            // 合集入口：当前视频属于 UGC 合集时显示，官方同款「选集观看」。
            // 默认点开是剧集选集（点某集直接切换播放），弹窗内可切到「缓存选集」。
            Rectangle {
                width: parent.width
                height: Theme.px(48)
                radius: Theme.radius
                color: Theme.pinkSoft
                border.width: 1
                border.color: Theme.pink
                visible: page.inSeason

                Glyph {
                    id: seasonIcon
                    source: "assets/ic_play.svg"
                    size: Theme.px(17)
                    color: Theme.pink
                    anchors.left: parent.left
                    anchors.leftMargin: Theme.px(12)
                    anchors.verticalCenter: parent.verticalCenter
                }

                Column {
                    anchors.left: seasonIcon.right
                    anchors.leftMargin: Theme.px(9)
                    anchors.right: seasonMore.left
                    anchors.rightMargin: Theme.px(8)
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.px(1)

                    Text {
                        text: qsTr("选集观看")
                        color: Theme.pink
                        font.pixelSize: Theme.px(13)
                        font.bold: true
                    }
                    Text {
                        width: parent.width
                        text: (page.info.season ? page.info.season.title : "")
                              + "  ·  " + qsTr("%1 集").arg(page.info.season ? page.info.season.epCount : 0)
                        color: Theme.sub
                        font.pixelSize: Theme.px(10)
                        elide: Text.ElideRight
                    }
                }

                Text {
                    id: seasonMore
                    anchors.right: parent.right
                    anchors.rightMargin: Theme.px(12)
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("选集 ›")
                    color: Theme.pink
                    font.pixelSize: Theme.px(12)
                }

                MouseArea {
                    anchors.fill: parent
                    onClicked: seasonPopup.openWith(true)
                }
            }

            // UP 主
            Rectangle {
                width: parent.width
                height: Theme.px(56)
                radius: Theme.radius
                color: Theme.card

                Row {
                    anchors.fill: parent
                    anchors.leftMargin: Theme.px(10)
                    anchors.rightMargin: Theme.px(10)
                    spacing: Theme.px(10)

                    // 头像与昵称：非全屏点击弹出 UP 主资料卡（主页 / 动态 / 投稿·视频·图文）
                    Item {
                        width: Math.max(0, parent.width - followBtn.width - Theme.px(10))
                        height: parent.height
                        Row {
                            anchors.fill: parent
                            spacing: Theme.px(10)
                            RoundedImage {
                                width: Theme.px(36)
                                height: Theme.px(36)
                                radius: width / 2
                                anchors.verticalCenter: parent.verticalCenter
                                source: page.info.ownerFace ? Bili.cover(page.info.ownerFace, 96) : ""
                            }
                            Column {
                                anchors.verticalCenter: parent.verticalCenter
                                width: Math.max(0, parent.width - Theme.px(36) - Theme.px(10))
                                spacing: Theme.px(2)
                                Text {
                                    width: parent.width
                                    text: page.info.ownerName || qsTr("UP主")
                                    color: Theme.text
                                    font.pixelSize: Theme.px(13)
                                    elide: Text.ElideRight
                                }
                                Text {
                                    width: parent.width
                                    text: (page.info.tname || "") + "   ·   " + (page.info.like || "0") + " 赞"
                                    color: Theme.faint
                                    font.pixelSize: Theme.px(10)
                                    elide: Text.ElideRight
                                }
                            }
                        }
                        MouseArea {
                            anchors.fill: parent
                            enabled: !page.fullscreen
                            onClicked: upCardPopup.openWith()
                        }
                    }

                    // 关注 / 已关注（写接口需要 bili_jct，未登录先拦一层）
                    Rectangle {
                        id: followBtn
                        width: Theme.px(64)
                        height: Theme.px(26)
                        radius: height / 2
                        anchors.verticalCenter: parent.verticalCenter
                        color: Bili.upFollowed ? Theme.card : Theme.pink
                        border.width: 1
                        border.color: Bili.upFollowed ? Theme.line : Theme.pink
                        opacity: Bili.interactionBusy ? 0.6 : 1.0

                        Text {
                            anchors.centerIn: parent
                            text: Bili.upFollowed ? qsTr("已关注") : qsTr("关注")
                            color: Bili.upFollowed ? Theme.sub : "white"
                            font.pixelSize: Theme.px(11)
                        }

                        MouseArea {
                            anchors.fill: parent
                            onClicked: {
                                if (!Account.loggedIn) {
                                    page.showToast(qsTr("请先登录"))
                                    return
                                }
                                var mid = page.info.ownerMid || 0
                                if (mid <= 0) {
                                    page.showToast(qsTr("UP主信息缺失"))
                                    return
                                }
                                // 请求是异步的，先按当前状态提示，成功后按钮会跟着变
                                page.showToast(Bili.upFollowed ? qsTr("已取消关注") : qsTr("已关注"))
                                Bili.toggleUpFollow(mid)
                            }
                        }
                    }
                }
            }

            // 分P
            Item {
                width: parent.width
                height: page.pages.length > 1 ? pagesColumn.height : 0

                Column {
                    id: pagesColumn
                    width: parent.width
                    spacing: Theme.px(6)

                    Text {
                        text: qsTr("选集（%1）").arg(page.pages.length)
                        color: Theme.text
                        font.pixelSize: Theme.px(13)
                        font.bold: true
                    }

                    Grid {
                        id: pagesGrid
                        width: parent.width
                        columns: Math.max(1, Math.floor(width / Theme.px(160)))
                        spacing: Theme.px(6)

                        Repeater {
                            model: page.pages
                            delegate: Rectangle {
                                width: Math.floor((pagesGrid.width - (pagesGrid.columns - 1) * Theme.px(6))
                                                  / pagesGrid.columns)
                                height: Theme.px(32)
                                radius: Theme.radiusSmall
                                color: page.pageIndex === index ? Theme.pinkSoft : Theme.bg
                                border.width: 1
                                border.color: page.pageIndex === index ? Theme.pink : "transparent"

                                Text {
                                    anchors.fill: parent
                                    anchors.leftMargin: Theme.px(8)
                                    anchors.rightMargin: Theme.px(8)
                                    verticalAlignment: Text.AlignVCenter
                                    text: "P" + modelData.index + "  " + (modelData.part || "")
                                    color: page.pageIndex === index ? Theme.pink : Theme.text
                                    font.pixelSize: Theme.px(11)
                                    elide: Text.ElideRight
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    onClicked: page.playPage(index)
                                }
                            }
                        }
                    }
                }
            }

            // 简介
            Column {
                width: parent.width
                spacing: Theme.px(5)
                visible: (page.info.desc || "") !== ""

                Text {
                    text: qsTr("简介")
                    color: Theme.text
                    font.pixelSize: Theme.px(13)
                    font.bold: true
                }

                Text {
                    width: parent.width
                    text: page.info.desc || ""
                    color: Theme.sub
                    font.pixelSize: Theme.px(12)
                    wrapMode: Text.Wrap
                    lineHeight: 1.45
                    maximumLineCount: page.descExpanded ? 1000 : 3
                    elide: Text.ElideRight
                    clip: true
                }

                Text {
                    text: page.descExpanded ? qsTr("收起") : qsTr("展开")
                    color: Theme.blue
                    font.pixelSize: Theme.px(11)
                    MouseArea {
                        anchors.fill: parent
                        anchors.margins: -6
                        onClicked: page.descExpanded = !page.descExpanded
                    }
                }
            }

            // 相关推荐
            Item {
                width: parent.width
                height: Theme.px(28)
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("相关推荐")
                    color: Theme.text
                    font.pixelSize: Theme.px(13)
                    font.bold: true
                }
            }

            Column {
                width: parent.width
                spacing: Theme.px(10)

                Repeater {
                    model: Bili.related
                    delegate: CompVideoCard {
                        width: contentColumn.width
                        horizontal: true
                        video: ({ bvid: model.bvid, cid: model.cid, title: model.title,
                                  cover: model.cover, up: model.up, play: model.play,
                                  duration: model.duration })
                        onClicked: page.bvid = model.bvid
                    }
                }
            }

            // 评论
            Item {
                width: parent.width
                height: Theme.px(30)
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("评论 %1").arg(page.info.reply || "")
                    color: Theme.text
                    font.pixelSize: Theme.px(13)
                    font.bold: true
                }
            }

            CompCommentList {
                width: parent.width
                model: Bili.comments
                loading: false
                hasMore: Bili.comments.count > 0 && Bili.comments.count < 60
                onLoadMore: {
                    page.commentPage++
                    Bili.loadComments(page.info.aid || 0, page.commentPage, 2)
                }
            }
        }
    }

    // Toast
    Rectangle {
        id: toast
        property string text: ""
        opacity: 0
        visible: opacity > 0.01
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: Theme.px(90)
        width: Math.min(parent.width - 80, label.width + Theme.px(28))
        height: Theme.px(34)
        radius: height / 2
        color: "#CC1F1F26"

        Text {
            id: label
            anchors.centerIn: parent
            text: toast.text
            color: "white"
            font.pixelSize: Theme.px(11)
        }

        Behavior on opacity { NumberAnimation { duration: 200 } }
    }

    // 投屏面板：扫描 DLNA 设备 → 连接 → 把当前视频推到电视
    Popup {
        id: castPopup
        x: Math.max(Theme.px(12), (page.width - width) / 2)
        y: Math.max(Theme.px(40), (page.height - height) / 2)
        width: Math.min(Theme.px(360), page.width - Theme.px(24))
        height: Math.min(Theme.px(440), page.height - Theme.px(80))
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        padding: 0

        function openWith() {
            open()
            if (!Cast.connected)
                Cast.startScan()
        }

        background: Rectangle {
            radius: Theme.radius
            color: Theme.card
        }

        Column {
            anchors.fill: parent
            anchors.margins: Theme.px(16)
            spacing: Theme.px(12)

            // 标题 + 关闭
            Item {
                width: parent.width
                height: Theme.px(26)
                Text {
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("投屏到电视")
                    color: Theme.text
                    font.pixelSize: Theme.px(15)
                    font.bold: true
                }
                Text {
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    text: "×"
                    color: Theme.sub
                    font.pixelSize: Theme.px(20)
                    MouseArea {
                        anchors.fill: parent
                        onClicked: castPopup.close()
                    }
                }
            }

            // 已连接：显示目标设备和状态
            Rectangle {
                width: parent.width
                height: Theme.px(52)
                radius: Theme.px(8)
                color: Theme.bg
                visible: Cast.connected
                Column {
                    anchors.left: parent.left
                    anchors.leftMargin: Theme.px(12)
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.px(2)
                    Text {
                        text: qsTr("已连接：") + Cast.deviceName
                        color: Theme.text
                        font.pixelSize: Theme.px(13)
                        font.bold: true
                    }
                    Text {
                        text: Cast.playbackState || qsTr("准备就绪")
                        color: Theme.sub
                        font.pixelSize: Theme.px(11)
                    }
                }
            }

            // 未连接：扫描状态 + 设备列表
            Column {
                width: parent.width
                spacing: Theme.px(8)
                visible: !Cast.connected

                Text {
                    width: parent.width
                    text: Cast.scanning ? qsTr("正在搜索电视 / 盒子…") : Cast.statusText
                    color: Theme.sub
                    font.pixelSize: Theme.px(11)
                    wrapMode: Text.Wrap
                }

                Rectangle {
                    width: parent.width
                    height: Theme.px(34)
                    radius: Theme.px(6)
                    color: Theme.pink
                    visible: !Cast.scanning
                    Text {
                        anchors.centerIn: parent
                        text: qsTr("重新扫描")
                        color: "white"
                        font.pixelSize: Theme.px(12)
                    }
                    MouseArea {
                        anchors.fill: parent
                        onClicked: Cast.startScan()
                    }
                }

                Column {
                    width: parent.width
                    spacing: Theme.px(6)
                    Repeater {
                        model: Cast.devices
                        delegate: Rectangle {
                            width: parent.width
                            height: Theme.px(52)
                            radius: Theme.px(6)
                            color: area.containsMouse ? Theme.bg : "transparent"
                            border.width: 1
                            border.color: Theme.line
                            Column {
                                anchors.left: parent.left
                                anchors.leftMargin: Theme.px(12)
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: Theme.px(2)
                                Text {
                                    text: modelData.name
                                    color: Theme.text
                                    font.pixelSize: Theme.px(13)
                                }
                                Text {
                                    text: modelData.host + (modelData.model ? (" · " + modelData.model) : "")
                                    color: Theme.faint
                                    font.pixelSize: Theme.px(10)
                                }
                            }
                            MouseArea {
                                id: area
                                anchors.fill: parent
                                hoverEnabled: true
                                onClicked: {
                                    Cast.connectToDevice(index)
                                }
                            }
                        }
                    }
                }
            }

            // 已连接：投屏控制
            Column {
                width: parent.width
                spacing: Theme.px(10)
                visible: Cast.connected

                Rectangle {
                    width: parent.width
                    height: Theme.px(40)
                    radius: Theme.px(6)
                    color: Theme.pink
                    Text {
                        anchors.centerIn: parent
                        text: qsTr("把当前视频投上去（720P）")
                        color: "white"
                        font.pixelSize: Theme.px(13)
                        font.bold: true
                    }
                    MouseArea {
                        anchors.fill: parent
                        onClicked: {
                            if (page.bvid && page.currentPage)
                                Bili.resolveCastUrl(page.bvid, page.currentPage.cid)
                            else
                                page.showToast(qsTr("当前视频还不能投屏"))
                        }
                    }
                }

                Row {
                    width: parent.width
                    spacing: Theme.px(8)
                    Repeater {
                        model: [
                            { label: qsTr("播放"), action: "play" },
                            { label: qsTr("暂停"), action: "pause" },
                            { label: qsTr("停止"), action: "stop" }
                        ]
                        delegate: Rectangle {
                            width: (parent.width - Theme.px(16)) / 3
                            height: Theme.px(34)
                            radius: Theme.px(6)
                            border.width: 1
                            border.color: Theme.line
                            color: Theme.bg
                            Text {
                                anchors.centerIn: parent
                                text: modelData.label
                                color: Theme.text
                                font.pixelSize: Theme.px(12)
                            }
                            MouseArea {
                                anchors.fill: parent
                                onClicked: {
                                    if (modelData.action === "play") Cast.play()
                                    else if (modelData.action === "pause") Cast.pause()
                                    else Cast.stop()
                                }
                            }
                        }
                    }
                }

                Row {
                    width: parent.width
                    spacing: Theme.px(8)
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("音量")
                        color: Theme.sub
                        font.pixelSize: Theme.px(12)
                    }
                    Slider {
                        width: parent.width - Theme.px(70)
                        anchors.verticalCenter: parent.verticalCenter
                        from: 0
                        to: 100
                        stepSize: 1
                        value: Cast.volume >= 0 ? Cast.volume : 50
                        onMoved: Cast.setVolume(Math.round(value))
                    }
                }

                Rectangle {
                    width: parent.width
                    height: Theme.px(34)
                    radius: Theme.px(6)
                    border.width: 1
                    border.color: Theme.line
                    color: "transparent"
                    Text {
                        anchors.centerIn: parent
                        text: qsTr("断开投屏")
                        color: Theme.sub
                        font.pixelSize: Theme.px(12)
                    }
                    MouseArea {
                        anchors.fill: parent
                        onClicked: Cast.disconnectDevice()
                    }
                }
            }

            Text {
                width: parent.width
                text: Cast.statusText
                color: Theme.faint
                font.pixelSize: Theme.px(10)
                wrapMode: Text.Wrap
            }
        }
    }
    // 画质选择
    Popup {
        id: qualityPopup
        x: Math.max(Theme.px(12), (page.width - width) / 2)
        y: Math.max(Theme.px(60), page.height - height - Theme.px(80))
        width: Theme.px(280)
        height: qualityList.height + Theme.px(52)
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        padding: 0

        background: Rectangle {
            radius: Theme.radius
            color: Theme.card
        }

        Column {
            id: qualityList
            width: parent.width
            spacing: 0

            Text {
                width: parent.width
                height: Theme.px(42)
                leftPadding: Theme.px(16)
                verticalAlignment: Text.AlignVCenter
                text: qsTr("选择清晰度")
                color: Theme.text
                font.pixelSize: Theme.px(13)
                font.bold: true
            }

            Repeater {
                model: Bili.qualityOptions
                delegate: Rectangle {
                    width: qualityList.width
                    height: Theme.px(40)
                    color: mouseArea.containsMouse ? Theme.bg : "transparent"

                    Text {
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.px(16)
                        anchors.verticalCenter: parent.verticalCenter
                        text: modelData.name
                        color: (page.qualityName === modelData.name) ? Theme.pink : Theme.text
                        font.pixelSize: Theme.px(12)
                    }

                    MouseArea {
                        id: mouseArea
                        anchors.fill: parent
                        hoverEnabled: true
                        onClicked: {
                            qualityPopup.close()
                            // 切画质后要从原位置继续播：pendingSeek 在新流 LoadedMedia 时生效
                            var oldPos = page.posMs
                            page.saveProgress()
                            if (oldPos > 2000)
                                page.pendingSeek = oldPos
                            page.posMs = 0
                            page.recovering = false
                            page.expectPlaying = true
                            recoverGuardTimer.stop()
                            player.stop()
                            audioPlayer.stop()
                            audioPlayer.source = ""
                            page.dashAudio = false
                            Bili.resolvePlay(page.bvid, page.currentPage ? page.currentPage.cid : 0, modelData.qn)
                        }
                    }
                }
            }
        }
    }

    // 倍速选择（官方全屏底部栏同款）：档位与循环切换一致
    Popup {
        id: speedPopup
        x: Math.max(Theme.px(12), (page.width - width) / 2)
        y: Math.max(Theme.px(60), page.height - height - Theme.px(80))
        width: Theme.px(200)
        height: speedList.height + Theme.px(52)
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        padding: 0

        background: Rectangle {
            radius: Theme.radius
            color: Theme.card
        }

        Column {
            id: speedList
            width: parent.width
            spacing: 0

            Text {
                width: parent.width
                height: Theme.px(42)
                leftPadding: Theme.px(16)
                verticalAlignment: Text.AlignVCenter
                text: qsTr("播放倍速")
                color: Theme.text
                font.pixelSize: Theme.px(13)
                font.bold: true
            }

            Repeater {
                model: [0.5, 0.75, 1.0, 1.25, 1.5, 2.0]
                delegate: Rectangle {
                    width: speedList.width
                    height: Theme.px(40)
                    color: speedMouse.containsMouse ? Theme.bg : "transparent"

                    Text {
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.px(16)
                        anchors.verticalCenter: parent.verticalCenter
                        text: modelData === 1.0 ? qsTr("1.0 倍（正常）")
                              : qsTr("%1 倍").arg(modelData)
                        color: (page.playbackRate === modelData) ? Theme.pink : Theme.text
                        font.pixelSize: Theme.px(12)
                    }

                    MouseArea {
                        id: speedMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        onClicked: {
                            speedPopup.close()
                            page.setPlaybackRate(modelData)
                        }
                    }
                }
            }
        }
    }

    // 播放设置（官方同款）：弹幕、弹幕样式、倍速、循环模式、清晰度都收在这里，
    // 替代原先散落在画面角落和底部工具条的两个弹幕开关。
    Popup {
        id: playerSettingsPopup
        x: Math.max(Theme.px(12), (page.width - width) / 2)
        y: Math.max(Theme.px(24), (page.height - height) / 2)
        width: Math.min(Theme.px(360), page.width - Theme.px(24))
        height: Math.min(page.height - Theme.px(48), Theme.px(512))
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        padding: 0

        background: Rectangle {
            radius: Theme.radius
            color: Theme.card
        }

        contentItem: Flickable {
            id: settingsFlick
            width: playerSettingsPopup.width
            height: playerSettingsPopup.height
            contentWidth: width
            contentHeight: playerSettingsColumn.height
            clip: true
            boundsBehavior: Flickable.StopAtBounds

            Column {
                id: playerSettingsColumn
                width: settingsFlick.width
                spacing: 0

                // 标题栏
                Item {
                    width: parent.width
                    height: Theme.px(48)

                    Text {
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.px(16)
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("播放设置")
                        color: Theme.text
                        font.pixelSize: Theme.px(14)
                        font.bold: true
                    }

                    Text {
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.px(16)
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("完成")
                        color: Theme.pink
                        font.pixelSize: Theme.px(12)

                        MouseArea {
                            anchors.fill: parent
                            anchors.margins: -Theme.px(8)
                            onClicked: playerSettingsPopup.close()
                        }
                    }

                    Rectangle {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        anchors.leftMargin: Theme.px(16)
                        anchors.rightMargin: Theme.px(16)
                        height: 1
                        color: Theme.line
                    }
                }

                // 弹幕开关
                Item {
                    width: parent.width
                    height: Theme.px(50)

                    Text {
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.px(16)
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("显示弹幕")
                        color: Theme.text
                        font.pixelSize: Theme.px(12)
                    }

                    CompSwitch {
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.px(16)
                        anchors.verticalCenter: parent.verticalCenter
                        checked: Settings.danmakuEnabled
                        onToggled: Settings.danmakuEnabled = checked
                    }
                }

                // 弹幕样式：只在弹幕开启时显示
                Column {
                    width: parent.width
                    spacing: Theme.px(4)
                    visible: Settings.danmakuEnabled

                    Item { width: 1; height: Theme.px(2) }

                    Item {
                        x: Theme.px(16)
                        width: parent.width - Theme.px(32)
                        height: Theme.px(18)

                        Text {
                            anchors.left: parent.left
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("弹幕不透明度")
                            color: Theme.sub
                            font.pixelSize: Theme.px(11)
                        }
                        Text {
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            text: Math.round(Settings.danmakuOpacity * 100) + "%"
                            color: Theme.faint
                            font.pixelSize: Theme.px(10)
                        }
                    }

                    CompSlider {
                        x: Theme.px(16)
                        width: parent.width - Theme.px(32)
                        from: 0.2
                        to: 1.0
                        stepSize: 0.05
                        value: Settings.danmakuOpacity
                        onMoved: Settings.danmakuOpacity = value
                    }

                    Item {
                        x: Theme.px(16)
                        width: parent.width - Theme.px(32)
                        height: Theme.px(18)

                        Text {
                            anchors.left: parent.left
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("弹幕字号")
                            color: Theme.sub
                            font.pixelSize: Theme.px(11)
                        }
                        Text {
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            text: Settings.danmakuFontSize + " px"
                            color: Theme.faint
                            font.pixelSize: Theme.px(10)
                        }
                    }

                    CompSlider {
                        x: Theme.px(16)
                        width: parent.width - Theme.px(32)
                        from: 12
                        to: 30
                        stepSize: 1
                        value: Settings.danmakuFontSize
                        onMoved: Settings.danmakuFontSize = Math.round(value)
                    }

                    Item { width: 1; height: Theme.px(4) }
                }

                Rectangle {
                    x: Theme.px(16)
                    width: parent.width - Theme.px(32)
                    height: 1
                    color: Theme.line
                }

                // 倍速
                Column {
                    width: parent.width
                    spacing: Theme.px(8)

                    Item { width: 1; height: Theme.px(8) }

                    Text {
                        x: Theme.px(16)
                        text: qsTr("播放速度")
                        color: Theme.sub
                        font.pixelSize: Theme.px(11)
                    }

                    Flow {
                        x: Theme.px(16)
                        spacing: Theme.px(8)

                        Repeater {
                            model: [0.75, 1.0, 1.25, 1.5, 2.0]

                            delegate: Rectangle {
                                readonly property bool active: Math.abs(page.playbackRate - modelData) < 0.001
                                width: Theme.px(52)
                                height: Theme.px(30)
                                radius: height / 2
                                color: active ? Theme.pink : Theme.bg
                                border.width: 1
                                border.color: active ? Theme.pink : Theme.line

                                Text {
                                    anchors.centerIn: parent
                                    text: (modelData === 1.0 ? "1.0" : "" + modelData) + "x"
                                    color: active ? "white" : Theme.text
                                    font.pixelSize: Theme.px(11)
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    onClicked: page.setPlaybackRate(modelData)
                                }
                            }
                        }
                    }
                }

                // 循环模式
                Column {
                    width: parent.width
                    spacing: Theme.px(8)

                    Item { width: 1; height: Theme.px(4) }

                    Text {
                        x: Theme.px(16)
                        text: qsTr("播放模式")
                        color: Theme.sub
                        font.pixelSize: Theme.px(11)
                    }

                    Flow {
                        x: Theme.px(16)
                        spacing: Theme.px(8)

                        Repeater {
                            model: [
                                { label: qsTr("顺序播放"), mode: 0 },
                                { label: qsTr("单集循环"), mode: 1 },
                                { label: qsTr("列表循环"), mode: 2 }
                            ]

                            delegate: Rectangle {
                                readonly property bool active: Settings.playMode === modelData.mode
                                width: Theme.px(84)
                                height: Theme.px(30)
                                radius: height / 2
                                color: active ? Theme.pink : Theme.bg
                                border.width: 1
                                border.color: active ? Theme.pink : Theme.line

                                Text {
                                    anchors.centerIn: parent
                                    text: modelData.label
                                    color: active ? "white" : Theme.text
                                    font.pixelSize: Theme.px(11)
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    onClicked: {
                                        Settings.playMode = modelData.mode
                                        page.showToast(modelData.label)
                                    }
                                }
                            }
                        }
                    }
                }

                Rectangle {
                    x: Theme.px(16)
                    width: parent.width - Theme.px(32)
                    height: 1
                    color: Theme.line
                }

                // 清晰度
                Item {
                    width: parent.width
                    height: Theme.px(48)

                    Text {
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.px(16)
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("清晰度")
                        color: Theme.text
                        font.pixelSize: Theme.px(12)
                    }
                    Text {
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.px(16)
                        anchors.verticalCenter: parent.verticalCenter
                        text: page.qualityName + "  ›"
                        color: Theme.pink
                        font.pixelSize: Theme.px(12)
                    }

                    MouseArea {
                        anchors.fill: parent
                        onClicked: {
                            playerSettingsPopup.close()
                            qualityPopup.open()
                        }
                    }
                }

                Rectangle {
                    x: Theme.px(16)
                    width: parent.width - Theme.px(32)
                    height: 1
                    color: Theme.line
                }

                // 启动续播
                Item {
                    width: parent.width
                    height: Theme.px(54)

                    Column {
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.px(16)
                        anchors.right: autoResumeSwitch.left
                        anchors.rightMargin: Theme.px(10)
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.px(2)

                        Text {
                            text: qsTr("启动时续播上次进度")
                            color: Theme.text
                            font.pixelSize: Theme.px(12)
                        }
                        Text {
                            width: parent.width
                            text: qsTr("打开软件自动回到上次未看完的视频 / 合集剧集")
                            color: Theme.faint
                            font.pixelSize: Theme.px(10)
                            wrapMode: Text.Wrap
                        }
                    }

                    CompSwitch {
                        id: autoResumeSwitch
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.px(16)
                        anchors.verticalCenter: parent.verticalCenter
                        checked: Settings.autoResume
                        onToggled: Settings.autoResume = checked
                    }
                }

                Item { width: 1; height: Theme.px(8) }
            }
        }
    }

    // 多P选集弹窗：默认「选集观看」（点分P直接切换播放），
    // 右上角可切到「缓存选集」勾选批量下载；「下载」入口直接以缓存模式打开。
    Popup {
        id: cachePopup
        x: Math.max(Theme.px(12), (page.width - width) / 2)
        y: Math.max(Theme.px(60), page.height - height - Theme.px(80))
        width: Theme.px(320)
        height: Theme.px(42) + cacheList.height + (cachePopup.cacheMode ? Theme.px(56) : Theme.px(8))
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        padding: 0

        property bool cacheMode: false   // false=选集观看（默认） / true=缓存选集
        readonly property int checkedCount: page.cacheChecks.filter(function(c) { return c }).length

        function openWith(asCache) {
            cacheMode = !!asCache
            // 默认只勾当前分P
            page.cacheChecks = page.pages.map(function(_, i) { return i === page.pageIndex })
            open()
        }

        background: Rectangle {
            radius: Theme.radius
            color: Theme.card
        }

        Column {
            width: parent.width
            spacing: 0

            // 标题 + 模式切换 / 全选
            Item {
                width: parent.width
                height: Theme.px(42)

                Text {
                    anchors.left: parent.left
                    anchors.leftMargin: Theme.px(16)
                    anchors.verticalCenter: parent.verticalCenter
                    text: cachePopup.cacheMode ? qsTr("选择要缓存的分P")
                                               : qsTr("选集（%1）").arg(page.pages.length)
                    color: Theme.text
                    font.pixelSize: Theme.px(13)
                    font.bold: true
                }

                Row {
                    anchors.right: parent.right
                    anchors.rightMargin: Theme.px(16)
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.px(12)

                    Text {
                        visible: cachePopup.cacheMode
                        text: cachePopup.checkedCount === page.pages.length
                              ? qsTr("取消全选") : qsTr("全选")
                        color: Theme.pink
                        font.pixelSize: Theme.px(12)

                        MouseArea {
                            anchors.fill: parent
                            anchors.margins: -Theme.px(6)
                            onClicked: {
                                var all = cachePopup.checkedCount === page.pages.length
                                page.cacheChecks = page.pages.map(function() { return !all })
                            }
                        }
                    }

                    Text {
                        text: cachePopup.cacheMode ? qsTr("观看选集") : qsTr("缓存选集")
                        color: Theme.sub
                        font.pixelSize: Theme.px(12)

                        MouseArea {
                            anchors.fill: parent
                            anchors.margins: -Theme.px(6)
                            onClicked: cachePopup.cacheMode = !cachePopup.cacheMode
                        }
                    }
                }
            }

            // 分P列表（超过 7 条滚动）
            ListView {
                id: cacheList
                width: parent.width
                height: Math.min(page.pages.length * Theme.px(36), Theme.px(252))
                clip: true
                model: page.pages

                delegate: Rectangle {
                    id: cacheDelegate
                    width: cacheDelegate.ListView.view.width
                    height: Theme.px(36)
                    color: cacheMouse.containsMouse ? Theme.bg : "transparent"

                    // 勾选框（仅缓存模式显示；观看模式收起为 0 宽作为文字锚点）
                    Rectangle {
                        id: checkbox
                        x: Theme.px(16)
                        anchors.verticalCenter: parent.verticalCenter
                        width: cachePopup.cacheMode ? Theme.px(15) : 0
                        height: Theme.px(15)
                        radius: 3
                        visible: cachePopup.cacheMode
                        color: page.cacheChecks[index] ? Theme.pink : "transparent"
                        border.width: 1
                        border.color: page.cacheChecks[index] ? Theme.pink : Theme.line

                        Text {
                            anchors.centerIn: parent
                            visible: page.cacheChecks[index] === true
                            text: "✓"
                            color: "white"
                            font.pixelSize: Theme.px(10)
                        }
                    }

                    Text {
                        anchors.left: checkbox.right
                        anchors.leftMargin: cachePopup.cacheMode ? Theme.px(10) : 0
                        anchors.right: cachedTag.visible ? cachedTag.left : parent.right
                        anchors.rightMargin: Theme.px(8)
                        anchors.verticalCenter: parent.verticalCenter
                        text: (index + 1) + ". " + (modelData.part || modelData.title || "")
                        color: page.pageIndex === index ? Theme.pink : Theme.text
                        font.pixelSize: Theme.px(12)
                        elide: Text.ElideRight
                    }

                    Text {
                        id: cachedTag
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.px(16)
                        anchors.verticalCenter: parent.verticalCenter
                        visible: cachePopup.cacheMode
                                 ? Download.hasTask(page.bvid, String(modelData.cid))
                                 : page.pageIndex === index
                        text: cachePopup.cacheMode ? qsTr("已缓存") : qsTr("正在播放")
                        color: cachePopup.cacheMode ? Theme.sub : Theme.pink
                        font.pixelSize: Theme.px(10)
                    }

                    MouseArea {
                        id: cacheMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        onClicked: {
                            if (!cachePopup.cacheMode) {
                                cachePopup.close()
                                if (page.pageIndex !== index)
                                    page.playPage(index)
                                return
                            }
                            var c = page.cacheChecks.slice()
                            c[index] = !c[index]
                            page.cacheChecks = c
                        }
                    }
                }
            }

            // 底部确认按钮（仅缓存模式）
            Item {
                width: parent.width
                height: cachePopup.cacheMode ? Theme.px(56) : Theme.px(8)

                Rectangle {
                    visible: cachePopup.cacheMode
                    width: parent.width - Theme.px(32)
                    height: Theme.px(34)
                    anchors.centerIn: parent
                    radius: height / 2
                    color: cachePopup.checkedCount > 0 ? Theme.pink : Theme.bg
                    border.width: 1
                    border.color: cachePopup.checkedCount > 0 ? Theme.pink : Theme.line

                    Text {
                        anchors.centerIn: parent
                        text: qsTr("缓存所选（%1）").arg(cachePopup.checkedCount)
                        color: cachePopup.checkedCount > 0 ? "white" : Theme.sub
                        font.pixelSize: Theme.px(12)
                    }

                    MouseArea {
                        anchors.fill: parent
                        onClicked: {
                            if (cachePopup.checkedCount <= 0)
                                return
                            cachePopup.close()
                            var qn = page.currentQn > 0 ? page.currentQn : Settings.quality
                            var added = 0
                            for (var i = 0; i < page.pages.length; i++) {
                                if (!page.cacheChecks[i])
                                    continue
                                var p = page.pages[i]
                                var cid = String(p.cid)
                                if (Download.hasTask(page.bvid, cid))
                                    continue  // 已在队列/已完成的不重复入队
                                Download.enqueue({
                                    bvid: page.bvid,
                                    cid: cid,
                                    title: page.info.title || "",
                                    cover: page.info.cover || "",
                                    up: page.info.ownerName || "",
                                    pageTitle: p.part || ""
                                }, qn)
                                added++
                            }
                            page.showToast(added > 0 ? qsTr("已加入缓存队列 %1 个")
                                                       .arg(added) : qsTr("所选分P均已缓存"))
                        }
                    }
                }
            }
        }
    }

    // 合集选集弹窗：列出 ugc_season 里的全部剧集（每个是独立 bvid），
    // 默认「选集观看」点某集直接切播；可切到「缓存选集」勾选后逐集入队下载。
    Popup {
        id: seasonPopup
        x: Math.max(Theme.px(12), (page.width - width) / 2)
        y: Math.max(Theme.px(40), page.height - height - Theme.px(60))
        width: Theme.px(360)
        height: Theme.px(48) + seasonList.height + (seasonPopup.cacheMode ? Theme.px(58) : Theme.px(8))
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        padding: 0

        property bool cacheMode: false   // false=选集观看（默认） / true=缓存选集
        readonly property var episodes: (page.info && page.info.season && page.info.season.episodes)
                                        ? page.info.season.episodes : []
        readonly property int checkedCount: page.seasonChecks.filter(function(c) { return c }).length

        function openWith(asCache) {
            cacheMode = !!asCache
            // 默认全选；已在队列/已缓存的剧集在列表里标注，enqueue 时再跳过
            page.seasonChecks = episodes.map(function() { return true })
            open()
        }

        background: Rectangle {
            radius: Theme.radius
            color: Theme.card
        }

        Column {
            width: parent.width
            spacing: 0

            // 标题 + 全选
            Item {
                width: parent.width
                height: Theme.px(48)

                Column {
                    anchors.left: parent.left
                    anchors.leftMargin: Theme.px(16)
                    anchors.right: seasonModeRow.left
                    anchors.rightMargin: Theme.px(8)
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.px(1)
                    Text {
                        text: seasonPopup.cacheMode ? qsTr("缓存合集") : qsTr("选集观看")
                        color: Theme.text
                        font.pixelSize: Theme.px(13)
                        font.bold: true
                    }
                    Text {
                        width: parent.width
                        text: (page.info && page.info.season && page.info.season.title)
                              ? page.info.season.title : ""
                        color: Theme.sub
                        font.pixelSize: Theme.px(10)
                        elide: Text.ElideRight
                    }
                }

                Row {
                    id: seasonModeRow
                    anchors.right: parent.right
                    anchors.rightMargin: Theme.px(16)
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.px(12)

                    Text {
                        visible: seasonPopup.cacheMode
                        text: seasonPopup.checkedCount === seasonPopup.episodes.length
                              ? qsTr("取消全选") : qsTr("全选")
                        color: Theme.pink
                        font.pixelSize: Theme.px(12)

                        MouseArea {
                            anchors.fill: parent
                            anchors.margins: -Theme.px(6)
                            onClicked: {
                                var all = seasonPopup.checkedCount === seasonPopup.episodes.length
                                page.seasonChecks = seasonPopup.episodes.map(function() { return !all })
                            }
                        }
                    }

                    Text {
                        text: seasonPopup.cacheMode ? qsTr("观看选集") : qsTr("缓存选集")
                        color: Theme.sub
                        font.pixelSize: Theme.px(12)

                        MouseArea {
                            anchors.fill: parent
                            anchors.margins: -Theme.px(6)
                            onClicked: seasonPopup.cacheMode = !seasonPopup.cacheMode
                        }
                    }
                }
            }

            // 剧集列表（超过 7 条滚动）
            ListView {
                id: seasonList
                width: parent.width
                height: Math.min(seasonPopup.episodes.length * Theme.px(38), Theme.px(266))
                clip: true
                model: seasonPopup.episodes

                delegate: Rectangle {
                    id: epDelegate
                    width: epDelegate.ListView.view.width
                    height: Theme.px(38)
                    color: epMouse.containsMouse ? Theme.bg : "transparent"

                    // 勾选框（仅缓存模式显示；观看模式收起为 0 宽作为文字锚点）
                    Rectangle {
                        id: epCheckbox
                        x: Theme.px(16)
                        anchors.verticalCenter: parent.verticalCenter
                        width: seasonPopup.cacheMode ? Theme.px(15) : 0
                        height: Theme.px(15)
                        radius: 3
                        visible: seasonPopup.cacheMode
                        color: page.seasonChecks[index] ? Theme.pink : "transparent"
                        border.width: 1
                        border.color: page.seasonChecks[index] ? Theme.pink : Theme.line

                        Text {
                            anchors.centerIn: parent
                            visible: page.seasonChecks[index] === true
                            text: "✓"
                            color: "white"
                            font.pixelSize: Theme.px(10)
                        }
                    }

                    Text {
                        anchors.left: epCheckbox.right
                        anchors.leftMargin: seasonPopup.cacheMode ? Theme.px(10) : 0
                        anchors.right: epCachedTag.visible ? epCachedTag.left : parent.right
                        anchors.rightMargin: Theme.px(8)
                        anchors.verticalCenter: parent.verticalCenter
                        text: (index + 1) + ". " + (modelData.title || "")
                        color: (!seasonPopup.cacheMode && page.info
                                && String(page.info.bvid) === String(modelData.bvid))
                               ? Theme.pink : Theme.text
                        font.pixelSize: Theme.px(11)
                        elide: Text.ElideRight
                    }

                    Text {
                        id: epCachedTag
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.px(16)
                        anchors.verticalCenter: parent.verticalCenter
                        visible: seasonPopup.cacheMode
                                 ? Download.hasTask(modelData.bvid, String(modelData.cid))
                                 : (page.info && String(page.info.bvid) === String(modelData.bvid))
                        text: seasonPopup.cacheMode ? qsTr("已缓存") : qsTr("正在播放")
                        color: seasonPopup.cacheMode ? Theme.sub : Theme.pink
                        font.pixelSize: Theme.px(10)
                    }

                    MouseArea {
                        id: epMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        onClicked: {
                            if (!seasonPopup.cacheMode) {
                                seasonPopup.close()
                                if (!page.info || String(page.info.bvid) !== String(modelData.bvid))
                                    page.bvid = String(modelData.bvid)
                                return
                            }
                            var c = page.seasonChecks.slice()
                            c[index] = !c[index]
                            page.seasonChecks = c
                        }
                    }
                }
            }

            // 底部确认按钮（仅缓存模式）
            Item {
                width: parent.width
                height: seasonPopup.cacheMode ? Theme.px(58) : Theme.px(8)

                Rectangle {
                    visible: seasonPopup.cacheMode
                    width: parent.width - Theme.px(32)
                    height: Theme.px(36)
                    anchors.centerIn: parent
                    radius: height / 2
                    color: seasonPopup.checkedCount > 0 ? Theme.pink : Theme.bg
                    border.width: 1
                    border.color: seasonPopup.checkedCount > 0 ? Theme.pink : Theme.line

                    Text {
                        anchors.centerIn: parent
                        text: qsTr("缓存所选（%1）").arg(seasonPopup.checkedCount)
                        color: seasonPopup.checkedCount > 0 ? "white" : Theme.sub
                        font.pixelSize: Theme.px(12)
                    }

                    MouseArea {
                        anchors.fill: parent
                        onClicked: {
                            if (seasonPopup.checkedCount <= 0)
                                return
                            var qn = page.currentQn > 0 ? page.currentQn : Settings.quality
                            var eps = seasonPopup.episodes
                            var added = 0
                            for (var i = 0; i < eps.length; i++) {
                                if (!page.seasonChecks[i])
                                    continue
                                var ep = eps[i]
                                var cid = String(ep.cid)
                                if (Download.hasTask(ep.bvid, cid))
                                    continue  // 已在队列/已完成的不重复入队
                                Download.enqueue({
                                    bvid: ep.bvid,
                                    cid: cid,
                                    title: ep.title || "",
                                    cover: ep.cover || "",
                                    up: ep.up || "",
                                    pageTitle: ""
                                }, qn)
                                added++
                            }
                            seasonPopup.close()
                            page.showToast(added > 0 ? qsTr("已加入缓存队列 %1 集")
                                                       .arg(added) : qsTr("所选剧集均已缓存"))
                        }
                    }
                }
            }
        }
    }

    // 收藏夹分类弹窗（官方同款）：
    //   未收藏 → 勾选目标收藏夹后提交（云端 add + 本地星标）；
    //   已收藏 → 显示已勾选的收藏夹，可取消勾选移除，或点「取消收藏」一键全部移除。
    Popup {
        id: favDialog
        x: Math.max(Theme.px(12), (page.width - width) / 2)
        y: Math.max(Theme.px(40), page.height - height - Theme.px(60))
        width: Math.min(Theme.px(360), Math.max(Theme.px(280), page.width - Theme.px(24)))
        height: Theme.px(56) + favList.height + Theme.px(62)
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        padding: 0

        readonly property bool busy: Bili.favoriteActionBusy || page.favSubmitting
        readonly property int checkedCount: page.favChecks.filter(function(c) { return c }).length
        readonly property bool hasFolders: Bili.favoriteFolders.count > 0

        function isChecked(fid) {
            var fids = Bili.videoFavoriteFids
            for (var i = 0; i < fids.length; i++) {
                if (String(fids[i]) === String(fid))
                    return true
            }
            return false
        }

        function syncChecks() {
            var boxes = []
            for (var i = 0; i < Bili.favoriteFolders.count; i++)
                boxes.push(isChecked(Bili.favoriteFolders.get(i).fid))
            page.favChecks = boxes
        }

        function openForVideo() {
            syncChecks()
            open()
            if (page.info)
                Bili.loadVideoFavoriteState(page.info.bvid, Number(page.info.aid))
        }

        function toggleCheck(index) {
            var c = page.favChecks.slice()
            c[index] = !c[index]
            page.favChecks = c
        }

        function submit() {
            if (busy || !page.info || !hasFolders)
                return
            var addFids = []
            var removeFids = []
            for (var i = 0; i < Bili.favoriteFolders.count; i++) {
                var fid = Bili.favoriteFolders.get(i).fid
                var checked = !!page.favChecks[i]
                var was = isChecked(fid)
                if (checked && !was)
                    addFids.push(fid)
                else if (!checked && was)
                    removeFids.push(fid)
            }
            if (addFids.length === 0 && removeFids.length === 0) {
                close()
                return
            }
            page.favSubmitting = true
            Bili.updateVideoFavorite(Number(page.info.aid), addFids, removeFids)
        }

        function removeAll() {
            if (busy || !page.info)
                return
            var fids = Bili.videoFavoriteFids.slice()
            if (fids.length === 0) {
                close()
                return
            }
            page.favSubmitting = true
            Bili.updateVideoFavorite(Number(page.info.aid), [], fids)
        }

        background: Rectangle {
            radius: Theme.radius
            color: Theme.card
        }

        Column {
            width: parent.width
            spacing: 0

            // 标题栏
            Item {
                width: parent.width
                height: Theme.px(56)

                Column {
                    anchors.left: parent.left
                    anchors.leftMargin: Theme.px(16)
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.px(2)

                    Text {
                        text: Bili.videoFavoriteFids.length > 0
                              ? qsTr("已收藏 · 管理收藏夹") : qsTr("收藏到收藏夹")
                        color: Theme.text
                        font.pixelSize: Theme.px(14)
                        font.bold: true
                    }
                    Text {
                        width: Math.min(Theme.px(250), favDialog.width - Theme.px(80))
                        text: (page.info && page.info.title) ? page.info.title : ""
                        color: Theme.sub
                        font.pixelSize: Theme.px(10)
                        elide: Text.ElideRight
                    }
                }

                Text {
                    anchors.right: parent.right
                    anchors.rightMargin: Theme.px(14)
                    anchors.verticalCenter: parent.verticalCenter
                    text: "✕"
                    color: Theme.sub
                    font.pixelSize: Theme.px(14)

                    MouseArea {
                        anchors.fill: parent
                        anchors.margins: -Theme.px(8)
                        onClicked: favDialog.close()
                    }
                }
            }

            // 收藏夹分类列表
            ListView {
                id: favList
                width: parent.width
                height: favDialog.hasFolders
                        ? Math.min(Bili.favoriteFolders.count * Theme.px(42), Theme.px(252))
                        : Theme.px(76)
                clip: true
                model: Bili.favoriteFolders

                delegate: Rectangle {
                    width: favList.width
                    height: Theme.px(42)
                    color: favRowMouse.containsMouse ? Theme.bg : "transparent"

                    Rectangle {
                        id: favCheckbox
                        x: Theme.px(16)
                        anchors.verticalCenter: parent.verticalCenter
                        width: Theme.px(16)
                        height: Theme.px(16)
                        radius: 3
                        color: !!page.favChecks[index] ? Theme.pink : "transparent"
                        border.width: 1
                        border.color: !!page.favChecks[index] ? Theme.pink : Theme.line

                        Text {
                            anchors.centerIn: parent
                            visible: page.favChecks[index] === true
                            text: "✓"
                            color: "white"
                            font.pixelSize: Theme.px(10)
                        }
                    }

                    Text {
                        anchors.left: favCheckbox.right
                        anchors.leftMargin: Theme.px(10)
                        anchors.right: favCountText.left
                        anchors.rightMargin: Theme.px(8)
                        anchors.verticalCenter: parent.verticalCenter
                        text: model.title
                        color: Theme.text
                        font.pixelSize: Theme.px(12)
                        elide: Text.ElideRight
                    }

                    Text {
                        id: favCountText
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.px(16)
                        anchors.verticalCenter: parent.verticalCenter
                        text: model.count + qsTr(" 个视频")
                        color: Theme.sub
                        font.pixelSize: Theme.px(10)
                    }

                    MouseArea {
                        id: favRowMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: favDialog.toggleCheck(index)
                    }
                }

                // 没有云端收藏夹时的提示（同步中 / 账号下确实没有）
                Rectangle {
                    anchors.fill: parent
                    visible: !favDialog.hasFolders
                    color: "transparent"

                    Text {
                        anchors.centerIn: parent
                        width: parent.width - Theme.px(32)
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                        text: Bili.favoriteLoading ? qsTr("正在同步云端收藏夹…")
                                                  : qsTr("还没有云端收藏夹，请先在 B 站网页端创建")
                        color: Theme.sub
                        font.pixelSize: Theme.px(11)
                    }
                }
            }

            // 底部：一键取消收藏 + 确定
            Item {
                width: parent.width
                height: Theme.px(62)

                Rectangle {
                    anchors.fill: parent
                    color: Theme.bg
                }

                Text {
                    anchors.left: parent.left
                    anchors.leftMargin: Theme.px(16)
                    anchors.verticalCenter: parent.verticalCenter
                    visible: Bili.videoFavoriteFids.length > 0 && !favDialog.busy
                    text: qsTr("取消收藏")
                    color: Theme.pink
                    font.pixelSize: Theme.px(12)

                    MouseArea {
                        anchors.fill: parent
                        anchors.margins: -Theme.px(8)
                        onClicked: favDialog.removeAll()
                    }
                }

                Rectangle {
                    anchors.right: parent.right
                    anchors.rightMargin: Theme.px(16)
                    anchors.verticalCenter: parent.verticalCenter
                    width: Theme.px(104)
                    height: Theme.px(34)
                    radius: height / 2
                    color: favDialog.busy ? Theme.bg
                                          : (favDialog.hasFolders ? Theme.pink : Theme.bg)
                    border.width: favDialog.busy || !favDialog.hasFolders ? 1 : 0
                    border.color: Theme.line

                    Text {
                        anchors.centerIn: parent
                        text: favDialog.busy ? qsTr("提交中…")
                                             : (favDialog.hasFolders ? qsTr("确定") : qsTr("关闭"))
                        color: favDialog.busy || !favDialog.hasFolders ? Theme.sub : "white"
                        font.pixelSize: Theme.px(12)
                    }

                    MouseArea {
                        anchors.fill: parent
                        onClicked: {
                            if (!favDialog.hasFolders)
                                favDialog.close()
                            else
                                favDialog.submit()
                        }
                    }
                }
            }
        }
    }

    // UP 主资料卡（官方同款）：非全屏点击头像/昵称弹出
    //   主页：签名、认证、粉丝/关注、最近投稿与动态概览
    //   动态：个人空间动态流（投稿视频 / 图文 / 转发）
    //   投稿：视频 / 图文两个子分类
    Popup {
        id: upCardPopup
        x: Math.max(0, (page.width - width) / 2)
        y: Math.max(0, page.height - height)
        width: Math.min(Theme.px(560), page.width)
        height: Math.min(Theme.px(620), Math.max(Theme.px(360), page.height - Theme.px(24)))
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        padding: 0

        property int tab: 0        // 0 主页 / 1 动态 / 2 投稿
        property int subTab: 0     // 投稿下：0 视频 / 1 图文
        readonly property var card: Bili.upCardInfo || ({})

        function openWith() {
            if (page.fullscreen || !page.info)
                return
            tab = 0
            subTab = 0
            open()
            Bili.loadUpCard(Number(page.info.ownerMid || 0),
                            page.info.ownerName || "",
                            page.info.ownerFace || "")
        }

        function openVideo(bvid) {
            if (!bvid)
                return
            upCardPopup.close()
            page.bvid = String(bvid)
        }

        function openLink(url) {
            if (!url)
                return
            Qt.openUrlExternally(url)
        }

        background: Rectangle {
            color: Theme.card
            radius: Theme.radius
        }

        Column {
            anchors.fill: parent
            spacing: 0

            // 顶部资料头：头像 / 昵称 / 认证 / 签名 / 关注按钮
            Item {
                id: upHeader
                width: parent.width
                height: Theme.px(104)

                Row {
                    anchors.fill: parent
                    anchors.leftMargin: Theme.px(16)
                    anchors.rightMargin: Theme.px(16)
                    anchors.topMargin: Theme.px(16)
                    anchors.bottomMargin: Theme.px(12)
                    spacing: Theme.px(12)

                    RoundedImage {
                        width: Theme.px(60)
                        height: Theme.px(60)
                        radius: width / 2
                        anchors.verticalCenter: parent.verticalCenter
                        placeholder: Theme.pinkSoft
                        source: upCardPopup.card.face
                                ? Bili.cover(upCardPopup.card.face, 128) : ""
                    }

                    Column {
                        anchors.verticalCenter: parent.verticalCenter
                        width: Math.max(0, parent.width - Theme.px(60)
                                        - Theme.px(12) - upFollowBtn.width - Theme.px(12))
                        spacing: Theme.px(3)

                        Row {
                            width: parent.width
                            spacing: Theme.px(6)

                            Text {
                                text: upCardPopup.card.name || page.info.ownerName || qsTr("UP主")
                                color: Theme.text
                                font.pixelSize: Theme.px(15)
                                font.bold: true
                                elide: Text.ElideRight
                                maximumLineCount: 1
                            }

                            Rectangle {
                                visible: upCardPopup.card.level > 0
                                width: Theme.px(30)
                                height: Theme.px(15)
                                radius: Theme.px(3)
                                color: Theme.pinkSoft
                                Text {
                                    anchors.centerIn: parent
                                    text: "LV" + upCardPopup.card.level
                                    color: Theme.pink
                                    font.pixelSize: Theme.px(9)
                                    font.bold: true
                                }
                            }
                        }

                        Text {
                            width: parent.width
                            visible: !!(upCardPopup.card.official || upCardPopup.card.vip)
                            text: upCardPopup.card.official || upCardPopup.card.vip || ""
                            color: Theme.pink
                            font.pixelSize: Theme.px(10)
                            elide: Text.ElideRight
                        }

                        Text {
                            width: parent.width
                            text: upCardPopup.card.sign
                                  || ((page.info.tname || "") + " · " + (page.info.like || "0") + " 赞")
                            color: Theme.sub
                            font.pixelSize: Theme.px(10)
                            elide: Text.ElideRight
                            maximumLineCount: 1
                        }

                        Row {
                            spacing: Theme.px(12)
                            Text {
                                text: qsTr("关注 %1").arg(upCardPopup.card.following || "-")
                                color: Theme.faint
                                font.pixelSize: Theme.px(10)
                            }
                            Text {
                                text: qsTr("粉丝 %1").arg(upCardPopup.card.follower || "-")
                                color: Theme.faint
                                font.pixelSize: Theme.px(10)
                            }
                        }
                    }

                    Rectangle {
                        id: upFollowBtn
                        width: Theme.px(70)
                        height: Theme.px(30)
                        radius: height / 2
                        anchors.verticalCenter: parent.verticalCenter
                        color: Bili.upFollowed ? Theme.card : Theme.pink
                        border.width: 1
                        border.color: Bili.upFollowed ? Theme.line : Theme.pink
                        opacity: Bili.interactionBusy ? 0.6 : 1.0

                        Text {
                            anchors.centerIn: parent
                            text: Bili.upFollowed ? qsTr("已关注") : qsTr("+ 关注")
                            color: Bili.upFollowed ? Theme.sub : "white"
                            font.pixelSize: Theme.px(11)
                        }

                        MouseArea {
                            anchors.fill: parent
                            onClicked: {
                                if (!Account.loggedIn) {
                                    page.showToast(qsTr("请先登录"))
                                    return
                                }
                                var mid = Number(upCardPopup.card.mid || page.info.ownerMid || 0)
                                if (mid <= 0)
                                    return
                                Bili.toggleUpFollow(mid)
                            }
                        }
                    }
                }

                Text {
                    anchors.right: parent.right
                    anchors.rightMargin: Theme.px(12)
                    anchors.top: parent.top
                    anchors.topMargin: Theme.px(5)
                    text: "✕"
                    color: Theme.sub
                    font.pixelSize: Theme.px(13)

                    MouseArea {
                        anchors.fill: parent
                        anchors.margins: -Theme.px(8)
                        onClicked: upCardPopup.close()
                    }
                }
            }

            // 一级导航：主页 / 动态 / 投稿
            Rectangle {
                id: upTabBar
                width: parent.width
                height: Theme.px(40)
                color: "transparent"

                Row {
                    anchors.fill: parent
                    anchors.leftMargin: Theme.px(16)
                    spacing: Theme.px(24)

                    Repeater {
                        model: [qsTr("主页"), qsTr("动态"), qsTr("投稿")]
                        Item {
                            width: Theme.px(52)
                            height: parent.height

                            Text {
                                anchors.centerIn: parent
                                text: modelData
                                color: upCardPopup.tab === index ? Theme.pink : Theme.sub
                                font.pixelSize: Theme.px(13)
                                font.bold: upCardPopup.tab === index
                            }

                            Rectangle {
                                anchors.bottom: parent.bottom
                                anchors.horizontalCenter: parent.horizontalCenter
                                width: Theme.px(20)
                                height: Theme.px(2)
                                radius: 1
                                color: Theme.pink
                                visible: upCardPopup.tab === index
                            }

                            MouseArea {
                                anchors.fill: parent
                                onClicked: {
                                    upCardPopup.tab = index
                                    if (index === 2)
                                        upCardPopup.subTab = 0
                                }
                            }
                        }
                    }
                }

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: 1
                    color: Theme.line
                }
            }

            // 投稿子分类：视频 / 图文
            Rectangle {
                id: upSubTabBar
                visible: upCardPopup.tab === 2
                width: parent.width
                height: visible ? Theme.px(34) : 0
                color: Theme.bg

                Row {
                    anchors.fill: parent
                    anchors.leftMargin: Theme.px(16)
                    spacing: Theme.px(10)

                    Repeater {
                        model: [qsTr("视频"), qsTr("图文")]
                        Rectangle {
                            width: Theme.px(56)
                            height: Theme.px(24)
                            anchors.verticalCenter: parent.verticalCenter
                            radius: height / 2
                            color: upCardPopup.subTab === index ? Theme.pinkSoft : "transparent"
                            border.width: upCardPopup.subTab === index ? 1 : 0
                            border.color: Theme.pink

                            Text {
                                anchors.centerIn: parent
                                text: modelData
                                color: upCardPopup.subTab === index ? Theme.pink : Theme.sub
                                font.pixelSize: Theme.px(11)
                                font.bold: upCardPopup.subTab === index
                            }

                            MouseArea {
                                anchors.fill: parent
                                onClicked: upCardPopup.subTab = index
                            }
                        }
                    }
                }
            }

            // 内容区
            Item {
                width: parent.width
                height: Math.max(0, upCardPopup.height - upHeader.height
                                 - upTabBar.height - upSubTabBar.height)

                // 主页概览
                Flickable {
                    id: upHomeView
                    visible: upCardPopup.tab === 0
                    anchors.fill: parent
                    contentHeight: upHomeColumn.height
                    clip: true

                    Column {
                        id: upHomeColumn
                        width: parent.width
                        spacing: Theme.px(10)

                        Item { width: 1; height: Theme.px(4) }

                        Text {
                            anchors.left: parent.left
                            anchors.leftMargin: Theme.px(16)
                            anchors.right: parent.right
                            anchors.rightMargin: Theme.px(16)
                            visible: !!(upCardPopup.card.sign || upCardPopup.card.official
                                        || upCardPopup.card.vip)
                            text: upCardPopup.card.sign || ""
                            color: Theme.text
                            font.pixelSize: Theme.px(12)
                            wrapMode: Text.Wrap
                        }

                        Rectangle {
                            anchors.left: parent.left
                            anchors.leftMargin: Theme.px(16)
                            anchors.right: parent.right
                            anchors.rightMargin: Theme.px(16)
                            height: Theme.px(1)
                            color: Theme.line
                        }

                        Text {
                            anchors.left: parent.left
                            anchors.leftMargin: Theme.px(16)
                            text: qsTr("最近投稿")
                            color: Theme.text
                            font.pixelSize: Theme.px(12)
                            font.bold: true
                        }

                        Column {
                            anchors.left: parent.left
                            anchors.leftMargin: Theme.px(16)
                            anchors.right: parent.right
                            anchors.rightMargin: Theme.px(16)
                            spacing: Theme.px(6)

                            Repeater {
                                model: Bili.upCardVideos.slice(0, 4)
                                Rectangle {
                                    width: parent.width
                                    height: Theme.px(52)
                                    radius: Theme.radiusSmall
                                    color: Theme.bg

                                    Row {
                                        anchors.fill: parent
                                        anchors.margins: Theme.px(6)
                                        spacing: Theme.px(8)

                                        RoundedImage {
                                            width: Theme.px(62)
                                            height: Theme.px(40)
                                            radius: Theme.px(4)
                                            anchors.verticalCenter: parent.verticalCenter
                                            source: modelData.cover ? Bili.cover(modelData.cover, 160) : ""
                                        }

                                        Column {
                                            anchors.verticalCenter: parent.verticalCenter
                                            width: Math.max(0, parent.width - Theme.px(62)
                                                            - Theme.px(8))
                                            spacing: Theme.px(3)
                                            Text {
                                                width: parent.width
                                                text: modelData.title || ""
                                                color: Theme.text
                                                font.pixelSize: Theme.px(11)
                                                elide: Text.ElideRight
                                                maximumLineCount: 1
                                            }
                                            Text {
                                                text: (modelData.play || "") + " 播放   "
                                                      + (modelData.duration || "")
                                                color: Theme.faint
                                                font.pixelSize: Theme.px(10)
                                            }
                                        }
                                    }

                                    MouseArea {
                                        anchors.fill: parent
                                        onClicked: upCardPopup.openVideo(modelData.bvid)
                                    }
                                }
                            }

                            Text {
                                visible: Bili.upCardVideos.length === 0 && !Bili.upCardLoading
                                text: qsTr("暂无投稿视频")
                                color: Theme.faint
                                font.pixelSize: Theme.px(11)
                            }
                        }

                        Text {
                            anchors.left: parent.left
                            anchors.leftMargin: Theme.px(16)
                            text: qsTr("最近动态")
                            color: Theme.text
                            font.pixelSize: Theme.px(12)
                            font.bold: true
                        }

                        Column {
                            anchors.left: parent.left
                            anchors.leftMargin: Theme.px(16)
                            anchors.right: parent.right
                            anchors.rightMargin: Theme.px(16)
                            spacing: Theme.px(8)

                            Repeater {
                                model: Bili.upCardDynamics.slice(0, 2)
                                Rectangle {
                                    width: parent.width
                                    height: Theme.px(54)
                                    radius: Theme.radiusSmall
                                    color: Theme.bg

                                    Column {
                                        anchors.fill: parent
                                        anchors.margins: Theme.px(8)
                                        spacing: Theme.px(3)
                                        Text {
                                            width: parent.width
                                            text: modelData.title || modelData.text
                                                  || qsTr("分享了动态")
                                            color: Theme.text
                                            font.pixelSize: Theme.px(11)
                                            elide: Text.ElideRight
                                            maximumLineCount: 1
                                        }
                                        Text {
                                            width: parent.width
                                            text: (modelData.time || "") + "   ·   "
                                                  + (modelData.bvid ? qsTr("点击观看视频")
                                                                    : qsTr("查看详情"))
                                            color: Theme.faint
                                            font.pixelSize: Theme.px(10)
                                        }
                                    }

                                    MouseArea {
                                        anchors.fill: parent
                                        onClicked: modelData.bvid
                                                   ? upCardPopup.openVideo(modelData.bvid)
                                                   : upCardPopup.openLink(modelData.url)
                                    }
                                }
                            }

                            Text {
                                visible: Bili.upCardDynamics.length === 0 && !Bili.upCardLoading
                                text: qsTr("暂无动态")
                                color: Theme.faint
                                font.pixelSize: Theme.px(11)
                            }
                        }

                        Item { width: 1; height: Theme.px(12) }
                    }
                }

                // 动态流
                ListView {
                    id: upDynamicView
                    visible: upCardPopup.tab === 1
                    anchors.fill: parent
                    model: Bili.upCardDynamics
                    clip: true
                    spacing: Theme.px(8)
                    topMargin: Theme.px(8)
                    bottomMargin: Theme.px(16)

                    delegate: Rectangle {
                        id: upDynDelegate
                        property var dynData: modelData
                        width: upDynamicView.width - Theme.px(24)
                        x: Theme.px(12)
                        height: upDynColumn.height + Theme.px(14)
                        radius: Theme.radiusSmall
                        color: Theme.bg

                        Column {
                            id: upDynColumn
                            anchors.top: parent.top
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.margins: Theme.px(8)
                            spacing: Theme.px(6)

                            Text {
                                width: parent.width
                                text: model.time || ""
                                color: Theme.faint
                                font.pixelSize: Theme.px(10)
                            }

                            Text {
                                width: parent.width
                                visible: !!model.text
                                text: model.text
                                color: Theme.text
                                font.pixelSize: Theme.px(11)
                                wrapMode: Text.Wrap
                                maximumLineCount: 3
                                elide: Text.ElideRight
                            }

                            // 带视频卡的动态
                            Row {
                                visible: !!model.bvid
                                width: parent.width
                                height: Theme.px(58)
                                spacing: Theme.px(8)

                                RoundedImage {
                                    width: Theme.px(80)
                                    height: Theme.px(58)
                                    radius: Theme.px(4)
                                    source: model.cover ? Bili.cover(model.cover, 200) : ""
                                }

                                Column {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: Math.max(0, parent.width - Theme.px(80) - Theme.px(8))
                                    spacing: Theme.px(4)
                                    Text {
                                        width: parent.width
                                        text: model.title || ""
                                        color: Theme.text
                                        font.pixelSize: Theme.px(11)
                                        elide: Text.ElideRight
                                        maximumLineCount: 2
                                        wrapMode: Text.Wrap
                                    }
                                    Text {
                                        text: (model.play || "") + " 播放   " + (model.duration || "")
                                        color: Theme.faint
                                        font.pixelSize: Theme.px(10)
                                    }
                                }
                            }

                            // 图文动态图片（最多 3 张）
                            Row {
                                visible: !model.bvid && model.images && model.images.length > 0
                                width: parent.width
                                height: Theme.px(64)
                                spacing: Theme.px(4)

                                Repeater {
                                    model: (upDynDelegate.dynData.images || []).slice(0, 3)
                                    RoundedImage {
                                        width: (parent.width - Theme.px(8)) / 3
                                        height: Theme.px(64)
                                        radius: Theme.px(4)
                                        source: modelData ? Bili.cover(modelData, 220) : ""
                                    }
                                }
                            }

                            Text {
                                visible: !!model.likes || !!model.comments
                                text: qsTr("赞 %1   ·   评论 %2").arg(model.likes || "0")
                                                                .arg(model.comments || "0")
                                color: Theme.faint
                                font.pixelSize: Theme.px(10)
                            }
                        }

                        MouseArea {
                            anchors.fill: parent
                            onClicked: model.bvid ? upCardPopup.openVideo(model.bvid)
                                                  : upCardPopup.openLink(model.url)
                        }
                    }

                    Text {
                        anchors.centerIn: parent
                        visible: Bili.upCardDynamics.length === 0 && !Bili.upCardLoading
                        text: Bili.upCardError || qsTr("暂无动态")
                        color: Theme.faint
                        font.pixelSize: Theme.px(12)
                    }
                }

                // 投稿 · 视频
                ListView {
                    id: upVideoView
                    visible: upCardPopup.tab === 2 && upCardPopup.subTab === 0
                    anchors.fill: parent
                    model: Bili.upCardVideos
                    clip: true
                    spacing: Theme.px(8)
                    topMargin: Theme.px(8)
                    bottomMargin: Theme.px(16)

                    delegate: Rectangle {
                        width: upVideoView.width - Theme.px(24)
                        x: Theme.px(12)
                        height: Theme.px(70)
                        radius: Theme.radiusSmall
                        color: Theme.bg

                        Row {
                            anchors.fill: parent
                            anchors.margins: Theme.px(6)
                            spacing: Theme.px(8)

                            RoundedImage {
                                width: Theme.px(90)
                                height: Theme.px(58)
                                radius: Theme.px(4)
                                anchors.verticalCenter: parent.verticalCenter
                                source: model.cover ? Bili.cover(model.cover, 200) : ""
                            }

                            Column {
                                anchors.verticalCenter: parent.verticalCenter
                                width: Math.max(0, parent.width - Theme.px(90) - Theme.px(8))
                                spacing: Theme.px(5)
                                Text {
                                    width: parent.width
                                    text: model.title || ""
                                    color: Theme.text
                                    font.pixelSize: Theme.px(11)
                                    elide: Text.ElideRight
                                    maximumLineCount: 2
                                    wrapMode: Text.Wrap
                                }
                                Text {
                                    text: (model.play || "") + " 播放   " + (model.danmaku || "")
                                          + " 弹幕   " + (model.duration || "")
                                    color: Theme.faint
                                    font.pixelSize: Theme.px(10)
                                }
                            }
                        }

                        MouseArea {
                            anchors.fill: parent
                            onClicked: upCardPopup.openVideo(model.bvid)
                        }
                    }

                    Text {
                        anchors.centerIn: parent
                        visible: Bili.upCardVideos.length === 0 && !Bili.upCardLoading
                        text: qsTr("暂无投稿视频")
                        color: Theme.faint
                        font.pixelSize: Theme.px(12)
                    }
                }

                // 投稿 · 图文
                ListView {
                    id: upArticleView
                    visible: upCardPopup.tab === 2 && upCardPopup.subTab === 1
                    anchors.fill: parent
                    model: Bili.upCardArticles
                    clip: true
                    spacing: Theme.px(8)
                    topMargin: Theme.px(8)
                    bottomMargin: Theme.px(16)

                    delegate: Rectangle {
                        width: upArticleView.width - Theme.px(24)
                        x: Theme.px(12)
                        height: Theme.px(86)
                        radius: Theme.radiusSmall
                        color: Theme.bg

                        Row {
                            anchors.fill: parent
                            anchors.margins: Theme.px(6)
                            spacing: Theme.px(8)

                            Column {
                                anchors.verticalCenter: parent.verticalCenter
                                width: Math.max(0, parent.width - (model.cover ? Theme.px(78) : 0)
                                                - (model.cover ? Theme.px(8) : 0))
                                spacing: Theme.px(4)

                                Text {
                                    width: parent.width
                                    text: model.title || ""
                                    color: Theme.text
                                    font.pixelSize: Theme.px(11)
                                    font.bold: true
                                    elide: Text.ElideRight
                                    maximumLineCount: 1
                                }
                                Text {
                                    width: parent.width
                                    text: model.text || ""
                                    color: Theme.sub
                                    font.pixelSize: Theme.px(10)
                                    elide: Text.ElideRight
                                    maximumLineCount: 2
                                    wrapMode: Text.Wrap
                                }
                                Text {
                                    text: (model.time ? model.time + "   ·   " : "")
                                          + qsTr("赞 %1").arg(model.likes || "0")
                                    color: Theme.faint
                                    font.pixelSize: Theme.px(10)
                                }
                            }

                            RoundedImage {
                                visible: !!model.cover
                                width: Theme.px(78)
                                height: Theme.px(72)
                                radius: Theme.px(4)
                                anchors.verticalCenter: parent.verticalCenter
                                source: model.cover ? Bili.cover(model.cover, 200) : ""
                            }
                        }

                        MouseArea {
                            anchors.fill: parent
                            onClicked: upCardPopup.openLink(model.url)
                        }
                    }

                    Text {
                        anchors.centerIn: parent
                        visible: Bili.upCardArticles.length === 0 && !Bili.upCardLoading
                        text: Bili.upCardError || qsTr("暂无图文投稿")
                        color: Theme.faint
                        font.pixelSize: Theme.px(12)
                    }
                }

                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.top: parent.top
                    anchors.topMargin: Theme.px(6)
                    visible: Bili.upCardLoading
                    text: qsTr("加载中…")
                    color: Theme.sub
                    font.pixelSize: Theme.px(11)
                }
            }
        }
    }

    // 键盘 / 车机遥控
    focus: true

    Keys.onPressed: (event) => {
        if (event.key === Qt.Key_Space) {
            page.togglePlay()
            event.accepted = true
        } else if (event.key === Qt.Key_Left) {
            page.seekTo(page.posMs - 10000)
            event.accepted = true
        } else if (event.key === Qt.Key_Right) {
            page.seekTo(page.posMs + 10000)
            event.accepted = true
        } else if (event.key === Qt.Key_F) {
            // 主流播放器的习惯：F 切全屏。Esc / 返回键由 Main.qml 统一处理
            page.toggleFullscreen()
            event.accepted = true
        } else if (event.key === Qt.Key_MediaNext) {
            page.nextPlayback()
            event.accepted = true
        } else if (event.key === Qt.Key_MediaPrevious) {
            page.prevPlayback()
            event.accepted = true
        } else if (event.key === Qt.Key_MediaPlay) {
            page.playIfPaused()
            event.accepted = true
        } else if (event.key === Qt.Key_MediaPause) {
            page.pausePlayback()
            event.accepted = true
        } else if (event.key === Qt.Key_MediaTogglePlayPause) {
            page.togglePlayback()
            event.accepted = true
        }
        // Back / Escape 统一交给 Main.qml 的 overlay.Keys.onReleased 处理，
        // 这里再 pop 一次会把嵌套页面连续弹掉两层。
    }

    // 硬解看门狗：部分模拟器/ROM 的 MediaCodec（逍遥的假 OMX.qcom）对高度
    // 非 16 倍数的流（B 站「电影比例」转码很常见，如 1280x580）解不出帧——
    // 不报错、音频正常、画面全黑。这里在「已缓冲 + 播放中」状态下轮询
    // VideoOutput 收到的视频帧数，连续 6 秒少于 6 帧即判定硬解损坏：
    // 持久化标记 + 重启应用，下次启动进程级禁用硬解走软解
    // （QT_FFMPEG_DECODING_HW_DEVICE_TYPES 在 Qt 进程内只读一次，改不动运行时）。
    // 真机硬解帧率正常永远不会触发；标记生效后看门狗不再启用，避免软解慢机误伤。
    Timer {
        id: hwWatchdog
        interval: 2000
        repeat: true
        running: Platform.isAndroid
                 && !Platform.hwDecodeDisabled
                 && player.playbackState === MediaPlayer.PlayingState
                 && page.durMs > 0
                 && page.posMs > 0
        property int windowMs: 0
        property int framesInWindow: 0
        onRunningChanged: {
            windowMs = 0
            framesInWindow = 0
            Platform.takeVideoFrameCount()
        }
        onTriggered: {
            framesInWindow += Platform.takeVideoFrameCount()
            windowMs += interval
            if (windowMs >= 6000) {
                if (framesInWindow < 6) {
                    running = false
                    page.showToast(qsTr("检测到硬解码异常，已切换软解码，正在重启…"))
                    Platform.markHwDecodeBroken()
                    return
                }
                windowMs = 0
                framesInWindow = 0
            }
        }
    }

    // 流卡死看门狗：代理层已先做「上游 12s 静默检测 + 备用 CDN / Range 无缝续传」，
    // 因此播放器层把首次干预放宽到 18s（给代理自愈留出窗口，避免 seek 抢跑打断它）。
    // 另外补齐两类原看门狗盲区：
    //   A. FFmpeg 报错后 playbackState 掉到 StoppedState（非 EndOfMedia）——原看门狗
    //      只在 PlayingState 工作，掉出播放态后永远不再救，只能用户手动重连；
    //   B. DASH 音轨独自死掉——主视频位置仍在前进，由 audio 错误回调与音轨状态恢复接管。
    // 所有自动恢复都以 page.expectPlaying 为前提，主动暂停/切后台最小化暂停/音频焦点
    // 丢失/耳机拔出暂停均不会误触发重连。
    Timer {
        id: stallWatchdog
        interval: 2000
        repeat: true
        running: true
        property int stuckMs: 0
        property int lastPos: 0
        property int stallLevel: 0
        onTriggered: {
            if (page.recovering) {
                stuckMs = 0
                lastPos = page.posMs
                stallLevel = 0
                page.stoppedStuckMs = 0
                return
            }
            if (player.playbackState !== MediaPlayer.PlayingState) {
                stuckMs = 0
                lastPos = page.posMs
                stallLevel = 0
                if (page.expectPlaying && page.localFile === ""
                        && page.durMs > 0 && page.bvid !== ""
                        && player.mediaStatus !== MediaPlayer.EndOfMedia) {
                    page.stoppedStuckMs += interval
                    if (page.stoppedStuckMs >= 3000) {
                        page.stoppedStuckMs = 0
                        page.startRecoverCycle("unexpected-stopped:" + player.mediaStatus)
                    }
                } else {
                    page.stoppedStuckMs = 0
                }
                return
            }
            page.stoppedStuckMs = 0
            const posMoved = (page.posMs !== lastPos)
            if (page.durMs <= 0 || page.posMs <= 0 || posMoved) {
                lastPos = page.posMs
                stuckMs = 0
                if (posMoved)
                    stallLevel = 0
                return
            }
            stuckMs += interval
            const threshold = (stallLevel === 0) ? 12000 : 10000
            if (stuckMs < threshold)
                return
            stuckMs = 0
            stallLevel++
            console.warn("[player] 流停滞自救 level=" + stallLevel
                         + " status=" + player.mediaStatus
                         + " @" + Math.round(page.posMs / 1000) + "s")
            if (stallLevel === 1) {
                player.setPosition(page.posMs)
                if (page.dashAudio && audioPlayer.source.toString() !== "")
                    audioPlayer.setPosition(page.posMs)
            } else {
                stallLevel = 0
                page.startRecoverCycle("stall-timeout")
            }
        }
    }

    Timer {
        id: recoverGuardTimer
        interval: 25000
        repeat: false
        onTriggered: {
            if (!page.recovering)
                return
            console.warn("[player] 恢复装载超时，继续重试")
            page.recovering = false
            page.startRecoverCycle("recover-timeout")
        }
    }

    Timer {
        id: recoverRetryTimer
        interval: 3000
        repeat: false
        onTriggered: {
            if (page.expectPlaying && !page.recovering && page.localFile === "")
                page.startRecoverCycle("retry-timer")
        }
    }

    Timer {
        id: recoverResetTimer
        interval: 20000
        repeat: false
        onTriggered: page.recoverAttempts = 0
    }

    function schedulePlayUrlRetry() {
        if (page.localFile !== "" || !page.expectPlaying)
            return
        recoverRetryTimer.interval = 3000
        recoverRetryTimer.restart()
    }

    function startRecoverCycle(reasonText) {
        if (page.localFile !== "" || page.recovering)
            return
        // 前 6 次尝试用 >=3s 的紧凑间隔；仍失败（例如断网持续数十秒/数分钟）
        // 绝不关闭 expectPlaying 放弃（否则网络恢复后也必须手动点播放），
        // 而是降为 15s 一次的慢速守候重试，直到网络恢复自动续播。
        // 稳定播放 20s 后由 recoverResetTimer 清零计数，重新回到紧凑档。
        const slowMode = page.recoverAttempts >= 6
        const minGapMs = slowMode ? 15000 : 3000
        const now = Date.now()
        if (now - page.lastRecoverAt < minGapMs) {
            recoverRetryTimer.interval = Math.max(500, minGapMs - (now - page.lastRecoverAt))
            recoverRetryTimer.restart()
            return
        }
        page.lastRecoverAt = now
        page.recoverAttempts++
        page.recovering = true
        recoverGuardTimer.restart()
        console.warn("[player] 触发断流自动恢复 #" + page.recoverAttempts
                     + (slowMode ? "（慢速守候，不放弃）" : "") + "：" + reasonText)
        reloadPlayUrlFromStall()
    }

    function onPlayerStreamError(kind, errorString) {
        console.warn("[player]", kind, "流错误:", errorString,
                     "state=", player.playbackState, "expect=", page.expectPlaying)
        // 主动暂停 / 切集清空 source / 本地文件播放时不做网络重连
        if (page.localFile !== "" || !page.expectPlaying)
            return
        if (String(player.source).length === 0 && !page.recovering)
            return
        startRecoverCycle(kind + ":" + errorString)
    }

    function reloadFromStall() {
        if (page.localFile !== "") {
            if (page.expectPlaying)
                player.play()
            return
        }
        reloadPlayUrlFromStall()
    }

    // 重解析最新播放地址（同时让代理拿到新的主/备 CDN 列表），从断点续播。
    function reloadPlayUrlFromStall() {
        console.warn("[player] 重解析播放地址续播 @" + Math.round(posMs / 1000) + "s")
        showToast(qsTr("网络中断，正在自动恢复…"))
        const resume = Math.max(0, posMs - 1000) // 回退 1 秒衔接断点
        page.recovering = true
        page.expectPlaying = true
        recoverGuardTimer.restart()
        player.stop()
        player.source = ""
        audioPlayer.stop()
        audioPlayer.source = ""
        posMs = resume
        pendingSeek = resume
        if (localFile === "" && info && pages && pages.length > 0)
            Bili.resolvePlay(bvid, pages[pageIndex].cid, Settings.quality)
        else {
            page.recovering = false
            recoverGuardTimer.stop()
        }
    }

    Component.onCompleted: {
        forceActiveFocus()
        Platform.startVideoFrameWatch(videoOut)
    }
}
