#include "AudioEncoder.h"
#include <QFileInfo>
#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QTemporaryFile>
#include <QDebug>
#include <algorithm>

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libavutil/opt.h>
#include <libavutil/channel_layout.h>
#include <libswresample/swresample.h>
}

struct AudioEncoder::Impl {
    AVFormatContext* fmtCtx = nullptr;
    AVCodecContext* codecCtx = nullptr;
    AVStream* stream = nullptr;
    SwrContext* swrCtx = nullptr;
    AVFrame* frame = nullptr;
    AVPacket* pkt = nullptr;
    int sampleRate = 48000;
    int channels = 2;
    int64_t nextPts = 0;
    std::vector<float> pendingSamples;
};

static QString avEncErrStr(int err)
{
    char buf[AV_ERROR_MAX_STRING_SIZE] = {0};
    av_strerror(err, buf, sizeof(buf));
    return QString::fromUtf8(buf);
}

static const AVCodec* pickCodecForFormat(const QString& fmtUpper, int bitDepth, QString& muxName)
{
    if (fmtUpper == "FLAC") {
        muxName = "flac";
        return avcodec_find_encoder(AV_CODEC_ID_FLAC);
    }
    if (fmtUpper == "MP3") {
        muxName = "mp3";
        const AVCodec* c = avcodec_find_encoder_by_name("libmp3lame");
        return c ? c : avcodec_find_encoder(AV_CODEC_ID_MP3);
    }
    if (fmtUpper == "OGG") {
        muxName = "ogg";
        const AVCodec* c = avcodec_find_encoder_by_name("libvorbis");
        if (!c) c = avcodec_find_encoder(AV_CODEC_ID_VORBIS);
        if (!c) c = avcodec_find_encoder(AV_CODEC_ID_OPUS);
        return c;
    }
    if (fmtUpper == "M4A" || fmtUpper == "MP4" || fmtUpper == "MP4/M4A" || fmtUpper == "AAC") {
        muxName = "ipod";
        return avcodec_find_encoder(AV_CODEC_ID_AAC);
    }
    if (fmtUpper == "AIFF") {
        muxName = "aiff";
        if (bitDepth == 24) return avcodec_find_encoder(AV_CODEC_ID_PCM_S24BE);
        if (bitDepth == 16) return avcodec_find_encoder(AV_CODEC_ID_PCM_S16BE);
        return nullptr;
    }
    if (fmtUpper == "WAV") {
        muxName = "wav";
        if (bitDepth == 32) return avcodec_find_encoder(AV_CODEC_ID_PCM_F32LE);
        if (bitDepth == 24) return avcodec_find_encoder(AV_CODEC_ID_PCM_S24LE);
        if (bitDepth == 16) return avcodec_find_encoder(AV_CODEC_ID_PCM_S16LE);
    }
    return nullptr;
}

static AVSampleFormat pickSampleFormat(const AVCodec* codec)
{
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(61, 13, 100)
    const enum AVSampleFormat* fmts = nullptr;
    int numFmts = 0;
    if (avcodec_get_supported_config(nullptr, codec, AV_CODEC_CONFIG_SAMPLE_FORMAT, 0,
                                     reinterpret_cast<const void**>(&fmts), &numFmts) >= 0 && fmts) {
        for (int i = 0; i < numFmts; ++i) {
            if (fmts[i] == AV_SAMPLE_FMT_FLT || fmts[i] == AV_SAMPLE_FMT_FLTP)
                return fmts[i];
        }
        if (numFmts > 0) return fmts[0];
    }
#else
    if (codec->sample_fmts) {
        for (const AVSampleFormat* p = codec->sample_fmts; *p != AV_SAMPLE_FMT_NONE; ++p) {
            if (*p == AV_SAMPLE_FMT_FLT || *p == AV_SAMPLE_FMT_FLTP)
                return *p;
        }
        return codec->sample_fmts[0];
    }
#endif
    return AV_SAMPLE_FMT_S16;
}

