#include "MixxxIntegration.h"
#include "core/audio/AudioDecoder.h"
#include "core/audio/AudioEncoder.h"
#include "core/audio/AudioEngine.h"
#include "core/audio/FileIdentity.h"
#include "core/settings/SettingsManager.h"
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QMutexLocker>
#include <QStandardPaths>
#include <QTimer>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <new>
#include <stdexcept>
#include <vector>

namespace {

// DJ DSP is calibrated for normalized audio. Allow 24 dB of float
// headroom while rejecting pathological finite inputs before analysis/DSP.
constexpr float maxDeckSample = 16.0f;

struct Biquad {
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f;
    float a1 = 0.0f, a2 = 0.0f;
    float z1[2] = {0.0f, 0.0f};
    float z2[2] = {0.0f, 0.0f};

    void reset()
    {
        z1[0] = z1[1] = 0.0f;
        z2[0] = z2[1] = 0.0f;
    }

    float process(float x, int ch)
    {
        const float y = b0 * x + z1[ch];
        const float next1 = b1 * x - a1 * y + z2[ch];
        const float next2 = b2 * x - a2 * y;
        if (!std::isfinite(y) || !std::isfinite(next1) || !std::isfinite(next2)) {
            // Do not let one bad sample permanently poison filter history.
            z1[ch] = z2[ch] = 0.0f;
            return 0.0f;
        }
        z1[ch] = next1;
        z2[ch] = next2;
        return y;
    }

    void setLowShelf(double sampleRate, double freq, double gainDb)
    {
        freq = std::clamp(freq, 20.0, sampleRate * 0.45);
        double A = std::pow(10.0, gainDb / 40.0);
        double w0 = 2.0 * M_PI * freq / sampleRate;
        double cosw0 = std::cos(w0);
        double sinw0 = std::sin(w0);
        double alpha = sinw0 / 2.0 * std::sqrt(2.0);
        double sqA2alpha = 2.0 * std::sqrt(A) * alpha;

        double a0 = (A + 1.0) + (A - 1.0) * cosw0 + sqA2alpha;
        b0 = static_cast<float>((A * ((A + 1.0) - (A - 1.0) * cosw0 + sqA2alpha)) / a0);
        b1 = static_cast<float>((2.0 * A * ((A - 1.0) - (A + 1.0) * cosw0)) / a0);
        b2 = static_cast<float>((A * ((A + 1.0) - (A - 1.0) * cosw0 - sqA2alpha)) / a0);
        a1 = static_cast<float>((-2.0 * ((A - 1.0) + (A + 1.0) * cosw0)) / a0);
        a2 = static_cast<float>(((A + 1.0) + (A - 1.0) * cosw0 - sqA2alpha) / a0);
    }

    void setHighShelf(double sampleRate, double freq, double gainDb)
    {
        freq = std::clamp(freq, 20.0, sampleRate * 0.45);
        double A = std::pow(10.0, gainDb / 40.0);
        double w0 = 2.0 * M_PI * freq / sampleRate;
        double cosw0 = std::cos(w0);
        double sinw0 = std::sin(w0);
        double alpha = sinw0 / 2.0 * std::sqrt(2.0);
        double sqA2alpha = 2.0 * std::sqrt(A) * alpha;

        double a0 = (A + 1.0) - (A - 1.0) * cosw0 + sqA2alpha;
        b0 = static_cast<float>((A * ((A + 1.0) + (A - 1.0) * cosw0 + sqA2alpha)) / a0);
        b1 = static_cast<float>((-2.0 * A * ((A - 1.0) + (A + 1.0) * cosw0)) / a0);
        b2 = static_cast<float>((A * ((A + 1.0) + (A - 1.0) * cosw0 - sqA2alpha)) / a0);
        a1 = static_cast<float>((2.0 * ((A - 1.0) - (A + 1.0) * cosw0)) / a0);
        a2 = static_cast<float>(((A + 1.0) - (A - 1.0) * cosw0 - sqA2alpha) / a0);
    }

    void setPeaking(double sampleRate, double freq, double q, double gainDb)
    {
        freq = std::clamp(freq, 20.0, sampleRate * 0.45);
        double A = std::pow(10.0, gainDb / 40.0);
        double w0 = 2.0 * M_PI * freq / sampleRate;
        double cosw0 = std::cos(w0);
        double alpha = std::sin(w0) / (2.0 * q);

        double a0 = 1.0 + alpha / A;
        b0 = static_cast<float>((1.0 + alpha * A) / a0);
        b1 = static_cast<float>((-2.0 * cosw0) / a0);
        b2 = static_cast<float>((1.0 - alpha * A) / a0);
        a1 = static_cast<float>((-2.0 * cosw0) / a0);
        a2 = static_cast<float>((1.0 - alpha / A) / a0);
    }

    void setLowPass(double sampleRate, double freq, double q)
    {
        freq = std::clamp(freq, 20.0, sampleRate * 0.45);
        q = std::max(0.5, q);
        double w0 = 2.0 * M_PI * freq / sampleRate;
        double cosw0 = std::cos(w0);
        double alpha = std::sin(w0) / (2.0 * q);
        double a0 = 1.0 + alpha;
        b0 = static_cast<float>(((1.0 - cosw0) / 2.0) / a0);
        b1 = static_cast<float>((1.0 - cosw0) / a0);
        b2 = static_cast<float>(((1.0 - cosw0) / 2.0) / a0);
        a1 = static_cast<float>((-2.0 * cosw0) / a0);
        a2 = static_cast<float>((1.0 - alpha) / a0);
    }

    void setHighPass(double sampleRate, double freq, double q)
    {
        freq = std::clamp(freq, 20.0, sampleRate * 0.45);
        q = std::max(0.5, q);
        double w0 = 2.0 * M_PI * freq / sampleRate;
        double cosw0 = std::cos(w0);
        double alpha = std::sin(w0) / (2.0 * q);
        double a0 = 1.0 + alpha;
        b0 = static_cast<float>(((1.0 + cosw0) / 2.0) / a0);
        b1 = static_cast<float>((-(1.0 + cosw0)) / a0);
        b2 = static_cast<float>(((1.0 + cosw0) / 2.0) / a0);
        a1 = static_cast<float>((-2.0 * cosw0) / a0);
        a2 = static_cast<float>((1.0 - alpha) / a0);
    }
};

struct EffectSlot {
    QString name;
    bool enabled = false;
    float mix = 0.5f;
    float depth = 0.5f;
    float rate = 0.5f;
    float feedback = 0.4f;
    std::vector<float> delayBuf;
    size_t delayWritePos = 0;
    size_t historyFrames = 0;
    size_t delaySamples = 1;
    double lfoPhase = 0.0;
    float compressorEnvelope = 0.0f;
    float compressorAttack = 0.0f;
    float compressorRelease = 0.0f;
    Biquad filter;

