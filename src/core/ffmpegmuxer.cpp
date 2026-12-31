#include "ffmpegmuxer.h"

#include "logger.h"

#include <QFile>
#include <QFileInfo>
#include <QIODevice>

#ifndef BILI_HAVE_FFMPEG

bool FfmpegMuxer::available() { return false; }

FfmpegMuxer::Result FfmpegMuxer::merge(const QString &, const QString &, const QString &,
                                       std::shared_ptr<std::atomic_bool>)
{
    return {false, QStringLiteral("当前构建未内置 FFmpeg，无法合并 DASH 音轨")};
}

#else

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/error.h>
#include <libavutil/mem.h>
}

#include <cerrno>
#include <cstdio>
#include <mutex>

namespace {

constexpr int kIoBufferSize = 64 * 1024;

QString ffError(int err)
{
    char buf[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(err, buf, sizeof(buf));
    return QString::fromLatin1(buf);
}

// FFmpeg 6.x 的 av_register_all() 已移除，网络也不需要；这里的初始化只做一次。
void ensureInit()
{
    static std::once_flag once;
    std::call_once(once, [] {
        av_log_set_level(AV_LOG_ERROR);
        fprintf(stderr, "[ffmpeg] 内置 remux 就绪（mov=%s mp4=%s）\n",
                av_find_input_format("mov") ? "yes" : "no",
                av_guess_format("mp4", nullptr, nullptr) ? "yes" : "no");
    });
}

// 下面三个回调把 FFmpeg 的文件 IO 交给 QFile：
// 1. Windows 下 MinGW/FFmpeg 的 fopen 走 ANSI 代码页，中文路径会乱码；
// 2. QFile 使用 Qt 的 UTF-16 路径转换，中文/空格/特殊字符都安全；
// 3. mp4 muxer 需要可 seek 的输出，QFile 的 seek 正好满足。
// 自定义 AVIOContext 没有公开 interrupt_callback 字段，FFmpeg 每次读写都会调
// 这三个回调，因此取消标志直接放在回调里检查并返回 AVERROR_EXIT 立即中断。
namespace {

struct QFileIo;

int readPacket(void *opaque, uint8_t *buf, int bufSize);
int writePacket(void *opaque, uint8_t *buf, int bufSize);
int64_t seekFile(void *opaque, int64_t offset, int whence);

struct QFileIo {
    QFile file;
    AVIOContext *io = nullptr;
    std::atomic_bool *cancelFlagPtr = nullptr;

    QFileIo() = default;
    QFileIo(const QFileIo &) = delete;
    QFileIo &operator=(const QFileIo &) = delete;

    ~QFileIo()
    {
        if (io) {
            // 自定义 AVIOContext 由调用方释放；buffer 是 avio_alloc_context 接管的。
            av_freep(&io->buffer);
            av_freep(&io);
        }
    }

    bool open(const QString &path, QIODevice::OpenMode mode, bool write, QString *error)
    {
        file.setFileName(path);
        if (!file.open(mode)) {
            *error = QStringLiteral("打开 %1 失败：%2")
                         .arg(QFileInfo(path).fileName(), file.errorString());
            return false;
        }

        auto *buffer = static_cast<unsigned char *>(av_malloc(kIoBufferSize));
        if (!buffer) {
            *error = QStringLiteral("分配 FFmpeg IO 缓冲失败");
            return false;
        }

        io = avio_alloc_context(buffer, kIoBufferSize, write ? 1 : 0, this,
                                write ? nullptr : readPacket,
                                write ? writePacket : nullptr,
                                seekFile);
        if (!io) {
            av_freep(&buffer);
            *error = QStringLiteral("创建 FFmpeg IO 上下文失败");
            return false;
        }
        io->seekable = 1;
        return true;
    }

    int error() const { return io ? io->error : 0; }
};

bool cancelled(const QFileIo *c)
{
    return c->cancelFlagPtr && c->cancelFlagPtr->load(std::memory_order_relaxed);
}

int readPacket(void *opaque, uint8_t *buf, int bufSize)
{
    auto *ctx = static_cast<QFileIo *>(opaque);
    if (cancelled(ctx))
        return AVERROR_EXIT;
    const qint64 n = ctx->file.read(reinterpret_cast<char *>(buf), bufSize);
    if (n > 0)
        return static_cast<int>(n);
    if (n == 0)
        return AVERROR_EOF; // 文件读完必须返回 EOF，否则 demuxer 会把 0 当成重试/无效
    return AVERROR(EIO);
}

int writePacket(void *opaque, uint8_t *buf, int bufSize)
{
    auto *ctx = static_cast<QFileIo *>(opaque);
    if (cancelled(ctx))
        return AVERROR_EXIT;
    const char *p = reinterpret_cast<const char *>(buf);
    int left = bufSize;
    while (left > 0) {
        if (cancelled(ctx))
            return AVERROR_EXIT;
        const qint64 n = ctx->file.write(p, left);
        if (n <= 0)
            return AVERROR(EIO);
        p += n;
        left -= static_cast<int>(n);
    }
    return bufSize;
}

int64_t seekFile(void *opaque, int64_t offset, int whence)
{
    auto *ctx = static_cast<QFileIo *>(opaque);
    QFile *file = &ctx->file;
    const int w = whence & ~AVSEEK_FORCE;
    if (w == AVSEEK_SIZE)
        return static_cast<int64_t>(file->size());

    qint64 target = offset;
    if (w == SEEK_CUR)
        target = file->pos() + offset;
    else if (w == SEEK_END)
        target = file->size() + offset;
    else if (w != SEEK_SET)
        return AVERROR(EINVAL);
    if (target < 0)
        return AVERROR(EINVAL);

    if (!file->seek(target))
        return AVERROR(EIO);
    return static_cast<int64_t>(file->pos());
}

} // namespace

struct Input {
    QFileIo io;
    AVFormatContext *ctx = nullptr;
    int stream = -1;

    Input() = default;
    Input(const Input &) = delete;
    Input &operator=(const Input &) = delete;

    ~Input()
    {
        if (ctx)
            avformat_close_input(&ctx);
    }
};

struct Output {
    QFileIo io;
    AVFormatContext *ctx = nullptr;

    Output() = default;
    Output(const Output &) = delete;
    Output &operator=(const Output &) = delete;

    ~Output()
    {
        if (ctx)
            avformat_free_context(ctx);
    }
};

bool openInput(Input &in, const QString &path, AVMediaType type, QString *error)
{
    if (!in.io.open(path, QIODevice::ReadOnly, false, error))
        return false;

    // DASH 分片是 fMP4，直接指定 mov demuxer，省掉探测阶段对文件名的依赖。
    const AVInputFormat *format = av_find_input_format("mov");
    if (!format) {
        *error = QStringLiteral("当前 FFmpeg 未内置 mov demuxer");
        return false;
    }

    in.ctx = avformat_alloc_context();
    if (!in.ctx) {
        *error = QStringLiteral("分配输入上下文失败");
        return false;
    }
    in.ctx->pb = in.io.io;
    in.ctx->flags |= AVFMT_FLAG_CUSTOM_IO;

    int ret = avformat_open_input(&in.ctx, nullptr, format, nullptr);
    if (ret < 0) {
        if (in.io.cancelFlagPtr && in.io.cancelFlagPtr->load(std::memory_order_relaxed)) {
            *error = QStringLiteral("已取消合并");
            return false;
        }
        *error = QStringLiteral("打开 %1 失败：%2")
                     .arg(QFileInfo(path).fileName(), ffError(ret));
        return false;
    }
    ret = avformat_find_stream_info(in.ctx, nullptr);
    if (ret < 0) {
        if (in.io.cancelFlagPtr && in.io.cancelFlagPtr->load(std::memory_order_relaxed)) {
            *error = QStringLiteral("已取消合并");
            return false;
        }
        *error = QStringLiteral("读取 %1 流信息失败：%2")
                     .arg(QFileInfo(path).fileName(), ffError(ret));
        return false;
    }
    in.stream = av_find_best_stream(in.ctx, type, -1, -1, nullptr, 0);
    if (in.stream < 0) {
        *error = QStringLiteral("%1 中没有%2轨")
                     .arg(QFileInfo(path).fileName(),
                          type == AVMEDIA_TYPE_AUDIO ? QStringLiteral("音频")
                                                     : QStringLiteral("视频"));
        return false;
    }
    return true;
}

// 把一个输入流映射成输出流：codecpar 原样拷贝（stream copy），
// codec_tag 必须清零，否则 fMP4 里的标签写进普通 MP4 会被播放器拒绝。
int addOutputStream(AVFormatContext *out, const Input &in, int *outIndex)
{
    AVStream *src = in.ctx->streams[in.stream];
    AVStream *dst = avformat_new_stream(out, nullptr);
    if (!dst)
        return AVERROR(ENOMEM);

    int ret = avcodec_parameters_copy(dst->codecpar, src->codecpar);
    if (ret < 0)
        return ret;
    dst->codecpar->codec_tag = 0;
    dst->time_base = src->time_base;
    *outIndex = dst->index;
    return 0;
}

int interruptCallback(void *opaque)
{
    auto *flag = static_cast<std::atomic_bool *>(opaque);
    return (flag && flag->load(std::memory_order_relaxed)) ? 1 : 0;
}

void attachCancel(AVFormatContext *ctx, AVIOContext *io, std::atomic_bool *flag)
{
    if (!flag)
        return;
    if (ctx)
        ctx->interrupt_callback = {interruptCallback, flag};
    (void)io; // 自定义 AVIOContext 的取消由 read/writePacket 回调直接检查 cancelFlagPtr
}

// 双输入交织读取：每路只预读一个 packet，每次挑 DTS 较小的一路写出。
// 原实现先灌完整条视频再灌音频，FFmpeg 内部 interleave 队列会把几乎整条
// 视频轨 packet 缓存在内存里（数百 MB～GB 级）；按 DTS 交错后队列只有极少量包。
int readNextPacket(Input &in, AVPacket *pkt)
{
    int ret = 0;
    while ((ret = av_read_frame(in.ctx, pkt)) >= 0) {
        if (pkt->stream_index == in.stream)
            return 1;
        av_packet_unref(pkt);
    }
    return (ret == AVERROR_EOF) ? 0 : ret;
}

double packetTimeSec(const AVPacket *pkt, const AVStream *st)
{
    int64_t ts = pkt->dts;
    if (ts == AV_NOPTS_VALUE)
        ts = pkt->pts;
    if (ts == AV_NOPTS_VALUE)
        ts = 0;
    return static_cast<double>(ts) * av_q2d(st->time_base);
}

} // namespace

bool FfmpegMuxer::available() { return true; }

FfmpegMuxer::Result FfmpegMuxer::merge(const QString &video, const QString &audio,
                                       const QString &output,
                                       std::shared_ptr<std::atomic_bool> cancelFlag)
{
    ensureInit();
    Result result;

    Input vin;
    Input ain;
    QString error;
    std::atomic_bool *cancelRaw = cancelFlag.get();
    vin.io.cancelFlagPtr = cancelRaw;
    ain.io.cancelFlagPtr = cancelRaw;
    if (!openInput(vin, video, AVMEDIA_TYPE_VIDEO, &error))
        return {false, error};
    attachCancel(vin.ctx, vin.io.io, cancelRaw);
    if (!audio.isEmpty() && !openInput(ain, audio, AVMEDIA_TYPE_AUDIO, &error))
        return {false, error};
    if (!audio.isEmpty())
        attachCancel(ain.ctx, ain.io.io, cancelRaw);

    Output out;
    out.io.cancelFlagPtr = cancelRaw;
    if (!out.io.open(output, QIODevice::ReadWrite | QIODevice::Truncate, true, &error))
        return {false, error};
    attachCancel(nullptr, out.io.io, cancelRaw);

    int ret = avformat_alloc_output_context2(&out.ctx, nullptr, "mp4", nullptr);
    if (ret < 0 || !out.ctx) {
        out.io.file.close();
        QFile::remove(output);
        return {false, QStringLiteral("创建 MP4 输出失败：%1")
                           .arg(ffError(ret < 0 ? ret : AVERROR(ENOMEM)))};
    }
    out.ctx->pb = out.io.io;
    out.ctx->flags |= AVFMT_FLAG_CUSTOM_IO;
    attachCancel(out.ctx, nullptr, cancelRaw);

    // 自定义 AVIO 不属于 AVFormatContext，释放前先 flush，但不调用 avio_closep。
    auto closeOutput = [&out] {
        if (out.ctx) {
            if (out.ctx->pb)
                avio_flush(out.ctx->pb);
            avformat_free_context(out.ctx);
            out.ctx = nullptr;
        }
        // Windows 下必须先关闭 QFile 句柄再 remove，否则删除静默失败留下半截文件
        out.io.file.close();
    };
    auto failClean = [&out, &closeOutput, &output](const QString &msg) -> FfmpegMuxer::Result {
        closeOutput();
        QFile::remove(output);
        return {false, msg};
    };

    int videoOut = -1;
    int audioOut = -1;
    ret = addOutputStream(out.ctx, vin, &videoOut);
    if (ret >= 0 && !audio.isEmpty())
        ret = addOutputStream(out.ctx, ain, &audioOut);
    if (ret < 0) {
        return failClean(QStringLiteral("准备输出流失败：%1").arg(ffError(ret)));
    }

    ret = avformat_write_header(out.ctx, nullptr);
    if (ret < 0) {
        return failClean(QStringLiteral("写入 MP4 头失败：%1").arg(ffError(ret)));
    }

    AVPacket *pv = av_packet_alloc();
    AVPacket *pa = audio.isEmpty() ? nullptr : av_packet_alloc();
    if (!pv || (!audio.isEmpty() && !pa)) {
        av_packet_free(&pv);
        av_packet_free(&pa);
        return failClean(QStringLiteral("分配合并包缓冲失败"));
    }

    bool hv = false, ha = false, ev = false, ea = audio.isEmpty();
    auto pumpNext = [](Input &in, AVPacket *pkt, bool &has, bool &eof) -> int {
        while (!has && !eof) {
            const int r = readNextPacket(in, pkt);
            if (r < 0)
                return r;
            if (r == 0) {
                eof = true;
                return 0;
            }
            has = true;
        }
        return 0;
    };

    ret = pumpNext(vin, pv, hv, ev);
    if (ret >= 0 && !ea)
        ret = pumpNext(ain, pa, ha, ea);
    while (ret >= 0 && (hv || ha)) {
        if (cancelFlag && cancelFlag->load(std::memory_order_relaxed)) {
            ret = AVERROR_EXIT;
            break;
        }
        const bool pickVideo = hv
            && (!ha || packetTimeSec(pv, vin.ctx->streams[vin.stream])
                       <= packetTimeSec(pa, ain.ctx->streams[ain.stream]));
        Input &cur = pickVideo ? vin : ain;
        AVPacket *pkt = pickVideo ? pv : pa;
        const int outIdx = pickVideo ? videoOut : audioOut;
        av_packet_rescale_ts(pkt, cur.ctx->streams[cur.stream]->time_base,
                             out.ctx->streams[outIdx]->time_base);
        pkt->stream_index = outIdx;
        pkt->pos = -1;
        const int wr = av_interleaved_write_frame(out.ctx, pkt);
        av_packet_unref(pkt);
        if (pickVideo)
            hv = false;
        else
            ha = false;
        if (wr < 0) {
            ret = wr;
            break;
        }
        ret = pickVideo ? pumpNext(vin, pv, hv, ev) : pumpNext(ain, pa, ha, ea);
    }
    av_packet_free(&pv);
    av_packet_free(&pa);

    const bool cancelled = cancelFlag && cancelFlag->load(std::memory_order_relaxed);
    if (ret < 0 || cancelled) {
        return failClean(cancelled ? QStringLiteral("合并已取消")
                                   : QStringLiteral("合并数据失败：%1").arg(ffError(ret)));
    }

    ret = av_write_trailer(out.ctx);
    closeOutput();
    if (ret < 0 || out.io.error() < 0) {
        QFile::remove(output); // closeOutput 已关闭文件句柄
        return {false, QStringLiteral("写入 MP4 尾失败：%1")
                           .arg(ffError(ret < 0 ? ret : out.io.error()))};
    }

    Logger::write(QStringLiteral("I"),
                  QStringLiteral("[ffmpeg] 合并完成：%1（%2 + %3）")
                      .arg(QFileInfo(output).fileName(), QFileInfo(video).fileName(),
                           audio.isEmpty() ? QStringLiteral("无音轨")
                                           : QFileInfo(audio).fileName()));
    result.ok = true;
    return result;
}

#endif