AudioEncoder::AudioEncoder() : pimpl(std::make_unique<Impl>())
{
}

AudioEncoder::~AudioEncoder()
{
    close();
}

bool AudioEncoder::open(const QString& filePath, const QString& format, int sampleRate, int channels, int bitDepth)
{
    if (m_isOpen && !close()) return false;
    m_lastError.clear();
    m_failed = false;
    if (sampleRate <= 0 || channels <= 0 || filePath.isEmpty()) {
        m_lastError = "Invalid output path, sample rate, or channel count";
        return false;
    }

    QString fmtUpper = format.trimmed().toUpper();
    if (fmtUpper.isEmpty()) {
        fmtUpper = QFileInfo(filePath).suffix().toUpper();
    }
    if (fmtUpper.isEmpty()) fmtUpper = "WAV";

    QString muxName;
    const AVCodec* codec = pickCodecForFormat(fmtUpper, bitDepth, muxName);
    if (!codec) {
        m_lastError = QString("Encoder not available for format: %1").arg(fmtUpper);
        return false;
    }

    int ret = avformat_alloc_output_context2(&pimpl->fmtCtx, nullptr, muxName.toUtf8().constData(),
                                             filePath.toUtf8().constData());
    if (ret < 0 || !pimpl->fmtCtx) {
        ret = avformat_alloc_output_context2(&pimpl->fmtCtx, nullptr, nullptr, filePath.toUtf8().constData());
    }
    if (ret < 0 || !pimpl->fmtCtx) {
        m_lastError = QString("Failed to create output context: %1").arg(avEncErrStr(ret));
        return false;
    }

    pimpl->stream = avformat_new_stream(pimpl->fmtCtx, nullptr);
    pimpl->codecCtx = avcodec_alloc_context3(codec);
    if (!pimpl->stream || !pimpl->codecCtx) {
        m_lastError = "Failed to allocate stream or codec context";
        close();
        return false;
    }

    pimpl->sampleRate = sampleRate > 0 ? sampleRate : 48000;
    pimpl->channels = channels > 0 ? channels : 2;
    pimpl->nextPts = 0;

    pimpl->codecCtx->sample_rate = pimpl->sampleRate;
    pimpl->codecCtx->sample_fmt = pickSampleFormat(codec);
    if (fmtUpper == "MP3" || fmtUpper == "OGG" || fmtUpper == "M4A" || fmtUpper == "MP4/M4A" || fmtUpper == "AAC") {
        pimpl->codecCtx->bit_rate = 256000;
    }
    pimpl->codecCtx->time_base = AVRational{1, pimpl->sampleRate};

#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(57, 28, 100)
    av_channel_layout_default(&pimpl->codecCtx->ch_layout, pimpl->channels);
#else
    pimpl->codecCtx->channels = pimpl->channels;
    pimpl->codecCtx->channel_layout = static_cast<uint64_t>(av_get_default_channel_layout(pimpl->channels));
#endif

    if (pimpl->fmtCtx->oformat->flags & AVFMT_GLOBALHEADER) {
        pimpl->codecCtx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    }

    if ((ret = avcodec_open2(pimpl->codecCtx, codec, nullptr)) < 0) {
        m_lastError = QString("Failed to open encoder: %1").arg(avEncErrStr(ret));
        close();
        return false;
    }

    if ((ret = avcodec_parameters_from_context(pimpl->stream->codecpar, pimpl->codecCtx)) < 0) {
        m_lastError = QString("Failed to copy codec parameters: %1").arg(avEncErrStr(ret));
        close();
        return false;
    }
    pimpl->stream->time_base = pimpl->codecCtx->time_base;

    if (!(pimpl->fmtCtx->oformat->flags & AVFMT_NOFILE)) {
        if ((ret = avio_open(&pimpl->fmtCtx->pb, filePath.toUtf8().constData(), AVIO_FLAG_WRITE)) < 0) {
            m_lastError = QString("Failed to open output file '%1': %2").arg(filePath, avEncErrStr(ret));
            close();
            return false;
        }
    }

    if ((ret = avformat_write_header(pimpl->fmtCtx, nullptr)) < 0) {
        m_lastError = QString("Failed to write header: %1").arg(avEncErrStr(ret));
        close();
        return false;
    }

#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(57, 28, 100)
    AVChannelLayout inLayout{};
    av_channel_layout_default(&inLayout, pimpl->channels);
    ret = swr_alloc_set_opts2(&pimpl->swrCtx,
                              &pimpl->codecCtx->ch_layout, pimpl->codecCtx->sample_fmt, pimpl->sampleRate,
                              &inLayout, AV_SAMPLE_FMT_FLT, pimpl->sampleRate,
                              0, nullptr);
    av_channel_layout_uninit(&inLayout);
#else
    uint64_t layout = static_cast<uint64_t>(av_get_default_channel_layout(pimpl->channels));
    pimpl->swrCtx = swr_alloc_set_opts(nullptr,
                                       static_cast<int64_t>(layout), pimpl->codecCtx->sample_fmt, pimpl->sampleRate,
                                       static_cast<int64_t>(layout), AV_SAMPLE_FMT_FLT, pimpl->sampleRate,
                                       0, nullptr);
    ret = pimpl->swrCtx ? 0 : AVERROR(ENOMEM);
#endif
    if (ret < 0 || !pimpl->swrCtx || swr_init(pimpl->swrCtx) < 0) {
        m_lastError = "Failed to initialize encoder resampler";
        close();
        return false;
    }

    pimpl->frame = av_frame_alloc();
    pimpl->pkt = av_packet_alloc();
    if (!pimpl->frame || !pimpl->pkt) {
        m_lastError = "Failed to allocate encoder frame or packet";
        close();
        return false;
    }
    pimpl->frame->format = pimpl->codecCtx->sample_fmt;
    pimpl->frame->sample_rate = pimpl->sampleRate;
#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(57, 28, 100)
    av_channel_layout_copy(&pimpl->frame->ch_layout, &pimpl->codecCtx->ch_layout);
#else
    pimpl->frame->channels = pimpl->channels;
    pimpl->frame->channel_layout = pimpl->codecCtx->channel_layout;
#endif
    pimpl->frame->nb_samples = pimpl->codecCtx->frame_size > 0 ? pimpl->codecCtx->frame_size : 1024;
    if ((ret = av_frame_get_buffer(pimpl->frame, 0)) < 0) {
        m_lastError = QString("Failed to allocate frame buffer: %1").arg(avEncErrStr(ret));
        close();
        return false;
    }

    m_isOpen = true;
    return true;
}