    // Reset the logical history in constant time; old delay cells cannot be
    // read until enough new samples have overwritten them.
    void resetHistory()
    {
        delayWritePos = 0;
        historyFrames = 0;
        lfoPhase = 0.0;
        compressorEnvelope = 0.0f;
        filter.reset();
    }
};

struct DeckState {
    QString filePath;
    QString title;
    QString artist;
    double durationSeconds = 0.0;
    double bpm = 120.0;
    int sampleRate = 48000;
    double processingRate = 48000.0;
    int channels = 2;
    std::vector<float> samples; // interleaved stereo
    QVector<float> peaks;

    double framePos = 0.0;
    bool playing = false;
    quint64 transportVersion = 0;
    double rate = 1.0;
    float volume = 0.8f;

    float eqHigh = 1.0f;
    float eqMid = 1.0f;
    float eqLow = 1.0f;
    Biquad bqLow;
    Biquad bqMid;
    Biquad bqHigh;

    float filterFreq = 20000.0f;
    float filterRes = 0.0f;
    bool filterActive = false;
    Biquad bqFilter;

    bool loopEnabled = false;
    double loopStart = 0.0; // normalized 0..1
    double loopEnd = 1.0;

    std::array<double, 8> hotcues = {-1.0, -1.0, -1.0, -1.0, -1.0, -1.0, -1.0, -1.0};
    std::array<EffectSlot, 4> effects;

    void updateEqFilters(double sr)
    {
        auto toDb = [](float v) {
            if (v <= 0.01f) return -24.0;
            if (v <= 1.0f) return 20.0 * std::log10(static_cast<double>(v));
            return (static_cast<double>(v) - 1.0) * 12.0;
        };
        bqLow.setLowShelf(sr, 250.0, toDb(eqLow));
        bqMid.setPeaking(sr, 1000.0, 0.9, toDb(eqMid));
        bqHigh.setHighShelf(sr, 4000.0, toDb(eqHigh));
    }

    void updateFilter(double sr)
    {
        if (filterFreq >= 19500.0f && filterRes <= 0.05f) {
            filterActive = false;
            return;
        }
        filterActive = true;
        double q = 0.707 + static_cast<double>(filterRes) * 6.0;
        if (filterFreq <= 12000.0f) {
            bqFilter.setLowPass(sr, filterFreq, q);
        } else {
            bqFilter.setHighPass(sr, (filterFreq - 12000.0f) * 0.5 + 40.0, q);
        }
    }
};

static double estimateBpmSimple(const std::vector<float>& samples, int channels, int sampleRate)
{
    if (samples.empty() || sampleRate <= 0 || channels <= 0)
        return 120.0;

    // Energy envelope autocorrelation over first 30 seconds
    int maxFrames = std::min(static_cast<int>(samples.size()) / channels, sampleRate * 30);
    const int hop = 512;
    int numBins = maxFrames / hop;
    if (numBins < 64)
        return 120.0;

    std::vector<float> energy(numBins, 0.0f);
    for (int b = 0; b < numBins; ++b) {
        double sum = 0.0;
        for (int i = 0; i < hop; ++i) {
            int idx = (b * hop + i) * channels;
            float s = samples[idx];
            sum += static_cast<double>(s) * s;
        }
        energy[b] = static_cast<float>(sum / hop);
    }

    // Onset difference
    std::vector<float> diff(numBins, 0.0f);
    for (int b = 1; b < numBins; ++b) {
        diff[b] = std::max(0.0f, energy[b] - energy[b - 1]);
    }

    double binRate = static_cast<double>(sampleRate) / hop;
    int minLag = std::max(1, static_cast<int>(binRate * 60.0 / 180.0)); // 180 BPM
    int maxLag = std::min(numBins / 2, static_cast<int>(binRate * 60.0 / 70.0)); // 70 BPM

    double bestCorr = -1.0;
    int bestLag = minLag;
    for (int lag = minLag; lag <= maxLag; ++lag) {
        double corr = 0.0;
        for (int i = 0; i < numBins - lag; ++i) {
            corr += diff[i] * diff[i + lag];
        }
        if (corr > bestCorr) {
            bestCorr = corr;
            bestLag = lag;
        }
    }

    if (bestCorr <= 0.0)
        return 120.0;

    double bpm = (60.0 * binRate) / bestLag;
    while (bpm < 80.0) bpm *= 2.0;
    while (bpm > 170.0) bpm /= 2.0;
    return std::round(bpm * 10.0) / 10.0;
}

} // namespace

struct MixxxIntegration::Impl {
    bool initialized = false;
    int audioCallbackId = -1;
    QMutex mutex;
    std::array<DeckState, 4> decks;
    float crossfaderValue = 0.0f;
    float masterVolume = 0.85f;
    QString protectedProjectPath;
    std::atomic<float> levelL{0.0f};
    std::atomic<float> levelR{0.0f};

    bool recording = false;
    quint64 recordingGeneration = 0;
    double recordingSampleRate = 0.0;
    QString recordingPath;
    // A callback failure can happen just before an exit/stop request, before
    // its queued UI notification runs. Retain it until stop or a new take.
    QString pendingRecordingError;
    AudioEncoder encoder;
    QMutex recordMutex;

    QVector<LibraryTrack> library;
    QTimer* uiTimer = nullptr;
    double lastPosEmit[4] = {-1.0, -1.0, -1.0, -1.0};
};

MixxxIntegration::MixxxIntegration(QObject* parent)
    : QObject(parent), pimpl(std::make_unique<Impl>())
{
    for (auto& d : pimpl->decks) {
        d.updateEqFilters(d.processingRate);
    }
}

MixxxIntegration::~MixxxIntegration()
{
    shutdown();
}

bool MixxxIntegration::initialize()
{
    if (pimpl->initialized)
        return true;

    qInfo() << "Initializing Soundcore DJ Engine...";

    // Register real-time audio callback with AudioEngine
    pimpl->audioCallbackId = AudioEngine::instance().registerAudioCallback(
        [this](const float* /*input*/, int /*inCh*/, float* output, int outCh, int frames, double sr) {
            if (AudioEngine::instance().getMode() != AudioEngine::Mode::DJ)
                return;
            if (output && outCh > 0) {
                renderFrames(output, frames, outCh, sr);
            }
        });

    // Periodic UI updates (playhead + meters)
    pimpl->uiTimer = new QTimer(this);
    pimpl->uiTimer->setInterval(33); // ~30 fps
    connect(pimpl->uiTimer, &QTimer::timeout, this, [this]() {
        for (int i = 0; i < 4; ++i) {
            double pos = 0.0;
            bool playing = false;
            {
                QMutexLocker locker(&pimpl->mutex);
                auto& d = pimpl->decks[i];
                if (!d.samples.empty()) {
                    double totalFrames = static_cast<double>(d.samples.size() / d.channels);
                    pos = std::clamp(d.framePos / totalFrames, 0.0, 1.0);
                    playing = d.playing;
                }
            }
            if (playing || std::abs(pos - pimpl->lastPosEmit[i]) > 0.0005) {
                pimpl->lastPosEmit[i] = pos;
                emit deckPositionChanged(i + 1, pos);
            }
        }
        emit masterLevelsChanged(pimpl->levelL.load(std::memory_order_relaxed),
                                 pimpl->levelR.load(std::memory_order_relaxed));
    });
    pimpl->uiTimer->start();

    // Scan configured music library paths
    QStringList dirs = SettingsManager::instance().musicLibraryPaths();
    if (dirs.isEmpty()) {
        QString musicDir = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
        if (!musicDir.isEmpty() && QDir(musicDir).exists()) {
            dirs << musicDir;
        }
    }
    if (!dirs.isEmpty()) {
        scanLibrary(dirs);
    }

    pimpl->initialized = true;
    qInfo() << "Soundcore DJ Engine initialized";
    return true;
}

