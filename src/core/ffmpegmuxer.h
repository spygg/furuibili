#pragma once

#include <QString>

#include <atomic>
#include <memory>

// DASH 下载合并：把分别下载的 fMP4 视频轨/音频轨 stream copy 成一个 MP4。
//
// 编解码都不做，只改封装，所以速度接近文件拷贝，也不需要编码器。
// 编译期没有内置 FFmpeg 时 available() 返回 false，调用方应回退到
// fnval=1 的单文件 MP4 链路（见 DownloadManager）。
class FfmpegMuxer
{
public:
    struct Result {
        bool ok = false;
        QString error;
    };

    static bool available();

    // video/audio 都是本地文件路径；audio 为空表示只有视频轨。
    // 成功时输出写到 output，失败时 error 是可直接展示给用户的原因。
    // cancelFlag 置 true 时尽快中止并返回失败（不写成品文件）。
    static Result merge(const QString &video, const QString &audio,
                        const QString &output,
                        std::shared_ptr<std::atomic_bool> cancelFlag = nullptr);
};