static bool encodeAndWriteFrame(AVFormatContext* fmtCtx, AVCodecContext* codecCtx, AVStream* stream, AVFrame* frame, AVPacket* pkt, QString& errOut)
{
    int ret = avcodec_send_frame(codecCtx, frame);
    if (ret < 0) {
        errOut = QString("avcodec_send_frame failed: %1").arg(avEncErrStr(ret));
        return false;
    }
    while (ret >= 0) {
        ret = avcodec_receive_packet(codecCtx, pkt);
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
            break;
        }
        if (ret < 0) {
            errOut = QString("avcodec_receive_packet failed: %1").arg(avEncErrStr(ret));
            return false;
        }
        av_packet_rescale_ts(pkt, codecCtx->time_base, stream->time_base);
        pkt->stream_index = stream->index;
        int wret = av_interleaved_write_frame(fmtCtx, pkt);
        av_packet_unref(pkt);
        if (wret < 0) {
            errOut = QString("av_interleaved_write_frame failed: %1").arg(avEncErrStr(wret));
            return false;
        }
    }
    return true;
}

bool AudioEncoder::writeFrames(const float* interleavedSamples, int frameCount)
{
    if (!m_isOpen || m_failed || !interleavedSamples || frameCount <= 0) {
        if (!m_failed) m_lastError = "Invalid encoder state or input frames";
        if (m_isOpen) m_failed = true;
        return false;
    }

    const int channels = pimpl->channels;
    pimpl->pendingSamples.insert(pimpl->pendingSamples.end(),
                                 interleavedSamples,
                                 interleavedSamples + static_cast<size_t>(frameCount) * channels);
    const int chunkFrames = pimpl->codecCtx->frame_size > 0 ? pimpl->codecCtx->frame_size : 1024;
    const size_t chunkSamples = static_cast<size_t>(chunkFrames) * channels;
    size_t offset = 0;
    while (pimpl->pendingSamples.size() - offset >= chunkSamples) {
        int ret = av_frame_make_writable(pimpl->frame);
        if (ret < 0) {
            m_lastError = QString("Failed to prepare encoder frame: %1").arg(avEncErrStr(ret));
            m_failed = true;
            return false;
        }
        const uint8_t* inPtr[1] = { reinterpret_cast<const uint8_t*>(pimpl->pendingSamples.data() + offset) };
        pimpl->frame->nb_samples = chunkFrames;
        ret = swr_convert(pimpl->swrCtx, pimpl->frame->extended_data, chunkFrames, inPtr, chunkFrames);
        if (ret != chunkFrames) {
            m_lastError = ret < 0 ? QString("Audio conversion failed: %1").arg(avEncErrStr(ret))
                                  : QString("Audio conversion returned an incomplete frame");
            m_failed = true;
            return false;
        }
        pimpl->frame->pts = pimpl->nextPts;
        pimpl->nextPts += ret;
        if (!encodeAndWriteFrame(pimpl->fmtCtx, pimpl->codecCtx, pimpl->stream, pimpl->frame, pimpl->pkt, m_lastError)) {
            m_failed = true;
            return false;
        }
        offset += chunkSamples;
    }
    if (offset > 0)
        pimpl->pendingSamples.erase(pimpl->pendingSamples.begin(), pimpl->pendingSamples.begin() + offset);
    return true;
}