void MixxxIntegration::shutdown()
{
    if (!pimpl->initialized)
        return;

    if (pimpl->uiTimer) {
        pimpl->uiTimer->stop();
        pimpl->uiTimer->deleteLater();
        pimpl->uiTimer = nullptr;
    }

    if (pimpl->audioCallbackId != -1) {
        AudioEngine::instance().unregisterAudioCallback(pimpl->audioCallbackId);
        pimpl->audioCallbackId = -1;
    }
    {
        QMutexLocker locker(&pimpl->mutex);
        for (auto& deck : pimpl->decks) {
            ++deck.transportVersion;
            deck.playing = false;
        }
    }

    stopRecording();
    stopBroadcast();

    pimpl->initialized = false;
    qInfo() << "Soundcore DJ Engine shutdown";
}

int MixxxIntegration::deckCount() const
{
    return 4;
}

bool MixxxIntegration::loadTrack(int deck, const QString& filePath)
{
    if (deck < 1 || deck > 4)
        return false;

    if (!QFileInfo::exists(filePath)) {
        emit errorOccurred(QString("File not found: %1").arg(filePath));
        return false;
    }

    double targetSr = AudioEngine::instance().sampleRate();
    if (targetSr <= 0.0) targetSr = 48000.0;

    AudioDecoder::DecodedAudio decoded = AudioDecoder::decodeFile(filePath, static_cast<int>(targetSr), 2);
    if (!decoded.valid) {
        emit errorOccurred(decoded.error);
        return false;
    }

    if (std::any_of(decoded.samples.cbegin(), decoded.samples.cend(),
                    [](float sample) { return std::abs(sample) > maxDeckSample; })) {
        emit errorOccurred(tr("Track contains samples outside the supported DJ range (−16 to +16)."));
        return false;
    }
    QVector<float> peaks = AudioDecoder::computeWaveformPeaks(decoded.samples, 2, 600);
    double bpm = estimateBpmSimple(decoded.samples, 2, decoded.sampleRate);

    {
        QMutexLocker locker(&pimpl->mutex);
        auto& d = pimpl->decks[deck - 1];
        ++d.transportVersion;
        d.playing = false;
        d.framePos = 0.0;
        d.filePath = filePath;
        d.title = decoded.title;
        d.artist = decoded.artist;
        d.durationSeconds = decoded.durationSeconds;
        d.sampleRate = decoded.sampleRate;
        d.channels = 2;
        d.samples = std::move(decoded.samples);
        d.peaks = std::move(peaks);
        d.bpm = bpm;
        d.bqLow.reset();
        d.bqMid.reset();
        d.bqHigh.reset();
        d.bqFilter.reset();
        for (auto& fx : d.effects) fx.resetHistory();
        d.loopEnabled = false;
        d.loopStart = 0.0;
        d.loopEnd = 1.0;
        d.hotcues.fill(-1.0);
        pimpl->lastPosEmit[deck - 1] = 0.0;
    }

    emit deckPlayingChanged(deck, false);
    emit deckPositionChanged(deck, 0.0);
    emit deckLoaded(deck, filePath);
    qInfo() << "Loaded track on deck" << deck << ":" << filePath << "(" << decoded.durationSeconds << "s," << bpm << "BPM)";
    return true;
}

bool MixxxIntegration::isDeckLoaded(int deck) const
{
    if (deck < 1 || deck > 4) return false;
    QMutexLocker locker(&pimpl->mutex);
    return !pimpl->decks[deck - 1].samples.empty();
}

bool MixxxIntegration::isPlaying(int deck) const
{
    if (deck < 1 || deck > 4) return false;
    QMutexLocker locker(&pimpl->mutex);
    return pimpl->decks[deck - 1].playing;
}

QString MixxxIntegration::trackPath(int deck) const
{
    if (deck < 1 || deck > 4) return QString();
    QMutexLocker locker(&pimpl->mutex);
    return pimpl->decks[deck - 1].filePath;
}

QString MixxxIntegration::trackTitle(int deck) const
{
    if (deck < 1 || deck > 4) return QString();
    QMutexLocker locker(&pimpl->mutex);
    return pimpl->decks[deck - 1].title;
}

QString MixxxIntegration::trackArtist(int deck) const
{
    if (deck < 1 || deck > 4) return QString();
    QMutexLocker locker(&pimpl->mutex);
    return pimpl->decks[deck - 1].artist;
}

double MixxxIntegration::trackDuration(int deck) const
{
    if (deck < 1 || deck > 4) return 0.0;
    QMutexLocker locker(&pimpl->mutex);
    return pimpl->decks[deck - 1].durationSeconds;
}

double MixxxIntegration::estimatedBpm(int deck) const
{
    if (deck < 1 || deck > 4) return 120.0;
    QMutexLocker locker(&pimpl->mutex);
    return pimpl->decks[deck - 1].bpm;
}

QVector<float> MixxxIntegration::waveformPeaks(int deck, int numPeaks) const
{
    if (deck < 1 || deck > 4) return {};
    QMutexLocker locker(&pimpl->mutex);
    const auto& d = pimpl->decks[deck - 1];
    if (numPeaks == 600 || d.samples.empty())
        return d.peaks;
    return AudioDecoder::computeWaveformPeaks(d.samples, d.channels, numPeaks);
}

void MixxxIntegration::play(int deck)
{
    if (deck < 1 || deck > 4) return;
    bool changed = false;
    bool restarted = false;
    {
        QMutexLocker locker(&pimpl->mutex);
        auto& d = pimpl->decks[deck - 1];
        if (!d.samples.empty()) {
            size_t totalFrames = d.samples.size() / d.channels;
            if (d.framePos >= static_cast<double>(totalFrames)) {
                d.framePos = 0.0;
                restarted = true;
            }
            if (!d.playing) {
                ++d.transportVersion;
                d.playing = true;
                changed = true;
            }
        }
    }
    if (restarted) emit deckPositionChanged(deck, 0.0);
    if (changed) emit deckPlayingChanged(deck, true);
}

void MixxxIntegration::pause(int deck)
{
    if (deck < 1 || deck > 4) return;
    bool changed = false;
    {
        QMutexLocker locker(&pimpl->mutex);
        auto& d = pimpl->decks[deck - 1];
        if (d.playing) {
            ++d.transportVersion;
            d.playing = false;
            changed = true;
        }
    }
    if (changed) emit deckPlayingChanged(deck, false);
}

