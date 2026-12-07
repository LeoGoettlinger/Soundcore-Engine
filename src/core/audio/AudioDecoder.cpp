#include "AudioDecoder.h"
#include <QFileInfo>
#include <QDebug>
#include <algorithm>
#include <cmath>

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libavutil/opt.h>
#include <libavutil/channel_layout.h>
#include <libswresample/swresample.h>
}

static QString avErrStr(int errnum)
{
    char buf[AV_ERROR_MAX_STRING_SIZE] = {0};
    av_strerror(errnum, buf, sizeof(buf));
    return QString::fromUtf8(buf);
}

static void extractMetadata(AVFormatContext* fmtCtx, const QString& filePath, AudioDecoder::DecodedAudio& out)
{
    if (fmtCtx->metadata) {
        AVDictionaryEntry* tag = nullptr;
        if ((tag = av_dict_get(fmtCtx->metadata, "title", nullptr, 0)))
            out.title = QString::fromUtf8(tag->value);
        if ((tag = av_dict_get(fmtCtx->metadata, "artist", nullptr, 0)))
            out.artist = QString::fromUtf8(tag->value);
        if ((tag = av_dict_get(fmtCtx->metadata, "album", nullptr, 0)))
            out.album = QString::fromUtf8(tag->value);
    }
    if (out.title.isEmpty()) {
        out.title = QFileInfo(filePath).completeBaseName();
    }
    if (fmtCtx->duration > 0 && fmtCtx->duration != AV_NOPTS_VALUE) {
        out.durationSeconds = static_cast<double>(fmtCtx->duration) / AV_TIME_BASE;
    }
}

