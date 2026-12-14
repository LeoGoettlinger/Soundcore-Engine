#include "AudioDecoder.h"
#include <QFileInfo>
#include <QDebug>
#include <algorithm>
#include <cmath>
#include <cerrno>
#include <limits>
#include <new>
#include <stdexcept>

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

    // Treat detectable bitstream/checksum corruption as an error rather than
    // silently returning a partial file to the DJ or recording project.
    codecCtx->err_recognition |= AV_EF_CRCCHECK | AV_EF_EXPLODE;
    if ((ret = avcodec_open2(codecCtx, codec, nullptr)) < 0) {
        result.error = QString("Failed to open codec: %1").arg(avErrStr(ret));
        avcodec_free_context(&codecCtx);
        avformat_close_input(&fmtCtx);
        return result;
    }

    extractMetadata(fmtCtx, filePath, result);
    result.sourceSampleRate = codecCtx->sample_rate;
    if (codecCtx->sample_rate <= 0 || codecCtx->sample_rate > 768000 || codecCtx->sample_fmt == AV_SAMPLE_FMT_NONE) {
        result.error = "Invalid source audio format";
        avcodec_free_context(&codecCtx);
        avformat_close_input(&fmtCtx);
        return result;
    }

    SwrContext* swrCtx = nullptr;