void MixxxIntegration::stop(int deck)
{
    if (deck < 1 || deck > 4) return;
    {
        QMutexLocker locker(&pimpl->mutex);
        auto& d = pimpl->decks[deck - 1];
        ++d.transportVersion;
        d.playing = false;
        d.framePos = 0.0;
    }
    emit deckPlayingChanged(deck, false);
    emit deckPositionChanged(deck, 0.0);
}

void MixxxIntegration::setPosition(int deck, double position)
{
    if (!std::isfinite(position)) return;
    if (deck < 1 || deck > 4) return;
    position = qBound(0.0, position, 1.0);
    {
        QMutexLocker locker(&pimpl->mutex);
        auto& d = pimpl->decks[deck - 1];
        if (d.samples.empty()) return;
        double totalFrames = static_cast<double>(d.samples.size() / d.channels);
        d.framePos = position * totalFrames;
    }
    emit deckPositionChanged(deck, position);
}

double MixxxIntegration::position(int deck) const
{
    if (deck < 1 || deck > 4) return 0.0;
    QMutexLocker locker(&pimpl->mutex);
    const auto& d = pimpl->decks[deck - 1];
    if (d.samples.empty()) return 0.0;
    double totalFrames = static_cast<double>(d.samples.size() / d.channels);
    return std::clamp(d.framePos / totalFrames, 0.0, 1.0);
}

void MixxxIntegration::setRate(int deck, double rate)
{
    if (!std::isfinite(rate)) return;
    if (deck < 1 || deck > 4) return;
    rate = qBound(0.25, rate, 4.0);
    {
        QMutexLocker locker(&pimpl->mutex);
        pimpl->decks[deck - 1].rate = rate;
    }
    emit deckRateChanged(deck, rate);
}

double MixxxIntegration::rate(int deck) const
{
    if (deck < 1 || deck > 4) return 1.0;
    QMutexLocker locker(&pimpl->mutex);
    return pimpl->decks[deck - 1].rate;
}

void MixxxIntegration::setVolume(int deck, float volume)
{
    if (!std::isfinite(volume)) return;
    if (deck < 1 || deck > 4) return;
    volume = qBound(0.0f, volume, 1.0f);
    {
        QMutexLocker locker(&pimpl->mutex);
        pimpl->decks[deck - 1].volume = volume;
    }
    emit deckVolumeChanged(deck, volume);
}

float MixxxIntegration::volume(int deck) const
{
    if (deck < 1 || deck > 4) return 0.8f;
    QMutexLocker locker(&pimpl->mutex);
    return pimpl->decks[deck - 1].volume;
}

void MixxxIntegration::setEq(int deck, float high, float mid, float low)
{
    if (!std::isfinite(high) || !std::isfinite(mid) || !std::isfinite(low)) return;
    if (deck < 1 || deck > 4) return;
    high = qBound(0.0f, high, 2.0f);
    mid = qBound(0.0f, mid, 2.0f);
    low = qBound(0.0f, low, 2.0f);
    {
        QMutexLocker locker(&pimpl->mutex);
        auto& d = pimpl->decks[deck - 1];
        d.eqHigh = high;
        d.eqMid = mid;
        d.eqLow = low;
        d.updateEqFilters(d.processingRate);
    }
    emit deckEqChanged(deck, high, mid, low);
}

void MixxxIntegration::setFilter(int deck, float frequency, float resonance)
{
    if (!std::isfinite(frequency) || !std::isfinite(resonance)) return;
    if (deck < 1 || deck > 4) return;
    {
        QMutexLocker locker(&pimpl->mutex);
        auto& d = pimpl->decks[deck - 1];
        d.filterFreq = qBound(20.0f, frequency, 20000.0f);
        d.filterRes = qBound(0.0f, resonance, 1.0f);
        d.updateFilter(d.processingRate);
    }
}

void MixxxIntegration::triggerHotcue(int deck, int hotcue)
{
    if (deck < 1 || deck > 4 || hotcue < 1 || hotcue > 8) return;
    double jumpPos = -1.0;
    {
        QMutexLocker locker(&pimpl->mutex);
        auto& d = pimpl->decks[deck - 1];
        if (d.samples.empty()) return;
        double totalFrames = static_cast<double>(d.samples.size() / d.channels);
        double& stored = d.hotcues[hotcue - 1];
        if (stored < 0.0) {
            stored = std::clamp(d.framePos / totalFrames, 0.0, 1.0);
        } else {
            d.framePos = stored * totalFrames;
            jumpPos = stored;
        }
    }
    if (jumpPos >= 0.0) {
        emit deckPositionChanged(deck, jumpPos);
    }
}

void MixxxIntegration::setHotcue(int deck, int hotcue, double pos)
{
    if (!std::isfinite(pos)) return;
    if (deck < 1 || deck > 4 || hotcue < 1 || hotcue > 8) return;
    QMutexLocker locker(&pimpl->mutex);
    pimpl->decks[deck - 1].hotcues[hotcue - 1] = qBound(0.0, pos, 1.0);
}

void MixxxIntegration::clearHotcue(int deck, int hotcue)
{
    if (deck < 1 || deck > 4 || hotcue < 1 || hotcue > 8) return;
    QMutexLocker locker(&pimpl->mutex);
    pimpl->decks[deck - 1].hotcues[hotcue - 1] = -1.0;
}

double MixxxIntegration::hotcuePosition(int deck, int hotcue) const
{
    if (deck < 1 || deck > 4 || hotcue < 1 || hotcue > 8) return -1.0;
    QMutexLocker locker(&pimpl->mutex);
    return pimpl->decks[deck - 1].hotcues[hotcue - 1];
}

bool MixxxIntegration::setLoop(int deck, bool enabled, double start, double end)
{
    if (deck < 1 || deck > 4 || !std::isfinite(start) || !std::isfinite(end)) return false;
    start = qBound(0.0, start, 1.0);
    end = qBound(0.0, end, 1.0);
    if (start > end) std::swap(start, end);
    bool valid = true;
    {
        QMutexLocker locker(&pimpl->mutex);
        auto& d = pimpl->decks[deck - 1];
        const size_t totalFrames = d.samples.size() / d.channels;
        if (enabled && (totalFrames == 0 || (end - start) * totalFrames < 1.0)) {
            valid = false;
        } else {
            d.loopEnabled = enabled;
            if (enabled) { d.loopStart = start; d.loopEnd = end; }
        }
    }
    if (!valid) emit errorOccurred(tr("Load a track and select a loop at least one frame long."));
    return valid;
}