bool AudioEncoder::close()
{
    bool ok = !m_failed;
    auto fail = [this, &ok](const QString& error) {
        if (ok || m_lastError.isEmpty()) m_lastError = error;
        ok = false;
    };
    if (m_isOpen && pimpl->fmtCtx && pimpl->codecCtx) {
        if (ok && !pimpl->pendingSamples.empty()) {
            const int remFrames = static_cast<int>(pimpl->pendingSamples.size() / pimpl->channels);
            int ret = av_frame_make_writable(pimpl->frame);
            if (ret < 0) {
                fail(QString("Failed to prepare final encoder frame: %1").arg(avEncErrStr(ret)));
            } else {
                const uint8_t* inPtr[1] = { reinterpret_cast<const uint8_t*>(pimpl->pendingSamples.data()) };
                pimpl->frame->nb_samples = remFrames;
                ret = swr_convert(pimpl->swrCtx, pimpl->frame->extended_data, remFrames, inPtr, remFrames);
                if (ret != remFrames) {
                    fail(ret < 0 ? QString("Final audio conversion failed: %1").arg(avEncErrStr(ret))
                                 : QString("Final audio conversion returned an incomplete frame"));
                } else {
                    pimpl->frame->pts = pimpl->nextPts;
                    pimpl->nextPts += ret;
                    QString error;
                    if (!encodeAndWriteFrame(pimpl->fmtCtx, pimpl->codecCtx, pimpl->stream, pimpl->frame, pimpl->pkt, error))
                        fail(error);
                }
            }
        }
        if (ok) {
            QString error;
            if (!encodeAndWriteFrame(pimpl->fmtCtx, pimpl->codecCtx, pimpl->stream, nullptr, pimpl->pkt, error))
                fail(error);
        }
        const int ret = av_write_trailer(pimpl->fmtCtx);
        if (ret < 0) fail(QString("Failed to finalize output: %1").arg(avEncErrStr(ret)));
    }
    m_isOpen = false;
    if (pimpl->frame) av_frame_free(&pimpl->frame);
    if (pimpl->pkt) av_packet_free(&pimpl->pkt);
    if (pimpl->swrCtx) swr_free(&pimpl->swrCtx);
    if (pimpl->codecCtx) avcodec_free_context(&pimpl->codecCtx);
    if (pimpl->fmtCtx) {
        if (!(pimpl->fmtCtx->oformat->flags & AVFMT_NOFILE) && pimpl->fmtCtx->pb) {
            const int ret = avio_closep(&pimpl->fmtCtx->pb);
            if (ret < 0) fail(QString("Failed to close output: %1").arg(avEncErrStr(ret)));
        }
        avformat_free_context(pimpl->fmtCtx);
        pimpl->fmtCtx = nullptr;
    }
    pimpl->stream = nullptr;
    pimpl->pendingSamples.clear();
    m_failed = !ok;
    return ok;
}