#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(57, 28, 100)
    AVChannelLayout inLayout{};
    if (codecCtx->ch_layout.nb_channels > 0) {
        ret = av_channel_layout_copy(&inLayout, &codecCtx->ch_layout);
        if (ret < 0) {
            result.error = QString("Failed to copy channel layout: %1").arg(avErrStr(ret));
            avcodec_free_context(&codecCtx);
            avformat_close_input(&fmtCtx);
            return result;
        }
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

    AVPacket* pkt = av_packet_alloc();
    AVFrame* frame = av_frame_alloc();
    bool ok = pkt && frame;
    if (!ok) result.error = "Failed to allocate decoder buffers";

    auto fail = [&](const QString& message, int code) {
        if (result.error.isEmpty())
            result.error = code < 0 ? QString("%1: %2").arg(message, avErrStr(code)) : message;
        ok = false;
    };
    auto append = [&](const std::vector<float>& samples, int frames) {
        const size_t count = static_cast<size_t>(frames) * static_cast<size_t>(targetChannels);
        if (count > result.samples.max_size() - result.samples.size()) {
            fail("Decoded audio is too large", 0);
            return;
        }
        if (!std::all_of(samples.begin(), samples.begin() + count, [](float v) { return std::isfinite(v); })) {
            fail("Decoded audio contains non-finite samples", 0);
            return;
        }
        result.samples.insert(result.samples.end(), samples.begin(), samples.begin() + count);
    };
    auto convertFrame = [&](AVFrame* f) {
        if ((f->flags & AV_FRAME_FLAG_CORRUPT) || f->decode_error_flags || f->nb_samples < 0 ||
            (f->sample_rate > 0 && f->sample_rate != codecCtx->sample_rate) || f->format != codecCtx->sample_fmt) {
            fail("Corrupt audio frame or unsupported format change", 0);
            return;
        }
#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(57, 28, 100)
        if (f->ch_layout.nb_channels > 0 && f->ch_layout.nb_channels != result.sourceChannels) {
#else
        if (f->channels > 0 && f->channels != result.sourceChannels) {
#endif
            fail("Unsupported channel count change", 0);
            return;
        }
        if (f->nb_samples == 0) return;
        const int64_t delay = swr_get_delay(swrCtx, codecCtx->sample_rate);
        if (delay < 0 || delay > std::numeric_limits<int64_t>::max() - f->nb_samples) {
            fail("Invalid resampler delay", 0);
            return;
        }
        const int64_t capacity = av_rescale_rnd(delay + f->nb_samples, targetSampleRate,
                                                codecCtx->sample_rate, AV_ROUND_UP);
        if (capacity <= 0 || capacity > std::numeric_limits<int>::max() ||
            static_cast<uint64_t>(capacity) > std::vector<float>().max_size() / targetChannels) {
            fail("Invalid resampler output size", 0);
            return;
        }
        std::vector<float> tmp(static_cast<size_t>(capacity) * targetChannels);
        uint8_t* outPtr[1] = {reinterpret_cast<uint8_t*>(tmp.data())};
        const int converted = swr_convert(swrCtx, outPtr, static_cast<int>(capacity),
                                          const_cast<const uint8_t**>(f->extended_data), f->nb_samples);
        if (converted < 0) fail("Audio resampling failed", converted);
        else append(tmp, converted);
    };
    // Returns the decoder's terminal status (EAGAIN or EOF) after draining.
    auto receiveFrames = [&]() -> int {
        int status;
        while (ok && (status = avcodec_receive_frame(codecCtx, frame)) == 0) {
            convertFrame(frame);
            av_frame_unref(frame);
        }
        if (!ok) return AVERROR_INVALIDDATA;
        if (status != AVERROR(EAGAIN) && status != AVERROR_EOF)
            fail("Audio decoding failed", status);
        return status;
    };

    try {
        while (ok && (ret = av_read_frame(fmtCtx, pkt)) >= 0) {
            if (pkt->stream_index == audioStreamIdx) {
                if (pkt->flags & AV_PKT_FLAG_CORRUPT) {
                    fail("Audio packet is corrupt or truncated", 0);
                } else {
                    int sent = avcodec_send_packet(codecCtx, pkt);
                    if (sent == AVERROR(EAGAIN)) {
                        const int drained = receiveFrames();
                        if (ok && drained == AVERROR(EAGAIN)) sent = avcodec_send_packet(codecCtx, pkt);
                        else if (ok) fail("Decoder ended before accepting audio packet", 0);
                    }
                    if (ok && sent < 0) fail("Failed to submit audio packet", sent);
                    if (ok && receiveFrames() == AVERROR_EOF)
                        fail("Decoder ended before the input stream", 0);
                }
            }
            av_packet_unref(pkt);
        }
        if (ok && ret != AVERROR_EOF) fail("Failed to read audio input", ret);
        // Some demuxers return EOF even after the underlying I/O has failed.
        if (ok && fmtCtx->pb && fmtCtx->pb->error < 0 && fmtCtx->pb->error != AVERROR_EOF)
            fail("Audio input I/O failed", fmtCtx->pb->error);

        if (ok) {
            int sent = avcodec_send_packet(codecCtx, nullptr);
            if (sent == AVERROR(EAGAIN)) {
                const int drained = receiveFrames();
                if (ok && drained == AVERROR(EAGAIN)) sent = avcodec_send_packet(codecCtx, nullptr);
                else if (ok && drained == AVERROR_EOF) sent = AVERROR_EOF;
            }
            if (ok && sent < 0 && sent != AVERROR_EOF) fail("Failed to flush audio decoder", sent);
            if (ok && sent != AVERROR_EOF && receiveFrames() != AVERROR_EOF && ok)
                fail("Audio decoder did not finish flushing", 0);
        }
        if (ok) {
            // Drain until swr_convert returns zero; get_delay can round to zero
            // while the converter still has an output sample buffered.
            std::vector<float> tmp(static_cast<size_t>(4096) * targetChannels);
            uint8_t* outPtr[1] = {reinterpret_cast<uint8_t*>(tmp.data())};
            while (ok) {
                const int converted = swr_convert(swrCtx, outPtr, 4096, nullptr, 0);
                if (converted < 0) { fail("Failed to flush audio resampler", converted); break; }
                if (converted == 0) break;
                append(tmp, converted);
            }
        }
    } catch (const std::bad_alloc&) {
        fail("Not enough memory to decode audio", 0);
    } catch (const std::length_error&) {
        fail("Decoded audio is too large", 0);
    }

    av_frame_free(&frame);
    av_packet_free(&pkt);
    swr_free(&swrCtx);
    avcodec_free_context(&codecCtx);
    avformat_close_input(&fmtCtx);

    if (!ok) {
        std::vector<float>().swap(result.samples);
    } else if (!result.samples.empty()) {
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
    if (samples.empty() || channels <= 0 || numPeaks <= 0 || numPeaks > MaxWaveformPeaks)
        return peaks;

    const size_t channelCount = static_cast<size_t>(channels);
    const size_t totalFrames = samples.size() / channelCount;
    if (totalFrames == 0)
        return peaks;

    try {
        peaks.resize(static_cast<qsizetype>(numPeaks) * 2);
    } catch (const std::bad_alloc&) {
        return {};
    }

    // Integer bin boundaries avoid truncating very long audio to int, and
    // avoid overflow from multiplying a frame count by the peak index.
    const size_t peakCount = static_cast<size_t>(numPeaks);
    const size_t framesPerPeak = totalFrames / peakCount;
    const size_t remainder = totalFrames % peakCount;
    size_t startFrame = 0;
    size_t remainderSum = 0;
    for (size_t p = 0; p < peakCount; ++p) {
        size_t nextFrame = startFrame + framesPerPeak;
        remainderSum += remainder;
        if (remainderSum >= peakCount) {
            ++nextFrame;
            remainderSum -= peakCount;
        }
        // At high display resolutions, repeat the frame covering an empty bin.
        const size_t endFrame = nextFrame > startFrame ? nextFrame : std::min(totalFrames, startFrame + 1);
        double minVal = 0.0;
        double maxVal = 0.0;
        for (size_t f = startFrame; f < endFrame; ++f) {
            double mono = 0.0;
            for (size_t c = 0; c < channelCount; ++c) {
                const float sample = samples[f * channelCount + c];
                if (std::isfinite(sample)) mono += static_cast<double>(sample);
            }
            mono /= static_cast<double>(channelCount);
            minVal = std::min(minVal, mono);
            maxVal = std::max(maxVal, mono);
        }
        peaks[static_cast<qsizetype>(p * 2)] = static_cast<float>(std::clamp(minVal, -1.0, 1.0));
        peaks[static_cast<qsizetype>(p * 2 + 1)] = static_cast<float>(std::clamp(maxVal, -1.0, 1.0));
        startFrame = nextFrame;
    }

    return peaks;
}