void MixxxIntegration::syncDeck(int deck)
{
    if (deck < 1 || deck > 4) return;
    double targetRate = 1.0;
    bool found = false;
    {
        QMutexLocker locker(&pimpl->mutex);
        const auto& self = pimpl->decks[deck - 1];
        if (!self.samples.empty() && self.bpm > 0.0) {
            for (int i = 0; i < 4; ++i) {
                if (i != deck - 1 && pimpl->decks[i].playing && pimpl->decks[i].bpm > 0.0) {
                    double effectiveBpm = pimpl->decks[i].bpm * pimpl->decks[i].rate;
                    targetRate = qBound(0.25, effectiveBpm / self.bpm, 4.0);
                    found = true;
                    break;
                }
            }
        }
        if (found) pimpl->decks[deck - 1].rate = targetRate;
    }
    if (found) emit deckRateChanged(deck, targetRate);
    else emit errorOccurred(tr("Load a track and start another deck before syncing tempo."));
}

void MixxxIntegration::setCrossfader(float value)
{
    if (!std::isfinite(value)) return;
    value = qBound(-1.0f, value, 1.0f);
    {
        QMutexLocker locker(&pimpl->mutex);
        pimpl->crossfaderValue = value;
    }
    emit crossfaderChanged(value);
}

float MixxxIntegration::crossfader() const
{
    QMutexLocker locker(&pimpl->mutex);
    return pimpl->crossfaderValue;
}

void MixxxIntegration::setCue(int deck, bool enabled)
{
    if (deck < 1 || deck > 4) return;
    if (enabled) emit errorOccurred(tr("Headphone cue output is not supported yet."));
}

bool MixxxIntegration::cue(int deck) const
{
    Q_UNUSED(deck);
    return false;
}

void MixxxIntegration::setMasterVolume(float volume)
{
    if (!std::isfinite(volume)) return;
    volume = qBound(0.0f, volume, 1.5f);
    {
        QMutexLocker locker(&pimpl->mutex);
        pimpl->masterVolume = volume;
    }
    emit masterVolumeChanged(volume);
}

float MixxxIntegration::masterVolume() const
{
    QMutexLocker locker(&pimpl->mutex);
    return pimpl->masterVolume;
}

void MixxxIntegration::clearMasterLevels()
{
    pimpl->levelL.store(0.0f, std::memory_order_relaxed);
    pimpl->levelR.store(0.0f, std::memory_order_relaxed);
    emit masterLevelsChanged(0.0f, 0.0f);
}

float MixxxIntegration::masterLevelLeft() const
{
    return pimpl->levelL.load(std::memory_order_relaxed);
}

float MixxxIntegration::masterLevelRight() const
{
    return pimpl->levelR.load(std::memory_order_relaxed);
}

void MixxxIntegration::scanLibrary(const QStringList& directories)
{
    QVector<LibraryTrack> found;
    QStringList filters = {"*.mp3", "*.wav", "*.flac", "*.ogg", "*.opus", "*.m4a", "*.aac", "*.aiff"};

    for (const QString& dirPath : directories) {
        QDir dir(dirPath);
        if (!dir.exists()) continue;

        QDirIterator it(dirPath, filters, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext() && found.size() < 2000) {
            QString filePath = it.next();
            AudioDecoder::DecodedAudio meta = AudioDecoder::readMetadata(filePath);
            LibraryTrack track;
            track.filePath = filePath;
            track.title = meta.title.isEmpty() ? QFileInfo(filePath).completeBaseName() : meta.title;
            track.artist = meta.artist.isEmpty() ? tr("Unknown Artist") : meta.artist;
            track.album = meta.album;
            track.durationSeconds = meta.durationSeconds;
            track.bpm = 120.0;
            track.key = "-";
            found.append(track);
        }
    }

    {
        QMutexLocker locker(&pimpl->mutex);
        pimpl->library = std::move(found);
    }
    emit libraryUpdated();
}

QVector<MixxxIntegration::LibraryTrack> MixxxIntegration::libraryTracks() const
{
    QMutexLocker locker(&pimpl->mutex);
    return pimpl->library;
}

QStringList MixxxIntegration::searchLibrary(const QString& query)
{
    QMutexLocker locker(&pimpl->mutex);
    QStringList results;
    for (const auto& t : pimpl->library) {
        if (query.isEmpty() ||
            t.title.contains(query, Qt::CaseInsensitive) ||
            t.artist.contains(query, Qt::CaseInsensitive) ||
            t.filePath.contains(query, Qt::CaseInsensitive)) {
            results << t.filePath;
        }
    }
    return results;
}

QStringList MixxxIntegration::getCrates()
{
    return QStringList() << "All Tracks" << "Recently Added" << "Recordings";
}

QStringList MixxxIntegration::getPlaylistTracks(const QString& playlistName)
{
    QVector<LibraryTrack> copy;
    {
        QMutexLocker locker(&pimpl->mutex);
        copy = pimpl->library;
    }

    if (playlistName.compare("Recordings", Qt::CaseInsensitive) == 0) {
        QString recDir = SettingsManager::instance().value("recording/directory").toString();
        QStringList results;
        for (const auto& t : copy) {
            if ((!recDir.isEmpty() && t.filePath.startsWith(recDir)) ||
                t.filePath.contains("mix", Qt::CaseInsensitive) ||
                t.filePath.contains("rec", Qt::CaseInsensitive)) {
                results << t.filePath;
            }
        }
        return results;
    }

    if (playlistName.compare("Recently Added", Qt::CaseInsensitive) == 0) {
        std::sort(copy.begin(), copy.end(), [](const LibraryTrack& a, const LibraryTrack& b) {
            return QFileInfo(a.filePath).lastModified() > QFileInfo(b.filePath).lastModified();
        });
        QStringList results;
        for (int i = 0; i < copy.size() && i < 50; ++i) {
            results << copy[i].filePath;
        }
        return results;
    }

    QStringList all;
    for (const auto& t : copy) {
        all << t.filePath;
    }
    return all;
}

QStringList MixxxIntegration::availableEffects() const
{
    return QStringList() << "Filter" << "Flanger" << "Phaser" << "Reverb"
                         << "Delay" << "Bitcrusher" << "Distortion" << "Compressor";
}

bool MixxxIntegration::enableEffect(int deck, int effectSlot, const QString& effectName)
{
    if (deck < 1 || deck > 4 || effectSlot < 1 || effectSlot > 4 ||
        (!effectName.isEmpty() && !availableEffects().contains(effectName)))
        return false;

    // Allocate outside the audio callback. The capacities cover the longest
    // delay at every supported output rate (up to 768 kHz).
    std::vector<float> buffer;
    try {
        if (effectName == "Delay" || effectName == "Reverb")
            buffer.resize((384000 + 1) * 2);
        else if (effectName == "Flanger" || effectName == "Phaser")
            buffer.resize((6912 + 2) * 2);
    } catch (const std::bad_alloc&) {
        emit errorOccurred(tr("Not enough memory to enable the effect."));
        return false;
    } catch (const std::length_error&) {
        emit errorOccurred(tr("Effect buffer is too large."));
        return false;
    }
    {
        QMutexLocker locker(&pimpl->mutex);
        auto& slot = pimpl->decks[deck - 1].effects[effectSlot - 1];
        slot.name = effectName;
        slot.enabled = !effectName.isEmpty();
        slot.delayBuf.swap(buffer);
        slot.resetHistory();
    }
    emit deckEffectChanged(deck, effectSlot, effectName, !effectName.isEmpty());
    return true;
}

