#include "ffmpegmuxer.h"

#include "logger.h"

#include <QFile>
#include <QFileInfo>
#include <QIODevice>

#ifndef BILI_HAVE_FFMPEG

bool FfmpegMuxer::available() { return false; }

FfmpegMuxer::Result FfmpegMuxer::merge(const QString &, const QString &, const QString &)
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
int readPacket(void *opaque, uint8_t *buf, int bufSize)
{
    auto *file = static_cast<QFile *>(opaque);
    const qint64 n = file->read(reinterpret_cast<char *>(buf), bufSize);
    if (n > 0)
        return static_cast<int>(n);
    if (n == 0)
        return 0; // 文件读完，AVIO 约定返回 0
    return AVERROR(EIO);
}

int writePacket(void *opaque, uint8_t *buf, int bufSize)
{
    auto *file = static_cast<QFile *>(opaque);
    const char *p = reinterpret_cast<const char *>(buf);
    int left = bufSize;
    while (left > 0) {
        const qint64 n = file->write(p, left);
        if (n <= 0)
            return AVERROR(EIO);
        p += n;
        left -= static_cast<int>(n);
    }
    return bufSize;
}

int64_t seekFile(void *opaque, int64_t offset, int whence)
{
    auto *file = static_cast<QFile *>(opaque);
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

struct QFileIo {
    QFile file;
    AVIOContext *io = nullptr;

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

        io = avio_alloc_context(buffer, kIoBufferSize, write ? 1 : 0, &file,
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
        *error = QStringLiteral("打开 %1 失败：%2")
                     .arg(QFileInfo(path).fileName(), ffError(ret));
        return false;
    }
    ret = avformat_find_stream_info(in.ctx, nullptr);
    if (ret < 0) {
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

// 把某一路 packet 从输入时间基换算到输出时间基后写出。
int copyPackets(AVFormatContext *out, Input &in, int outIndex)
{
    AVPacket *pkt = av_packet_alloc();
    if (!pkt)
        return AVERROR(ENOMEM);

    int ret = 0;
    while ((ret = av_read_frame(in.ctx, pkt)) >= 0) {
        if (pkt->stream_index == in.stream) {
            av_packet_rescale_ts(pkt, in.ctx->streams[in.stream]->time_base,
                                 out->streams[outIndex]->time_base);
            pkt->stream_index = outIndex;
            int wr = av_interleaved_write_frame(out, pkt);
            if (wr < 0) {
                ret = wr;
                break;
            }
        }
        av_packet_unref(pkt);
    }
    av_packet_free(&pkt);

    // 正常读完时 av_read_frame 返回 AVERROR_EOF，这里不算失败。
    return ret == AVERROR_EOF ? 0 : ret;
}

} // namespace

bool FfmpegMuxer::available() { return true; }

FfmpegMuxer::Result FfmpegMuxer::merge(const QString &video, const QString &audio,
                                       const QString &output)
{
    ensureInit();
    Result result;

    Input vin;
    Input ain;
    QString error;
    if (!openInput(vin, video, AVMEDIA_TYPE_VIDEO, &error))
        return {false, error};
    if (!audio.isEmpty() && !openInput(ain, audio, AVMEDIA_TYPE_AUDIO, &error))
        return {false, error};

    Output out;
    if (!out.io.open(output, QIODevice::ReadWrite | QIODevice::Truncate, true, &error))
        return {false, error};

    int ret = avformat_alloc_output_context2(&out.ctx, nullptr, "mp4", nullptr);
    if (ret < 0 || !out.ctx)
        return {false, QStringLiteral("创建 MP4 输出失败：%1")
                           .arg(ffError(ret < 0 ? ret : AVERROR(ENOMEM)))};
    out.ctx->pb = out.io.io;
    out.ctx->flags |= AVFMT_FLAG_CUSTOM_IO;

    // 自定义 AVIO 不属于 AVFormatContext，释放前先 flush，但不调用 avio_closep。
    auto closeOutput = [&out] {
        if (!out.ctx)
            return;
        if (out.ctx->pb)
            avio_flush(out.ctx->pb);
        avformat_free_context(out.ctx);
        out.ctx = nullptr;
    };

    int videoOut = -1;
    int audioOut = -1;
    ret = addOutputStream(out.ctx, vin, &videoOut);
    if (ret >= 0 && !audio.isEmpty())
        ret = addOutputStream(out.ctx, ain, &audioOut);
    if (ret < 0) {
        closeOutput();
        return {false, QStringLiteral("准备输出流失败：%1").arg(ffError(ret))};
    }

    ret = avformat_write_header(out.ctx, nullptr);
    if (ret < 0) {
        closeOutput();
        return {false, QStringLiteral("写入 MP4 头失败：%1").arg(ffError(ret))};
    }

    ret = copyPackets(out.ctx, vin, videoOut);
    if (ret >= 0 && !audio.isEmpty())
        ret = copyPackets(out.ctx, ain, audioOut);
    if (ret < 0) {
        av_write_trailer(out.ctx); // 尽量收尾，避免留下半截不可读的文件
        closeOutput();
        return {false, QStringLiteral("合并数据失败：%1").arg(ffError(ret))};
    }

    ret = av_write_trailer(out.ctx);
    closeOutput();
    if (ret < 0 || out.io.error() < 0)
        return {false, QStringLiteral("写入 MP4 尾失败：%1")
                           .arg(ffError(ret < 0 ? ret : out.io.error()))};

    Logger::write(QStringLiteral("I"),
                  QStringLiteral("[ffmpeg] 合并完成：%1（%2 + %3）")
                      .arg(QFileInfo(output).fileName(), QFileInfo(video).fileName(),
                           audio.isEmpty() ? QStringLiteral("无音轨")
                                           : QFileInfo(audio).fileName()));
    result.ok = true;
    return result;
}

#endif