bool AudioEncoder::encodeBuffer(const QString& filePath,
                                const QString& format,
                                const std::vector<float>& interleavedSamples,
                                int sampleRate,
                                int channels,
                                int bitDepth,
                                QString* errorOut)
{
    auto fail = [errorOut](const QString& message) {
        if (errorOut) *errorOut = message;
        return false;
    };
    if (filePath.isEmpty() || channels <= 0 || sampleRate <= 0 ||
        interleavedSamples.size() % static_cast<size_t>(channels) != 0)
        return fail("Invalid output path, sample rate, channel count, or interleaved sample buffer");

    const QFileInfo destination(filePath);
    // Never replace devices, directories or dangling links with a regular file.
    if ((destination.exists() || destination.isSymLink()) && !destination.isFile())
        return fail("Export destination is not a regular file");

    // Encode into a unique file in the destination directory. QSaveFile then
    // publishes only a fully finalized copy; direct-write fallback stays off.
    QTemporaryFile stage(QDir(destination.absolutePath()).filePath(".soundcore-export-XXXXXX"));
    if (!stage.open()) return fail(QString("Could not create temporary export: %1").arg(stage.errorString()));
    const QString stagePath = stage.fileName();
    stage.close();
    QString outputFormat = format;
    if (outputFormat.trimmed().isEmpty()) outputFormat = destination.suffix();
    if (outputFormat.isEmpty()) outputFormat = "WAV";
    AudioEncoder enc;
    if (!enc.open(stagePath, outputFormat, sampleRate, channels, bitDepth))
        return fail(enc.lastError());

    const size_t totalFrames = interleavedSamples.size() / static_cast<size_t>(channels);
    for (size_t offset = 0; offset < totalFrames;) {
        const int count = static_cast<int>(std::min<size_t>(65536, totalFrames - offset));
        if (!enc.writeFrames(interleavedSamples.data() + offset * channels, count)) {
            enc.close();
            return fail(enc.lastError());
        }
        offset += static_cast<size_t>(count);
    }
    if (!enc.close()) return fail(enc.lastError());

    QFile completed(stagePath);
    if (!completed.open(QIODevice::ReadOnly))
        return fail(QString("Could not read temporary export: %1").arg(completed.errorString()));
    QSaveFile target(filePath);
    target.setDirectWriteFallback(false);
    if (!target.open(QIODevice::WriteOnly))
        return fail(QString("Could not create export destination: %1").arg(target.errorString()));
    char buffer[65536];
    while (true) {
        const qint64 count = completed.read(buffer, sizeof(buffer));
        if (count < 0) {
            target.cancelWriting();
            return fail(QString("Could not read temporary export: %1").arg(completed.errorString()));
        }
        if (count == 0) break;
        if (target.write(buffer, count) != count) {
            target.cancelWriting();
            return fail(QString("Could not write export destination: %1").arg(target.errorString()));
        }
    }
    if (!target.commit()) return fail(QString("Could not finalize export: %1").arg(target.errorString()));
    if (errorOut) errorOut->clear();
    return true;
}