void MixxxIntegration::setEffectBypass(int deck, int effectSlot, bool bypass)
{
    if (deck < 1 || deck > 4 || effectSlot < 1 || effectSlot > 4) return;
    QString name;
    bool enabled;
    {
        QMutexLocker locker(&pimpl->mutex);
        auto& fx = pimpl->decks[deck - 1].effects[effectSlot - 1];
        name = fx.name;
        enabled = !bypass && !name.isEmpty();
        if (fx.enabled == enabled) return;
        fx.enabled = enabled;
        // A bypassed effect must not replay stale audio when re-enabled.
        if (enabled) fx.resetHistory();
    }
    emit deckEffectChanged(deck, effectSlot, name, enabled);
}

void MixxxIntegration::setEffectParameter(int deck, int effectSlot, const QString& param, float value)
{
    if (!std::isfinite(value) || deck < 1 || deck > 4 || effectSlot < 1 || effectSlot > 4) return;
    value = qBound(0.0f, value, 1.0f);
    QString name;
    {
        QMutexLocker locker(&pimpl->mutex);
        auto& slot = pimpl->decks[deck - 1].effects[effectSlot - 1];
        if (param.compare("Mix", Qt::CaseInsensitive) == 0) { name = "Mix"; slot.mix = value; }
        else if (param.compare("Depth", Qt::CaseInsensitive) == 0) { name = "Depth"; slot.depth = value; }
        else if (param.compare("Rate", Qt::CaseInsensitive) == 0) { name = "Rate"; slot.rate = value; }
        else if (param.compare("Feedback", Qt::CaseInsensitive) == 0) { name = "Feedback"; slot.feedback = value; }
    }
    if (!name.isEmpty()) emit deckEffectParameterChanged(deck, effectSlot, name, value);
}

float MixxxIntegration::effectParameter(int deck, int effectSlot, const QString& param) const
{
    if (deck < 1 || deck > 4 || effectSlot < 1 || effectSlot > 4) return 0.0f;
    QMutexLocker locker(&pimpl->mutex);
    const auto& slot = pimpl->decks[deck - 1].effects[effectSlot - 1];
    if (param.compare("Mix", Qt::CaseInsensitive) == 0) return slot.mix;
    if (param.compare("Depth", Qt::CaseInsensitive) == 0) return slot.depth;
    if (param.compare("Rate", Qt::CaseInsensitive) == 0) return slot.rate;
    if (param.compare("Feedback", Qt::CaseInsensitive) == 0) return slot.feedback;
    return 0.0f;
}

QString MixxxIntegration::effectName(int deck, int effectSlot) const
{
    if (deck < 1 || deck > 4 || effectSlot < 1 || effectSlot > 4) return {};
    QMutexLocker locker(&pimpl->mutex);
    return pimpl->decks[deck - 1].effects[effectSlot - 1].name;
}

bool MixxxIntegration::isEffectEnabled(int deck, int effectSlot) const
{
    if (deck < 1 || deck > 4 || effectSlot < 1 || effectSlot > 4) return false;
    QMutexLocker locker(&pimpl->mutex);
    return pimpl->decks[deck - 1].effects[effectSlot - 1].enabled;
}

void MixxxIntegration::setProtectedProjectPath(const QString& filePath)
{
    QMutexLocker locker(&pimpl->mutex);
    pimpl->protectedProjectPath = filePath;
}

bool MixxxIntegration::startRecording(const QString& filePath)
{
    QString projectPath;
    QStringList deckPaths;
    {
        QMutexLocker locker(&pimpl->mutex);
        projectPath = pimpl->protectedProjectPath;
        for (const auto& deck : pimpl->decks) deckPaths.append(deck.filePath);
    }
    // Check outside the audio/deck locks; emitting an error while locked could
    // deadlock a listener that reads deck state.
    if (AudioFileSafety::sameFile(projectPath, filePath)) {
        emit errorOccurred(tr("Cannot record a DJ mix over the current project file."));
        return false;
    }
    for (const QString& path : deckPaths) {
        if (AudioFileSafety::sameFile(path, filePath)) {
            emit errorOccurred(tr("Cannot record a DJ mix over a loaded deck track."));
            return false;
        }
    }
    QString error;
    bool started = false;
    {
        QMutexLocker recLock(&pimpl->recordMutex);
        if (pimpl->recording) return false;
        QString format = QFileInfo(filePath).suffix().toUpper();
        if (format.isEmpty()) format = "WAV";
        double sr = AudioEngine::instance().sampleRate();
        if (sr <= 0.0) sr = 48000.0;
        if (!pimpl->encoder.open(filePath, format, static_cast<int>(sr), 2, 16)) {
            error = pimpl->encoder.lastError();
        } else {
            ++pimpl->recordingGeneration;
            pimpl->pendingRecordingError.clear();
            pimpl->recording = true;
            pimpl->recordingSampleRate = sr;
            pimpl->recordingPath = filePath;
            started = true;
        }
    }
    if (!started) {
        emit errorOccurred(error.isEmpty() ? tr("Failed to start DJ mix recording") : error);
        return false;
    }
    emit recordingStarted(filePath);
    qInfo() << "DJ Mix recording started:" << filePath;
    return true;
}

bool MixxxIntegration::stopRecording()
{
    QString error;
    QString path;
    bool stopped = false;
    {
        QMutexLocker recLock(&pimpl->recordMutex);
        if (!pimpl->recording) {
            error = pimpl->pendingRecordingError;
            pimpl->pendingRecordingError.clear();
            if (error.isEmpty()) return true;
        } else {
            if (!pimpl->encoder.close()) {
                error = pimpl->encoder.lastError();
                if (error.isEmpty()) error = tr("Could not finalize the output file.");
            }
            pimpl->recording = false;
            ++pimpl->recordingGeneration;
            path = pimpl->recordingPath;
            pimpl->recordingPath.clear();
            stopped = true;
        }
    }
    if (!error.isEmpty()) emit errorOccurred(tr("DJ mix recording failed: %1").arg(error));
    else qInfo() << "DJ Mix recording stopped:" << path;
    if (stopped) emit recordingStopped();
    return error.isEmpty();
}

bool MixxxIntegration::isRecording() const
{
    QMutexLocker recLock(&pimpl->recordMutex);
    return pimpl->recording;
}

bool MixxxIntegration::startBroadcast(const QString& server, int port, const QString& mount, const QString& password)
{
    Q_UNUSED(server);
    Q_UNUSED(port);
    Q_UNUSED(mount);
    Q_UNUSED(password);
    emit errorOccurred(tr("Live broadcasting is not supported yet."));
    return false;
}