AudioDecoder::DecodedAudio AudioDecoder::readMetadata(const QString& filePath)
{
    DecodedAudio result;
    result.filePath = filePath;

    AVFormatContext* fmtCtx = nullptr;
    int ret = avformat_open_input(&fmtCtx, filePath.toUtf8().constData(), nullptr, nullptr);
    if (ret < 0) {
        result.error = QString("Cannot open file: %1").arg(avErrStr(ret));
        return result;
    }

    if ((ret = avformat_find_stream_info(fmtCtx, nullptr)) < 0) {
        result.error = QString("Cannot find stream info: %1").arg(avErrStr(ret));
        avformat_close_input(&fmtCtx);
        return result;
    }

    int audioStreamIdx = av_find_best_stream(fmtCtx, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (audioStreamIdx < 0) {
        result.error = "No audio stream found";
        avformat_close_input(&fmtCtx);
        return result;
    }

    AVStream* stream = fmtCtx->streams[audioStreamIdx];
    result.sourceSampleRate = stream->codecpar->sample_rate;
#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(57, 28, 100)
    result.sourceChannels = stream->codecpar->ch_layout.nb_channels;
#else
    result.sourceChannels = stream->codecpar->channels;
#endif
    extractMetadata(fmtCtx, filePath, result);
    if (result.durationSeconds <= 0.0 && stream->duration > 0 && stream->time_base.den > 0) {
        result.durationSeconds = static_cast<double>(stream->duration) * av_q2d(stream->time_base);
    }
    result.valid = true;
    avformat_close_input(&fmtCtx);
    return result;
}

AudioDecoder::DecodedAudio AudioDecoder::decodeFile(const QString& filePath, int targetSampleRate, int targetChannels)
{
    DecodedAudio result;
    result.filePath = filePath;
    result.sampleRate = targetSampleRate;
    result.channels = targetChannels;
    if (targetSampleRate <= 0 || targetSampleRate > 768000 || targetChannels <= 0 || targetChannels > 256) {
        result.error = "Invalid target sample rate or channel count";
        return result;
    }

    AVFormatContext* fmtCtx = nullptr;
    int ret = avformat_open_input(&fmtCtx, filePath.toUtf8().constData(), nullptr, nullptr);
    if (ret < 0) {
        result.error = QString("Failed to open '%1': %2").arg(filePath, avErrStr(ret));
        return result;
    }

    if ((ret = avformat_find_stream_info(fmtCtx, nullptr)) < 0) {
        result.error = QString("Failed to find stream info: %1").arg(avErrStr(ret));
        avformat_close_input(&fmtCtx);
        return result;
    }

    const AVCodec* codec = nullptr;
    int audioStreamIdx = av_find_best_stream(fmtCtx, AVMEDIA_TYPE_AUDIO, -1, -1, &codec, 0);
    if (audioStreamIdx < 0 || !codec) {
        result.error = "No decodable audio stream found";
        avformat_close_input(&fmtCtx);
        return result;
    }

    AVStream* stream = fmtCtx->streams[audioStreamIdx];
    AVCodecContext* codecCtx = avcodec_alloc_context3(codec);
    if (!codecCtx) {
        result.error = "Failed to allocate AVCodecContext";
        avformat_close_input(&fmtCtx);
        return result;
    }

    if ((ret = avcodec_parameters_to_context(codecCtx, stream->codecpar)) < 0) {
        result.error = QString("Failed to copy codec params: %1").arg(avErrStr(ret));
        avcodec_free_context(&codecCtx);
        avformat_close_input(&fmtCtx);
        return result;
    }

    if ((ret = avcodec_open2(codecCtx, codec, nullptr)) < 0) {
        result.error = QString("Failed to open codec: %1").arg(avErrStr(ret));
        avcodec_free_context(&codecCtx);
        avformat_close_input(&fmtCtx);
        return result;
    }

    extractMetadata(fmtCtx, filePath, result);
    result.sourceSampleRate = codecCtx->sample_rate;

    SwrContext* swrCtx = nullptr;
#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(57, 28, 100)
    AVChannelLayout inLayout{};
    if (codecCtx->ch_layout.nb_channels > 0) {
        av_channel_layout_copy(&inLayout, &codecCtx->ch_layout);
    } else {
        av_channel_layout_default(&inLayout, 2);
    }
    result.sourceChannels = inLayout.nb_channels;

    AVChannelLayout outLayout{};
    av_channel_layout_default(&outLayout, targetChannels);

    ret = swr_alloc_set_opts2(&swrCtx,
                              &outLayout, AV_SAMPLE_FMT_FLT, targetSampleRate,
                              &inLayout, codecCtx->sample_fmt, codecCtx->sample_rate,
                              0, nullptr);
    av_channel_layout_uninit(&inLayout);
    av_channel_layout_uninit(&outLayout);
#else
    result.sourceChannels = codecCtx->channels;
    uint64_t inLayout = codecCtx->channel_layout
        ? codecCtx->channel_layout
        : static_cast<uint64_t>(av_get_default_channel_layout(codecCtx->channels));
    uint64_t outLayout = static_cast<uint64_t>(av_get_default_channel_layout(targetChannels));
    swrCtx = swr_alloc_set_opts(nullptr,
                                static_cast<int64_t>(outLayout), AV_SAMPLE_FMT_FLT, targetSampleRate,
                                static_cast<int64_t>(inLayout), codecCtx->sample_fmt, codecCtx->sample_rate,
                                0, nullptr);
    ret = swrCtx ? 0 : AVERROR(ENOMEM);
#endif

    if (ret < 0 || !swrCtx || swr_init(swrCtx) < 0) {
        result.error = "Failed to initialize resampler";
        if (swrCtx) swr_free(&swrCtx);
        avcodec_free_context(&codecCtx);
        avformat_close_input(&fmtCtx);
        return result;
    }

    // Reserve approximate sample buffer if duration known
    if (result.durationSeconds > 0.0 && result.durationSeconds < 3600.0) {
        size_t estSamples = static_cast<size_t>(result.durationSeconds * targetSampleRate) * targetChannels;
        result.samples.reserve(estSamples + targetSampleRate * targetChannels);
    }

    AVPacket* pkt = av_packet_alloc();
    AVFrame* frame = av_frame_alloc();

    auto drainFrame = [&](AVFrame* f) {
        int outSamples = av_rescale_rnd(
            swr_get_delay(swrCtx, codecCtx->sample_rate) + f->nb_samples,
            targetSampleRate, codecCtx->sample_rate, AV_ROUND_UP);
        if (outSamples <= 0)
            return;

        std::vector<float> tmp(static_cast<size_t>(outSamples) * targetChannels);
        uint8_t* outPtr[1] = { reinterpret_cast<uint8_t*>(tmp.data()) };
        int converted = swr_convert(swrCtx, outPtr, outSamples,
                                    const_cast<const uint8_t**>(f->extended_data), f->nb_samples);
        if (converted > 0) {
            result.samples.insert(result.samples.end(), tmp.begin(),
                                  tmp.begin() + static_cast<size_t>(converted) * targetChannels);
        }
    };

    while (av_read_frame(fmtCtx, pkt) >= 0) {
        if (pkt->stream_index == audioStreamIdx) {
            if (avcodec_send_packet(codecCtx, pkt) >= 0) {
                while (avcodec_receive_frame(codecCtx, frame) >= 0) {
                    drainFrame(frame);
                    av_frame_unref(frame);
                }
            }
        }
        av_packet_unref(pkt);
    }

    // Flush decoder
    avcodec_send_packet(codecCtx, nullptr);
    while (avcodec_receive_frame(codecCtx, frame) >= 0) {
        drainFrame(frame);
        av_frame_unref(frame);
    }

    // Flush resampler
    while (true) {
        int delayed = swr_get_delay(swrCtx, targetSampleRate);
        if (delayed <= 0) break;
        int outSamples = std::max(delayed, 1024);
        std::vector<float> tmp(static_cast<size_t>(outSamples) * targetChannels);
        uint8_t* outPtr[1] = { reinterpret_cast<uint8_t*>(tmp.data()) };
        int converted = swr_convert(swrCtx, outPtr, outSamples, nullptr, 0);
        if (converted <= 0) break;
        result.samples.insert(result.samples.end(), tmp.begin(),
                              tmp.begin() + static_cast<size_t>(converted) * targetChannels);
    }

    av_frame_free(&frame);
    av_packet_free(&pkt);
    swr_free(&swrCtx);
    avcodec_free_context(&codecCtx);
    avformat_close_input(&fmtCtx);

    if (!result.samples.empty()) {
        result.durationSeconds = static_cast<double>(result.samples.size() / targetChannels) / targetSampleRate;
        result.valid = true;
    } else {
        result.error = "Decoded 0 audio samples";
    }

    return result;
}

QVector<float> AudioDecoder::computeWaveformPeaks(const std::vector<float>& samples, int channels, int numPeaks)
{
    QVector<float> peaks;
    if (samples.empty() || channels <= 0 || numPeaks <= 0)
        return peaks;

    int totalFrames = static_cast<int>(samples.size()) / channels;
    if (totalFrames == 0)
        return peaks;

    peaks.resize(numPeaks * 2);
    double framesPerPeak = static_cast<double>(totalFrames) / numPeaks;

    for (int p = 0; p < numPeaks; ++p) {
        int startFrame = static_cast<int>(p * framesPerPeak);
        int endFrame = std::min(totalFrames, static_cast<int>((p + 1) * framesPerPeak));
        if (endFrame <= startFrame)
            endFrame = std::min(totalFrames, startFrame + 1);

        float minVal = 0.0f;
        float maxVal = 0.0f;
        for (int f = startFrame; f < endFrame; ++f) {
            float mono = 0.0f;
            for (int c = 0; c < channels; ++c) {
                mono += samples[static_cast<size_t>(f) * channels + c];
            }
            mono /= channels;
            minVal = std::min(minVal, mono);
            maxVal = std::max(maxVal, mono);
        }
        peaks[p * 2] = std::clamp(minVal, -1.0f, 1.0f);
        peaks[p * 2 + 1] = std::clamp(maxVal, -1.0f, 1.0f);
    }

    return peaks;
}