void MixxxIntegration::stopBroadcast()
{
    // There is no active broadcast backend to stop.
}

bool MixxxIntegration::isBroadcasting() const
{
    return false;
}

bool MixxxIntegration::loadControllerMapping(const QString& mappingName)
{
    Q_UNUSED(mappingName);
    emit errorOccurred(tr("DJ controller mappings are not supported yet."));
    return false;
}

QStringList MixxxIntegration::availableMappings() const
{
    return {};
}

void MixxxIntegration::renderFrames(float* output, int frames, int outChannels, double sampleRate)
{
    if (!output || frames <= 0 || outChannels <= 0)
        return;

    std::vector<float> mixBuf(static_cast<size_t>(frames) * 2, 0.0f);
    std::array<quint64, 4> endedVersions{};
    const bool validSampleRate = std::isfinite(sampleRate) && sampleRate >= 1000.0 && sampleRate <= 768000.0;

    if (validSampleRate) {
        QMutexLocker locker(&pimpl->mutex);

        // Equal-power crossfader gains: Decks 1 & 3 = A (left), Decks 2 & 4 = B (right)
        double cfNorm = (static_cast<double>(pimpl->crossfaderValue) + 1.0) * 0.5; // 0..1
        float gainA = static_cast<float>(std::cos(cfNorm * M_PI * 0.5));
        float gainB = static_cast<float>(std::sin(cfNorm * M_PI * 0.5));

        for (int deckIdx = 0; deckIdx < 4; ++deckIdx) {
            auto& d = pimpl->decks[deckIdx];
            if (!d.playing || d.samples.empty())
                continue;

            const size_t totalFrames = d.samples.size() / d.channels;
            if (std::abs(d.processingRate - sampleRate) > 0.5) {
                d.processingRate = sampleRate;
                d.updateEqFilters(sampleRate);
                d.updateFilter(sampleRate);
                d.bqLow.reset(); d.bqMid.reset(); d.bqHigh.reset(); d.bqFilter.reset();
                for (auto& fx : d.effects) fx.resetHistory();
            }

            float cfGain = (deckIdx % 2 == 0) ? gainA : gainB;
            float deckGain = d.volume * cfGain;
            double srRatio = (d.sampleRate > 0 && sampleRate > 0.0) ? (d.sampleRate / sampleRate) : 1.0;
            double step = d.rate * srRatio;

            const double loopStartFrame = d.loopStart * static_cast<double>(totalFrames);
            const double loopEndFrame = d.loopEnd * static_cast<double>(totalFrames);
            const double loopLength = loopEndFrame - loopStartFrame;
            for (auto& fx : d.effects) {
                if (!fx.enabled) continue;
                if (fx.name == "Compressor") {
                    fx.compressorAttack = static_cast<float>(std::exp(-1.0 / (sampleRate * 0.003)));
                    fx.compressorRelease = static_cast<float>(std::exp(-1.0 / (sampleRate * (0.05 + fx.rate * 0.45))));
                } else if (fx.name == "Filter") {
                    fx.filter.setLowPass(sampleRate, 150.0 + fx.rate * 15000.0, 0.8 + fx.depth * 5.0);
                } else if (fx.name == "Delay" || fx.name == "Reverb") {
                    fx.delaySamples = std::max<size_t>(1, static_cast<size_t>((0.05 + fx.rate * 0.45) * sampleRate));
                }
            }

            for (int f = 0; f < frames; ++f) {
                if (d.loopEnabled && d.framePos >= loopEndFrame)
                    d.framePos = loopStartFrame + std::fmod(d.framePos - loopStartFrame, loopLength);
                if (d.framePos >= static_cast<double>(totalFrames)) break;

                const size_t idx0 = static_cast<size_t>(d.framePos);
                const size_t idx1 = std::min(idx0 + 1, totalFrames - 1);
                const float frac = static_cast<float>(d.framePos - idx0);

                float sL = d.samples[static_cast<size_t>(idx0) * 2] * (1.0f - frac)
                         + d.samples[static_cast<size_t>(idx1) * 2] * frac;
                float sR = d.samples[static_cast<size_t>(idx0) * 2 + 1] * (1.0f - frac)
                         + d.samples[static_cast<size_t>(idx1) * 2 + 1] * frac;

                // 3-band EQ
                sL = d.bqLow.process(sL, 0);
                sR = d.bqLow.process(sR, 1);
                sL = d.bqMid.process(sL, 0);
                sR = d.bqMid.process(sR, 1);
                sL = d.bqHigh.process(sL, 0);
                sR = d.bqHigh.process(sR, 1);

                // Filter
                if (d.filterActive) {
                    sL = d.bqFilter.process(sL, 0);
                    sR = d.bqFilter.process(sR, 1);
                }

                // Effects chain
                for (auto& fx : d.effects) {
                    if (!fx.enabled) continue;
                    if (fx.name == "Delay" || fx.name == "Reverb") {
                        size_t bufFrames = fx.delayBuf.size() / 2;
                        size_t delaySamples = std::min(fx.delaySamples, bufFrames - 1);
                        size_t readPos = (fx.delayWritePos + bufFrames - delaySamples) % bufFrames;
                        float dL = fx.historyFrames >= delaySamples ? fx.delayBuf[readPos * 2] : 0.0f;
                        float dR = fx.historyFrames >= delaySamples ? fx.delayBuf[readPos * 2 + 1] : 0.0f;
                        float fb = std::min(0.85f, fx.feedback);
                        fx.delayBuf[fx.delayWritePos * 2] = sL + dL * fb;
                        fx.delayBuf[fx.delayWritePos * 2 + 1] = sR + dR * fb;
                        fx.delayWritePos = (fx.delayWritePos + 1) % bufFrames;
                        fx.historyFrames = std::min(fx.historyFrames + 1, bufFrames - 1);
                        sL = sL * (1.0f - fx.mix) + dL * fx.mix;
                        sR = sR * (1.0f - fx.mix) + dR * fx.mix;
                    } else if (fx.name == "Bitcrusher") {
                        float levels = std::pow(2.0f, 2.0f + (1.0f - fx.depth) * 10.0f);
                        float cL = std::round(sL * levels) / levels;
                        float cR = std::round(sR * levels) / levels;
                        sL = sL * (1.0f - fx.mix) + cL * fx.mix;
                        sR = sR * (1.0f - fx.mix) + cR * fx.mix;
                    } else if (fx.name == "Distortion") {
                        float drive = 1.0f + fx.depth * 10.0f;
                        float dL = std::tanh(sL * drive);
                        float dR = std::tanh(sR * drive);
                        sL = sL * (1.0f - fx.mix) + dL * fx.mix;
                        sR = sR * (1.0f - fx.mix) + dR * fx.mix;
                    } else if (fx.name == "Flanger" || fx.name == "Phaser") {
                        size_t bufFrames = fx.delayBuf.size() / 2;
                        fx.lfoPhase += (0.2 + fx.rate * 4.0) / sampleRate;
                        if (fx.lfoPhase >= 1.0) fx.lfoPhase -= 1.0;
                        double lfo = 0.5 * (1.0 + std::sin(2.0 * M_PI * fx.lfoPhase));
                        size_t delaySamples = static_cast<size_t>((0.001 + lfo * 0.008 * fx.depth) * sampleRate);
                        delaySamples = std::clamp<size_t>(delaySamples, 1, bufFrames - 1);
                        size_t readPos = (fx.delayWritePos + bufFrames - delaySamples) % bufFrames;
                        float dL = fx.historyFrames >= delaySamples ? fx.delayBuf[readPos * 2] : 0.0f;
                        float dR = fx.historyFrames >= delaySamples ? fx.delayBuf[readPos * 2 + 1] : 0.0f;
                        fx.delayBuf[fx.delayWritePos * 2] = sL + dL * fx.feedback * 0.5f;
                        fx.delayBuf[fx.delayWritePos * 2 + 1] = sR + dR * fx.feedback * 0.5f;
                        fx.delayWritePos = (fx.delayWritePos + 1) % bufFrames;
                        fx.historyFrames = std::min(fx.historyFrames + 1, bufFrames - 1);
                        sL = sL * (1.0f - fx.mix * 0.5f) + dL * (fx.mix * 0.5f);
                        sR = sR * (1.0f - fx.mix * 0.5f) + dR * (fx.mix * 0.5f);
                    } else if (fx.name == "Compressor") {
                        // Stereo-linked peak detector avoids shifting the image.
                        const float level = std::max(std::abs(sL), std::abs(sR));
                        const float coeff = level > fx.compressorEnvelope ? fx.compressorAttack : fx.compressorRelease;
                        fx.compressorEnvelope = coeff * fx.compressorEnvelope + (1.0f - coeff) * level;
                        const float threshold = 0.9f - 0.65f * fx.depth;
                        const float ratio = 2.0f + 6.0f * fx.depth;
                        const float gain = fx.compressorEnvelope > threshold
                            ? std::pow(fx.compressorEnvelope / threshold, 1.0f / ratio - 1.0f) : 1.0f;
                        const float wetGain = 1.0f - fx.mix + fx.mix * gain;
                        sL *= wetGain;
                        sR *= wetGain;
                    } else if (fx.name == "Filter") {
                        float fL = fx.filter.process(sL, 0);
                        float fR = fx.filter.process(sR, 1);
                        sL = sL * (1.0f - fx.mix) + fL * fx.mix;
                        sR = sR * (1.0f - fx.mix) + fR * fx.mix;
                    }
                    if (!std::isfinite(sL) || !std::isfinite(sR)) {
                        // Discard poisoned delay/filter/compressor history so
                        // subsequent samples can recover without reloading.
                        fx.resetHistory();
                        sL = sR = 0.0f;
                    }
                }

                mixBuf[static_cast<size_t>(f) * 2] += sL * deckGain;
                mixBuf[static_cast<size_t>(f) * 2 + 1] += sR * deckGain;

                d.framePos += step;
                if (d.loopEnabled && d.framePos >= loopEndFrame)
                    d.framePos = loopStartFrame + std::fmod(d.framePos - loopStartFrame, loopLength);
            }
            if (!d.loopEnabled && d.framePos >= static_cast<double>(totalFrames)) {
                d.framePos = static_cast<double>(totalFrames);
                d.playing = false;
                endedVersions[deckIdx] = ++d.transportVersion;
            }
        }

        // Apply master volume and compute RMS
        double sumL = 0.0;
        double sumR = 0.0;
        float mv = pimpl->masterVolume;
        for (int f = 0; f < frames; ++f) {
            const float mixedL = mixBuf[static_cast<size_t>(f) * 2];
            const float mixedR = mixBuf[static_cast<size_t>(f) * 2 + 1];
            // The recording taps this mix before the device-output guard.
            const float l = std::isfinite(mixedL) ? std::tanh(mixedL * mv) : 0.0f;
            const float r = std::isfinite(mixedR) ? std::tanh(mixedR * mv) : 0.0f;
            mixBuf[static_cast<size_t>(f) * 2] = l;
            mixBuf[static_cast<size_t>(f) * 2 + 1] = r;
            sumL += static_cast<double>(l) * l;
            sumR += static_cast<double>(r) * r;

            if (outChannels == 1) {
                // Preserve both sides at unity gain for identical L/R signals.
                // The recording buffer and DJ meters remain stereo.
                output[f] += 0.5f * (l + r);
            } else {
                output[f * outChannels] += l;
                output[f * outChannels + 1] += r;
            }
        }
        pimpl->levelL.store(static_cast<float>(std::sqrt(sumL / frames)), std::memory_order_relaxed);
        pimpl->levelR.store(static_cast<float>(std::sqrt(sumR / frames)), std::memory_order_relaxed);
    }

    for (int deckIdx = 0; deckIdx < 4; ++deckIdx) {
        const quint64 version = endedVersions[deckIdx];
        if (!version) continue;
        QMetaObject::invokeMethod(this, [this, deckIdx, version]() {
            double pos;
            {
                QMutexLocker locker(&pimpl->mutex);
                const auto& d = pimpl->decks[deckIdx];
                if (d.transportVersion != version || d.playing) return;
                const double total = static_cast<double>(d.samples.size() / d.channels);
                pos = total > 0 ? std::clamp(d.framePos / total, 0.0, 1.0) : 0.0;
                pimpl->lastPosEmit[deckIdx] = pos;
            }
            emit deckPositionChanged(deckIdx + 1, pos);
            emit deckPlayingChanged(deckIdx + 1, false);
        }, Qt::QueuedConnection);
    }

    // Write master recording if active. Notify on the owning thread, never
    // invoke UI slots from the PortAudio callback or while holding the mutex.
    QString recordError;
    quint64 failureGeneration = 0;
    {
        QMutexLocker recLock(&pimpl->recordMutex);
        if (pimpl->recording && pimpl->encoder.isOpen()) {
            if (!validSampleRate || std::abs(sampleRate - pimpl->recordingSampleRate) > 0.5)
                recordError = tr("Audio device sample rate changed during recording.");
            else if (!pimpl->encoder.writeFrames(mixBuf.data(), frames))
                recordError = pimpl->encoder.lastError();
            if (!recordError.isEmpty()) {
                pimpl->encoder.close();
                pimpl->recording = false;
                pimpl->recordingPath.clear();
                pimpl->pendingRecordingError = recordError;
                failureGeneration = ++pimpl->recordingGeneration;
            }
        }
    }
    if (!recordError.isEmpty()) {
        QMetaObject::invokeMethod(this, [this, recordError, failureGeneration]() {
            bool current = false;
            {
                QMutexLocker recLock(&pimpl->recordMutex);
                current = pimpl->recordingGeneration == failureGeneration;
            }
            if (current) emit recordingStopped();
            emit errorOccurred(tr("DJ mix recording failed: %1").arg(recordError));
        }, Qt::QueuedConnection);
    }
}
