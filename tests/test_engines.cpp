#include <QtTest/QtTest>
#include <QTemporaryDir>
#include <QTcpServer>
#include <QTcpSocket>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>
#include <QTableView>
#include <QMessageBox>
#include <QFileDialog>
#include <QProcess>
#include <QProcessEnvironment>
#include <QAbstractButton>
#include <QMouseEvent>
#include <QPixmap>
#include <cmath>
#include <bit>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <limits>
#include <vector>
#include <deque>
#include <array>
#include <random>
#include <thread>
#include <atomic>
#include <stdexcept>
#ifdef Q_OS_UNIX
#include <sys/resource.h>
#include <csignal>
#endif
#include <QElapsedTimer>

#include "core/audio/AudioEngine.h"
#include "core/audio/AudioDecoder.h"
#include "core/audio/AudioEncoder.h"
#include "core/audio/RingBuffer.h"
#include "core/audio/SampleRateConverter.h"
#include "core/settings/SettingsManager.h"
#include "dj/MixxxIntegration.h"
#include "hardware/mixcast4/Mixcast4Manager.h"
#include "hardware/mixcast4/Mixcast4Protocol.h"
#include "recording/AudacityIntegration.h"
#include "streaming/OAuthCallbackServer.h"
#include "streaming/spotify/SpotifyManager.h"
#include "streaming/tidal/TidalManager.h"
#include "ui/StreamingBrowser.h"
#include "ui/SettingsDialog.h"
#include "ui/DjModeWidget.h"
#include "ui/DeckWidget.h"
#include "ui/EffectsPanel.h"
#include "ui/MainWindow.h"
#include "ui/RecordModeWidget.h"
#include "ui/TrackHeaderWidget.h"
#include "ui/WaveformWidget.h"

class DelayedTokenReply : public QNetworkReply
{
public:
    DelayedTokenReply(const QNetworkRequest& request, QObject* parent) : QNetworkReply(parent)
    {
        setRequest(request);
        setUrl(request.url());
        open(QIODevice::ReadOnly | QIODevice::Unbuffered);
    }
    void abort() override {}
    void complete(const QByteArray& data)
    {
        m_data = data;
        setFinished(true);
        emit readyRead();
        emit finished();
    }
    qint64 bytesAvailable() const override { return m_data.size() + QNetworkReply::bytesAvailable(); }
protected:
    qint64 readData(char* data, qint64 maxSize) override
    {
        const qint64 count = std::min(maxSize, static_cast<qint64>(m_data.size()));
        if (count == 0) return -1;
        std::memcpy(data, m_data.constData(), static_cast<size_t>(count));
        m_data.remove(0, count);
        return count;
    }
private:
    QByteArray m_data;
};

class DelayedTokenNetwork : public QNetworkAccessManager
{
public:
    DelayedTokenReply* lastReply = nullptr;
protected:
    QNetworkReply* createRequest(Operation, const QNetworkRequest& request, QIODevice*) override
    {
        lastReply = new DelayedTokenReply(request, this);
        return lastReply;
    }
};

class SoundcoreTests : public QObject
{
    Q_OBJECT

private slots:
    void testSettingsSignalsReentrant();
    void testAudioSettingsPreferences();
    void testAudioModeTransitions();
    void testAudioClientRouting();
    void testNonFiniteOutputSafety();
    void testCoalescedAudioXruns();
    void testAudioStreamFallbackAndRestart();
    void testUnexpectedAudioStreamStop();
    void testAudioTestToneSafety();
    void testAudioMetersAfterStreamTransitions();
    void testTransportWhenAudioStreamStops();
    void testAudioEncodeDecodeRoundTrip();
    void testWaveformPeakSafety();
    void testDecoderErrorsAndResampling();
    void testAudioEncoderFinalization();
    void testAtomicExportFailure();
    void testMixxxDjEngine();
    void testDjSampleRangeSafety();
    void testDjTransportAndUi();
    void testDjActiveDeckOverview();
    void testMonoAudioOutput();
    void testDjEffectsRatesAndUi();
    void testUnsupportedOperationsAndCompressor();
    void testAudacityRecordingAndSqliteRoundTrip();
    void testProjectSafety();
    void testMalformedProjectAndImportSafety();
    void testUnsavedProjectProtection();
    void testRecordingExportSampleRate();
    void testEmptyRecordingProjectSafety();
    void testExportProtectsProjectFile();
    void testRecordingInputSafety();
    void testExtremeRecordingLevels();
    void testLiveInputMonitoring();
    void testRecordingTransportTransitions();
    void testRecordingEditingAndHistory();
    void testRecordingEffectValidation();
    void testRecordingModeAndProjectUi();
    void testDjRecordingCloseGuard();
    void testDjMixOutputProtection();
    void testRecordingCloseCancellation();
    void testStreamingPkceAndParsing();
    void testOAuthCallbackValidation();
    void testLogoutIgnoresLateTokenRefresh();
    void testStreamingDeckRequestCorrelation();
    void testRingBufferLockFree();
    void testRingBufferCapacityAndConversion();
    void testRingBufferConcurrentTransfer();
    void testSampleRateConverterBackpressure();
    void testMixcastProtocolAndSettings();
};

static std::vector<float> makeSineStereo(int sampleRate, double seconds, double freqHz, float amp = 0.5f)
{
    int frames = static_cast<int>(sampleRate * seconds);
    std::vector<float> buf(static_cast<size_t>(frames) * 2, 0.0f);
    for (int f = 0; f < frames; ++f) {
        float s = amp * static_cast<float>(std::sin(2.0 * M_PI * freqHz * f / sampleRate));
        buf[static_cast<size_t>(f) * 2] = s;
        buf[static_cast<size_t>(f) * 2 + 1] = s;
    }
    return buf;
}

void SoundcoreTests::testSettingsSignalsReentrant()
{
    auto& sm = SettingsManager::instance();
    QObject context;
    int general = 0, audio = 0, midi = 0, mixcast = 0, streaming = 0;
    bool valuesVisible = true, nested = false;
    connect(&sm, &SettingsManager::settingsChanged, &context, [&](const QString& key, const QVariant& value) {
        ++general;
        valuesVisible &= sm.value(key) == value;
        if (key == "audio/sampleRate" && !nested) {
            nested = true;
            sm.setTheme(sm.theme()); // A direct listener may also write a setting.
        }
    });
    connect(&sm, &SettingsManager::audioSettingsChanged, &context, [&]() {
        ++audio;
        (void)sm.audioBackend(); (void)sm.inputDeviceId(); (void)sm.outputDeviceId();
        (void)sm.sampleRate(); (void)sm.bufferSize();
    });
    connect(&sm, &SettingsManager::midiSettingsChanged, &context, [&]() {
        ++midi; (void)sm.midiInputDevice(); (void)sm.midiOutputDevice();
    });
    connect(&sm, &SettingsManager::mixcastSettingsChanged, &context, [&]() {
        ++mixcast; (void)sm.mixcastAutoConnect(); (void)sm.mixcastRouting();
    });
    connect(&sm, &SettingsManager::streamingSettingsChanged, &context, [&]() {
        ++streaming; (void)sm.spotifyClientId(); (void)sm.spotifyClientSecret();
        (void)sm.tidalClientId(); (void)sm.tidalClientSecret();
    });
    // Exercise each setter using its current effective value.
    sm.setAudioBackend(sm.audioBackend());
    sm.setInputDeviceId(sm.inputDeviceId());
    sm.setOutputDeviceId(sm.outputDeviceId());
    sm.setSampleRate(sm.sampleRate());
    sm.setBufferSize(sm.bufferSize());
    sm.setMidiInputDevice(sm.midiInputDevice());
    sm.setMidiOutputDevice(sm.midiOutputDevice());
    sm.setMixcastAutoConnect(sm.mixcastAutoConnect());
    sm.setMixcastRouting(sm.mixcastRouting());
    sm.setSpotifyClientId(sm.spotifyClientId());
    sm.setSpotifyClientSecret(sm.spotifyClientSecret());
    sm.setTidalClientId(sm.tidalClientId());
    sm.setTidalClientSecret(sm.tidalClientSecret());
    sm.setMusicLibraryPaths(sm.musicLibraryPaths());
    sm.setStartInDjMode(sm.startInDjMode());
    sm.setTheme(sm.theme());
    sm.setValue("ui/theme", sm.theme());
    QVERIFY(valuesVisible);
    QVERIFY(nested);
    QCOMPARE(general, 18);
    QCOMPARE(audio, 5);
    QCOMPARE(midi, 2);
    QCOMPARE(mixcast, 2);
    QCOMPARE(streaming, 4);
}

void SoundcoreTests::testAudioSettingsPreferences()
{
    auto& sm = SettingsManager::instance();
    auto& engine = AudioEngine::instance();
    const QString oldInput = sm.inputDeviceId(), oldOutput = sm.outputDeviceId();
    const double oldRate = sm.sampleRate();
    const int oldBuffer = sm.bufferSize();
    const QString oldTheme = sm.theme();
    // Saved preferences from an unavailable device and an unsupported rate are
    // intentionally different from the configured engine state.
    sm.setInputDeviceId("missing-input-id");
    sm.setOutputDeviceId("missing-output-id");
    sm.setSampleRate(999.0);
    sm.setBufferSize(333);
    {
        MainWindow window;
        auto* status = window.findChild<QLabel*>("applicationStatus");
        QVERIFY(status);
        QVERIFY(status->text().contains("could not be applied"));
        QCOMPARE(sm.inputDeviceId(), QString("missing-input-id"));
        QCOMPARE(sm.outputDeviceId(), QString("missing-output-id"));
        QCOMPARE(sm.sampleRate(), 999.0);
        QVERIFY(engine.sampleRate() != 999.0);

        SettingsDialog dialog(nullptr, &window);
        auto* input = dialog.findChild<QComboBox*>("audioInputDevice");
        auto* output = dialog.findChild<QComboBox*>("audioOutputDevice");
        auto* rate = dialog.findChild<QComboBox*>("audioSampleRate");
        auto* size = dialog.findChild<QComboBox*>("audioBufferSize");
        auto* info = dialog.findChild<QLabel*>("audioConfigurationStatus");
        auto* retry = dialog.findChild<QPushButton*>("retryAudioSettings");
        QVERIFY(input && output && rate && size && info && retry);
        QCOMPARE(input->currentData().toString(), sm.inputDeviceId());
        QCOMPARE(output->currentData().toString(), sm.outputDeviceId());
        QVERIFY(input->currentText().contains("Unavailable"));
        QCOMPARE(rate->currentText(), QString("999"));
        QCOMPARE(size->currentText(), QString("333"));
        QVERIFY(info->text().contains("differs"));
        QSignalSpy rates(&engine, &AudioEngine::sampleRateChanged);
        QSignalSpy audioChanges(&sm, &SettingsManager::audioSettingsChanged);
        QVERIFY(QMetaObject::invokeMethod(&dialog, "onApply"));
        QCOMPARE(audioChanges.size(), 0); // Unrelated Apply never retries audio.
        QCOMPARE(sm.inputDeviceId(), QString("missing-input-id"));
        QCOMPARE(sm.outputDeviceId(), QString("missing-output-id"));
        QCOMPARE(sm.sampleRate(), 999.0);
        QCOMPARE(sm.bufferSize(), 333);
        retry->click();
        QCOMPARE(audioChanges.size(), 4);
        QCOMPARE(rates.size(), 0);
        QVERIFY(info->text().contains("differs"));

        // An accepted new rate is reflected by the engine and in the dialog.
        rate->setCurrentText("48000");
        QVERIFY(QMetaObject::invokeMethod(&dialog, "onApply"));
        QCOMPARE(sm.sampleRate(), 48000.0);
        QCOMPARE(engine.sampleRate(), 48000.0);
        QVERIFY(!info->text().contains("Saved sample rate or buffer size differs"));
    }
    sm.setInputDeviceId(oldInput);
    sm.setOutputDeviceId(oldOutput);
    sm.setSampleRate(oldRate);
    sm.setBufferSize(oldBuffer);
    sm.setTheme(oldTheme);
}

namespace {
struct FakeAudioStream {
    struct Attempt { bool input; bool output; double rate; unsigned long frames; };
    std::vector<Attempt> attempts;
    std::deque<bool> failOpen;
    std::vector<QString> events;
    PaStreamCallback* callback = nullptr;
    void* callbackData = nullptr;
    bool failStart = false;
    PaError activeResult = 1;
};
FakeAudioStream* fakeStream = nullptr;
PaError fakeOpen(PaStream** stream, const PaStreamParameters* input, const PaStreamParameters* output,
                 double rate, unsigned long frames, PaStreamFlags, PaStreamCallback* callback, void* data)
{
    fakeStream->events.push_back("open");
    fakeStream->attempts.push_back({input != nullptr, output != nullptr, rate, frames});
    const bool fail = !fakeStream->failOpen.empty() && fakeStream->failOpen.front();
    if (!fakeStream->failOpen.empty()) fakeStream->failOpen.pop_front();
    if (fail) { *stream = nullptr; return paInvalidDevice; }
    fakeStream->callback = callback;
    fakeStream->callbackData = data;
    *stream = reinterpret_cast<PaStream*>(fakeStream);
    return paNoError;
}
PaError fakeStart(PaStream*)
{
    fakeStream->events.push_back("start");
    if (fakeStream->failStart) return paInvalidDevice;
    // Real PortAudio can call back before Pa_StartStream returns.
    fakeStream->callback(nullptr, nullptr, 1, nullptr, 0, fakeStream->callbackData);
    return paNoError;
}
PaError fakeIsActive(PaStream*) { return fakeStream->activeResult; }
PaError fakeStop(PaStream*) { fakeStream->events.push_back("stop"); return paNoError; }
PaError fakeClose(PaStream*) { fakeStream->events.push_back("close"); return paNoError; }
PaError fakeTerminate() { return paNoError; }
}

void SoundcoreTests::testAudioStreamFallbackAndRestart()
{
    FakeAudioStream backend;
    fakeStream = &backend;
    AudioEngine engine;
    engine.m_streamApi.open = &fakeOpen;
    engine.m_streamApi.start = &fakeStart;
    engine.m_streamApi.stop = &fakeStop;
    engine.m_streamApi.isActive = &fakeIsActive;
    engine.m_streamApi.close = &fakeClose;
    engine.m_streamApi.terminate = &fakeTerminate;
    engine.m_initialized = true;
    PaStreamParameters input{};
    input.device = 2;
    input.channelCount = 4;
    input.sampleFormat = paFloat32;
    PaStreamParameters output{};
    output.device = 3;
    output.channelCount = 2;
    output.sampleFormat = paFloat32;
    QVERIFY(engine.applyInputDevice(input, "fake-in"));
    QVERIFY(engine.applyOutputDevice(output, "fake-out"));
    int callbackIn = -1, callbackOut = -1;
    double callbackRate = 0;
    engine.registerAudioCallback([&](const float*, int in, float*, int out, int, double rate) {
        callbackIn = in; callbackOut = out; callbackRate = rate;
    });
    QSignalSpy errors(&engine, &AudioEngine::errorOccurred);
    QSignalSpy rates(&engine, &AudioEngine::sampleRateChanged);
    backend.failOpen = {true, false};
    QVERIFY(engine.startProcessing());
    QCOMPARE(backend.attempts.size(), size_t(2));
    QVERIFY(backend.attempts[0].input && backend.attempts[0].output);
    QVERIFY(!backend.attempts[1].input && backend.attempts[1].output);
    QCOMPARE(engine.currentInputDeviceId(), QString("fake-in"));
    QCOMPARE(engine.activeInputChannels(), 0);
    QCOMPARE(engine.activeOutputChannels(), 2);
    QCOMPARE(callbackIn, 0);
    QCOMPARE(callbackOut, 2);
    QCOMPARE(errors.size(), 1);
    QVERIFY(errors[0][0].toString().contains("output-only"));

    // Reselecting the configured input must retry duplex, not silently no-op.
    const size_t oldEvents = backend.events.size();
    QVERIFY(engine.applyInputDevice(input, "fake-in"));
    QCOMPARE(backend.events[oldEvents], QString("stop"));
    QCOMPARE(backend.events[oldEvents + 1], QString("close"));
    QCOMPARE(backend.events[oldEvents + 2], QString("open"));
    QCOMPARE(engine.activeInputChannels(), 4);
    QCOMPARE(callbackIn, 4);
    QCOMPARE(callbackOut, 2);

    QVERIFY(!engine.setSampleRate(std::numeric_limits<double>::quiet_NaN()));
    QVERIFY(!engine.setSampleRate(std::numeric_limits<double>::infinity()));
    QVERIFY(!engine.setSampleRate(999));
    QVERIFY(!engine.setBufferSize(65537));
    QCOMPARE(engine.sampleRate(), 48000.0);
    QCOMPARE(rates.size(), 0);
    QVERIFY(engine.setSampleRate(44100));
    QCOMPARE(engine.sampleRate(), 44100.0);
    QCOMPARE(callbackRate, 44100.0);
    QCOMPARE(rates.size(), 1);

    // Both attempts fail; restore the previous settings and stream.
    backend.failOpen = {true, true, false};
    QVERIFY(!engine.setSampleRate(96000));
    QCOMPARE(engine.sampleRate(), 44100.0);
    QCOMPARE(callbackRate, 44100.0);
    QCOMPARE(rates.size(), 1);
    QVERIFY(engine.isProcessing());
    QCOMPARE(engine.activeInputChannels(), 4);
    QCOMPARE(engine.currentInputDeviceId(), QString("fake-in"));

    QVERIFY(engine.setBufferSize(512));
    QCOMPARE(engine.bufferSize(), 512);
    QCOMPARE(backend.attempts.back().frames, 512UL);
    engine.stopProcessing();
    QCOMPARE(engine.activeInputChannels(), 0);
    QCOMPARE(engine.activeOutputChannels(), 0);
    QVERIFY(engine.startProcessing());
    QCOMPARE(engine.activeInputChannels(), 4);
    engine.shutdown();
    QVERIFY(engine.currentInputDeviceId().isEmpty());
    QVERIFY(engine.currentOutputDeviceId().isEmpty());
    fakeStream = nullptr;
}

void SoundcoreTests::testUnexpectedAudioStreamStop()
{
    FakeAudioStream backend;
    fakeStream = &backend;
    AudioEngine engine;
    engine.m_streamApi.open = &fakeOpen;
    engine.m_streamApi.start = &fakeStart;
    engine.m_streamApi.stop = &fakeStop;
    engine.m_streamApi.isActive = &fakeIsActive;
    engine.m_streamApi.close = &fakeClose;
    engine.m_streamApi.terminate = &fakeTerminate;
    engine.m_initialized = true;
    PaStreamParameters input{};
    input.device = 2; input.channelCount = 2; input.sampleFormat = paFloat32;
    PaStreamParameters output{};
    output.device = 3; output.channelCount = 2; output.sampleFormat = paFloat32;
    QVERIFY(engine.applyInputDevice(input, "fake-in"));
    QVERIFY(engine.applyOutputDevice(output, "fake-out"));
    QSignalSpy stopped(&engine, &AudioEngine::processingStopped);
    QSignalSpy errors(&engine, &AudioEngine::errorOccurred);
    bool errorSawStoppedStream = false;
    connect(&engine, &AudioEngine::errorOccurred, &engine, [&](const QString&) {
        errorSawStoppedStream = !engine.isProcessing() && engine.activeOutputChannels() == 0;
    });
    QVERIFY(engine.startProcessing());
    engine.checkStreamHealth();
    QVERIFY(engine.isProcessing());
    QCOMPARE(stopped.size(), 0);
    QCOMPARE(errors.size(), 0);

    // Timer polls an inactive backend even though no callback arrives.
    backend.activeResult = 0;
    QTRY_VERIFY_WITH_TIMEOUT(!engine.isProcessing(), 3000);
    QCOMPARE(stopped.size(), 1);
    QCOMPARE(errors.size(), 1);
    QVERIFY(errorSawStoppedStream);
    QVERIFY(errors.last()[0].toString().contains("stopped unexpectedly"));
    QCOMPARE(engine.activeInputChannels(), 0);
    QCOMPARE(engine.activeOutputChannels(), 0);
    QCOMPARE(engine.currentInputDeviceId(), QString("fake-in"));
    QCOMPARE(engine.currentOutputDeviceId(), QString("fake-out"));
    QCOMPARE(backend.events[backend.events.size() - 2], QString("stop"));
    QCOMPARE(backend.events.back(), QString("close"));
    engine.checkStreamHealth();
    QCOMPARE(stopped.size(), 1);
    QCOMPARE(errors.size(), 1);

    // Restart is explicit; errors while querying stream state are also fatal.
    backend.activeResult = 1;
    QVERIFY(engine.startProcessing());
    backend.activeResult = paInvalidDevice;
    engine.checkStreamHealth();
    QVERIFY(!engine.isProcessing());
    QCOMPARE(stopped.size(), 2);
    QCOMPARE(errors.size(), 2);
    QVERIFY(errors.last()[0].toString().contains("status failed"));
    backend.activeResult = 1;
    QVERIFY(engine.startProcessing());
    engine.stopProcessing();
    QCOMPARE(stopped.size(), 3);
    QCOMPARE(errors.size(), 2); // Intentional stops are not reported as failures.

    // A direct error listener may restart audio. It must not be closed by the
    // cleanup for the failed stream, although the interruption is still signaled.
    QVERIFY(engine.startProcessing());
    bool restarted = false;
    const auto restartOnError = connect(&engine, &AudioEngine::errorOccurred, &engine, [&](const QString&) {
        backend.activeResult = 1;
        restarted = engine.startProcessing();
    });
    backend.activeResult = 0;
    engine.checkStreamHealth();
    QVERIFY(restarted);
    QVERIFY(engine.isProcessing());
    QCOMPARE(stopped.size(), 4);
    QCOMPARE(errors.size(), 3);
    QObject::disconnect(restartOnError);
    engine.stopProcessing();
    QCOMPARE(stopped.size(), 5);
    engine.shutdown();
    fakeStream = nullptr;
}

void SoundcoreTests::testAudioTestToneSafety()
{
    FakeAudioStream backend;
    fakeStream = &backend;
    AudioEngine engine;
    engine.m_streamApi.open = &fakeOpen;
    engine.m_streamApi.start = &fakeStart;
    engine.m_streamApi.stop = &fakeStop;
    engine.m_streamApi.isActive = &fakeIsActive;
    engine.m_streamApi.close = &fakeClose;
    engine.m_streamApi.terminate = &fakeTerminate;
    engine.m_initialized = true;
    PaStreamParameters output{};
    output.device = 3; output.channelCount = 2; output.sampleFormat = paFloat32;
    QVERIFY(engine.applyOutputDevice(output, "fake-out"));
    QSignalSpy errors(&engine, &AudioEngine::errorOccurred);
    QVERIFY(!engine.playTestTone());
    QVERIFY(errors.last()[0].toString().contains("no active audio output"));
    QVERIFY(engine.startProcessing());

    // Invalid requests must not poison audio or replace a valid pending tone.
    QVERIFY(engine.playTestTone(1, 1000.0)); // 48 frames at 48 kHz
    const std::vector<std::pair<int, double>> invalid = {
        {0, 440.0}, {-1, 440.0}, {60001, 440.0}, {std::numeric_limits<int>::max(), 440.0},
        {1, 0.0}, {1, -1.0}, {1, 24001.0},
        {1, std::numeric_limits<double>::quiet_NaN()}, {1, std::numeric_limits<double>::infinity()}
    };
    for (const auto& [duration, frequency] : invalid)
        QVERIFY(!engine.playTestTone(duration, frequency));
    std::vector<float> samples(128 * 2, 123.0f);
    engine.processAudioBlock(nullptr, 0, samples.data(), 2, 128);
    QVERIFY(std::abs(samples[2]) > 0.001f);
    for (size_t f = 0; f < 128; ++f) {
        QVERIFY(std::isfinite(samples[f * 2]));
        QCOMPARE(samples[f * 2], samples[f * 2 + 1]);
        if (f >= 48) QCOMPARE(samples[f * 2], 0.0f);
    }

    // A newer request replaces both frequency and remaining duration.
    QVERIFY(engine.playTestTone(5, 500.0));
    engine.processAudioBlock(nullptr, 0, samples.data(), 2, 10);
    QVERIFY(engine.playTestTone(1, 2000.0));
    engine.processAudioBlock(nullptr, 0, samples.data(), 2, 64);
    QCOMPARE(samples[0], 0.0f); // New request starts at phase zero.
    QVERIFY(std::abs(samples[2] - 0.2f * std::sin(2.0 * M_PI * 2000.0 / 48000.0)) < 1e-6f);
    for (size_t f = 48; f < 64; ++f) QCOMPARE(samples[f * 2], 0.0f);

    // Neither a pending tone nor a partially played one survives a restart.
    QVERIFY(engine.playTestTone(600, 440.0));
    engine.stopProcessing();
    QVERIFY(engine.startProcessing());
    engine.processAudioBlock(nullptr, 0, samples.data(), 2, 64);
    QVERIFY(std::all_of(samples.begin(), samples.begin() + 128, [](float value) { return value == 0.0f; }));
    QVERIFY(engine.playTestTone(600, 440.0));
    engine.processAudioBlock(nullptr, 0, samples.data(), 2, 64);
    engine.stopProcessing();
    QVERIFY(engine.startProcessing());
    engine.processAudioBlock(nullptr, 0, samples.data(), 2, 64);
    QVERIFY(std::all_of(samples.begin(), samples.begin() + 128, [](float value) { return value == 0.0f; }));
    engine.shutdown();

    AudioEngine inputOnly;
    inputOnly.m_streamApi.open = &fakeOpen;
    inputOnly.m_streamApi.start = &fakeStart;
    inputOnly.m_streamApi.stop = &fakeStop;
    inputOnly.m_streamApi.isActive = &fakeIsActive;
    inputOnly.m_streamApi.close = &fakeClose;
    inputOnly.m_streamApi.terminate = &fakeTerminate;
    inputOnly.m_initialized = true;
    PaStreamParameters input{};
    input.device = 2; input.channelCount = 2; input.sampleFormat = paFloat32;
    QVERIFY(inputOnly.applyInputDevice(input, "fake-in"));
    QVERIFY(inputOnly.startProcessing());
    QCOMPARE(inputOnly.activeOutputChannels(), 0);
    QVERIFY(!inputOnly.playTestTone());
    inputOnly.shutdown();
    fakeStream = nullptr;

    // The settings dialog must show the failure where the test button lives.
    AudioEngine::instance().stopProcessing();
    SettingsDialog dialog(nullptr);
    auto* status = dialog.findChild<QLabel*>("audioConfigurationStatus");
    QVERIFY(status);
    QVERIFY(QMetaObject::invokeMethod(&dialog, "onTestAudio"));
    QVERIFY(status->text().contains("no active audio output"));
}

void SoundcoreTests::testAudioMetersAfterStreamTransitions()
{
    FakeAudioStream backend;
    fakeStream = &backend;
    AudioEngine engine;
    engine.m_streamApi.open = &fakeOpen;
    engine.m_streamApi.start = &fakeStart;
    engine.m_streamApi.stop = &fakeStop;
    engine.m_streamApi.isActive = &fakeIsActive;
    engine.m_streamApi.close = &fakeClose;
    engine.m_streamApi.terminate = &fakeTerminate;
    engine.m_initialized = true;
    PaStreamParameters output{};
    output.device = 3; output.channelCount = 2; output.sampleFormat = paFloat32;
    QVERIFY(engine.applyOutputDevice(output, "fake-out"));
    QVERIFY(engine.startProcessing());
    const int callback = engine.registerAudioCallback([](const float*, int, float* out, int channels, int frames, double) {
        if (out) std::fill(out, out + channels * frames, 0.5f);
    });
    std::vector<float> out(512 * 2);
    engine.processAudioBlock(nullptr, 0, out.data(), 2, 512);
    QVERIFY(engine.outputRmsLeft() > 0.4f);
    QVERIFY(engine.outputRmsRight() > 0.4f);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString track = dir.filePath("track.wav");
    QVERIFY(AudioEncoder::encodeBuffer(track, "WAV", makeSineStereo(48000, 0.2, 440), 48000, 2, 16));
    MixxxIntegration dj;
    QVERIFY(dj.initialize());
    QVERIFY(dj.loadTrack(1, track));
    DjModeWidget widget(&dj);
    widget.setAudioEngine(&engine);
    auto* left = widget.findChild<QProgressBar*>("djMasterMeterLeft");
    auto* right = widget.findChild<QProgressBar*>("djMasterMeterRight");
    QVERIFY(left && right);
    dj.play(1);
    dj.renderFrames(out.data(), 512, 2, 48000);
    QVERIFY(dj.masterLevelLeft() > 0.01f);
    QTRY_VERIFY_WITH_TIMEOUT(left->value() > 0 && right->value() > 0, 2000);
    engine.setMode(AudioEngine::Mode::Recording);
    QCOMPARE(dj.masterLevelLeft(), 0.0f);
    QCOMPARE(dj.masterLevelRight(), 0.0f);
    QCOMPARE(left->value(), 0);
    QCOMPARE(right->value(), 0);
    // Even a delayed or in-flight meter update must not light the DJ meters
    // while recording mode owns the output.
    emit dj.masterLevelsChanged(0.7f, 0.7f);
    QCOMPARE(left->value(), 0);
    QCOMPARE(right->value(), 0);
    engine.setMode(AudioEngine::Mode::DJ);
    dj.renderFrames(out.data(), 512, 2, 48000);
    QTRY_VERIFY_WITH_TIMEOUT(left->value() > 0, 2000);
    engine.stopProcessing();
    QCOMPARE(engine.outputRmsLeft(), 0.0f);
    QCOMPARE(engine.outputRmsRight(), 0.0f);
    QCOMPARE(dj.masterLevelLeft(), 0.0f);
    QCOMPARE(dj.masterLevelRight(), 0.0f);
    QCOMPARE(left->value(), 0);
    QCOMPARE(right->value(), 0);
    QTest::qWait(100); // The DJ UI timer must not restore the old reading.
    QCOMPARE(left->value(), 0);
    QCOMPARE(right->value(), 0);
    engine.unregisterAudioCallback(callback);
    dj.shutdown();
    engine.shutdown();
    fakeStream = nullptr;

    // Input-only capture must not keep emitting a previous output reading.
    AudacityIntegration rec;
    QVERIFY(rec.initialize());
    QVERIFY(rec.createProject(48000, 2));
    QSignalSpy levels(&rec, &AudacityIntegration::masterLevelsChanged);
    std::vector<float> input(256 * 2, 0.5f), mix(256 * 2, 0.0f);
    QVERIFY(rec.startRecording());
    rec.processAudio(input.data(), 2, mix.data(), 2, 256, 48000);
    QTRY_VERIFY_WITH_TIMEOUT(!levels.isEmpty(), 2000);
    QVERIFY(levels.last()[0].toFloat() > 0.1f);
    rec.pause();
    QVERIFY(rec.startRecording());
    levels.clear();
    rec.processAudio(input.data(), 2, nullptr, 0, 256, 48000);
    QTRY_VERIFY_WITH_TIMEOUT(!levels.isEmpty(), 2000);
    QCOMPARE(levels.last()[0].toFloat(), 0.0f);
    QCOMPARE(levels.last()[1].toFloat(), 0.0f);
    rec.shutdown();
}

void SoundcoreTests::testTransportWhenAudioStreamStops()
{
    FakeAudioStream backend;
    fakeStream = &backend;
    AudioEngine engine;
    engine.m_streamApi.open = &fakeOpen;
    engine.m_streamApi.start = &fakeStart;
    engine.m_streamApi.stop = &fakeStop;
    engine.m_streamApi.isActive = &fakeIsActive;
    engine.m_streamApi.close = &fakeClose;
    engine.m_streamApi.terminate = &fakeTerminate;
    engine.m_initialized = true;
    PaStreamParameters input{};
    input.device = 2; input.channelCount = 2; input.sampleFormat = paFloat32;
    PaStreamParameters output{};
    output.device = 3; output.channelCount = 2; output.sampleFormat = paFloat32;
    QVERIFY(engine.applyInputDevice(input, "fake-in"));
    QVERIFY(engine.applyOutputDevice(output, "fake-out"));
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString track = dir.filePath("track.wav");
    const auto signal = makeSineStereo(48000, 0.1, 440, 0.4f);
    QVERIFY(AudioEncoder::encodeBuffer(track, "WAV", signal, 48000, 2, 16));
    AudacityIntegration rec;
    MixxxIntegration dj;
    QVERIFY(rec.initialize());
    QVERIFY(dj.initialize());
    QVERIFY(rec.importAudio(0, track));
    QVERIFY(dj.loadTrack(1, track));
    RecordModeWidget recUi(&rec);
    DjModeWidget djUi(&dj);
    recUi.setAudioEngine(&engine);
    djUi.setAudioEngine(&engine);
    QSignalSpy recStatus(&recUi, &RecordModeWidget::statusMessage);
    QSignalSpy djStatus(&djUi, &DjModeWidget::statusMessage);
    recUi.toggleRecord();
    QVERIFY(!rec.isRecording());
    QVERIFY(recStatus.last()[0].toString().contains("no active audio input"));
    recUi.togglePlay();
    QVERIFY(!rec.isPlaying());
    djUi.playOrPauseActive();
    QVERIFY(!dj.isPlaying(1));
    auto* deck = djUi.findChild<DeckWidget*>("deckWidget1");
    QVERIFY(deck);
    auto* play = deck->findChild<QPushButton*>("deckPlay");
    auto* mixButton = djUi.findChild<QPushButton*>("djRecordMix");
    QVERIFY(play && mixButton);
    play->click();
    QVERIFY(!play->isChecked());
    QVERIFY(!dj.isPlaying(1));
    djUi.toggleRecordMix(); // Must not open a file dialog when output is absent.
    QVERIFY(!mixButton->isChecked());
    QVERIFY(!dj.isRecording());
    QVERIFY(!djStatus.isEmpty());

    QVERIFY(engine.startProcessing());
    recUi.toggleRecord();
    QVERIFY(rec.isRecording());
    std::vector<float> out(512 * 2);
    rec.processAudio(signal.data(), 2, out.data(), 2, 512, 48000);
    const auto captured = rec.getWaveformData(0, 0, 512);
    QVERIFY(!captured.isEmpty());
    const double position = rec.position();
    backend.activeResult = 0;
    engine.checkStreamHealth(); // Device stream became inactive without a callback.
    backend.activeResult = 1;
    QVERIFY(!rec.isRecording());
    QVERIFY(!rec.isPlaying());
    QCOMPARE(rec.getWaveformData(0, 0, 512), captured);
    QCOMPARE(rec.position(), position);
    QVERIFY(recStatus.last()[0].toString().contains("Recording paused"));

    // Output-only fallback permits DJ playback but rejects recording input.
    backend.failOpen = {true, false};
    QVERIFY(engine.startProcessing());
    QCOMPARE(engine.activeInputChannels(), 0);
    recUi.toggleRecord();
    QVERIFY(!rec.isRecording());
    play->click();
    QVERIFY(dj.isPlaying(1));
    const QString mix = dir.filePath("mix.wav");
    QVERIFY(dj.startRecording(mix));
    dj.renderFrames(out.data(), 512, 2, 48000);
    const double djPos = dj.position(1);
    backend.activeResult = 0;
    engine.checkStreamHealth();
    backend.activeResult = 1;
    QVERIFY(!dj.isPlaying(1));
    QVERIFY(!dj.isRecording());
    QCOMPARE(dj.position(1), djPos);
    QVERIFY(AudioDecoder::decodeFile(mix, 48000, 2).valid);
    QVERIFY(djStatus.last()[0].toString().contains("DJ playback paused and mix recording stopped"));
    QVERIFY(djStatus.last()[0].toString().contains("audio stream stopped"));

    // Playback-only interruptions should not claim that a mix was recorded.
    QVERIFY(engine.startProcessing());
    dj.play(1);
    engine.stopProcessing();
    QVERIFY(djStatus.last()[0].toString().contains("DJ playback paused"));
    QVERIFY(!djStatus.last()[0].toString().contains("mix recording"));

    // A failure emitted while the mix is being stopped must win over the
    // generic interruption notice, as real encoder close failures do.
    QVERIFY(engine.startProcessing());
    QVERIFY(dj.startRecording(dir.filePath("error-simulation.wav")));
    QString displayedStatus;
    auto audioStatus = connect(&engine, &AudioEngine::errorOccurred, &engine, [&](const QString& text) {
        displayedStatus = text;
    });
    auto transportStatus = connect(&djUi, &DjModeWidget::statusMessage, &djUi, [&](const QString& text) {
        displayedStatus = text;
    });
    auto failOnStop = connect(&dj, &MixxxIntegration::recordingStopped, &dj, [&]() {
        emit dj.errorOccurred("simulated mix finalization failure");
    });
    backend.activeResult = 0;
    engine.checkStreamHealth();
    backend.activeResult = 1;
    QVERIFY(djStatus.last()[0].toString().contains("simulated mix finalization failure"));
    QVERIFY(displayedStatus.contains("simulated mix finalization failure"));
    QObject::disconnect(failOnStop);
    QObject::disconnect(audioStatus);
    QObject::disconnect(transportStatus);

    QVERIFY(engine.startProcessing());
    recUi.toggleRecord();
    QVERIFY(rec.isRecording());
    QVERIFY(engine.setBufferSize(512)); // Restart interrupts capture before resuming audio.
    QVERIFY(engine.isProcessing());
    QVERIFY(!rec.isRecording());
    QVERIFY(!rec.isPlaying());
    engine.stopProcessing();
    rec.shutdown();
    dj.shutdown();
    engine.shutdown();
    fakeStream = nullptr;
}

void SoundcoreTests::testAudioModeTransitions()
{
    AudioEngine engine;
    int aboutCount = 0, changedCount = 0;
    bool correctOrder = true;
    connect(&engine, &AudioEngine::modeAboutToChange, &engine, [&](AudioEngine::Mode next) {
        ++aboutCount;
        correctOrder &= engine.getMode() != next;
    });
    connect(&engine, &AudioEngine::modeChanged, &engine, [&](AudioEngine::Mode next) {
        ++changedCount;
        correctOrder &= engine.getMode() == next && aboutCount == changedCount;
    });
    engine.setMode(AudioEngine::Mode::DJ);
    QCOMPARE(aboutCount, 0);
    engine.setMode(AudioEngine::Mode::Recording);
    QCOMPARE(aboutCount, 1);
    QCOMPARE(changedCount, 1);
    engine.setMode(AudioEngine::Mode::Recording);
    QCOMPARE(aboutCount, 1);
    engine.setMode(AudioEngine::Mode::DJ);
    QVERIFY(correctOrder);
    QCOMPARE(aboutCount, 2);
    QCOMPARE(changedCount, 2);

    // The audio callback reads the mode while the control thread switches it.
    std::atomic<bool> running{true};
    std::atomic<bool> valid{true};
    std::thread reader([&]() {
        while (running.load(std::memory_order_relaxed)) {
            const auto value = engine.getMode();
            if (value != AudioEngine::Mode::DJ && value != AudioEngine::Mode::Recording)
                valid.store(false, std::memory_order_relaxed);
        }
    });
    for (int i = 0; i < 1000; ++i)
        engine.setMode(i % 2 ? AudioEngine::Mode::DJ : AudioEngine::Mode::Recording);
    running.store(false, std::memory_order_relaxed);
    reader.join();
    QVERIFY(valid.load());
    QVERIFY(correctOrder);

    // Reentrant requests do not interleave signal pairs, and the last request
    // wins even when it names the mode current before the transition.
    AudioEngine nested;
    QStringList events;
    connect(&nested, &AudioEngine::modeAboutToChange, &nested, [&](AudioEngine::Mode next) {
        events << (next == AudioEngine::Mode::Recording ? "about recording" : "about dj");
        if (next == AudioEngine::Mode::Recording) {
            nested.setMode(AudioEngine::Mode::Recording);
            nested.setMode(AudioEngine::Mode::DJ);
        }
    });
    connect(&nested, &AudioEngine::modeChanged, &nested, [&](AudioEngine::Mode next) {
        events << (next == AudioEngine::Mode::Recording ? "changed recording" : "changed dj");
        QCOMPARE(nested.getMode(), next);
    });
    nested.setMode(AudioEngine::Mode::Recording);
    QCOMPARE(events, (QStringList{"about recording", "changed recording", "about dj", "changed dj"}));
    QCOMPARE(nested.getMode(), AudioEngine::Mode::DJ);

    AudioEngine nestedChanged;
    QStringList changedEvents;
    connect(&nestedChanged, &AudioEngine::modeChanged, &nestedChanged, [&](AudioEngine::Mode next) {
        changedEvents << (next == AudioEngine::Mode::Recording ? "recording" : "dj");
        if (next == AudioEngine::Mode::Recording) nestedChanged.setMode(AudioEngine::Mode::DJ);
    });
    nestedChanged.setMode(AudioEngine::Mode::Recording);
    QCOMPARE(changedEvents, (QStringList{"recording", "dj"}));
    QCOMPARE(nestedChanged.getMode(), AudioEngine::Mode::DJ);
}

void SoundcoreTests::testAudioClientRouting()
{
    auto& engine = AudioEngine::instance();
    // No physical device is involved in these injected PortAudio-style blocks.
    QVERIFY(!engine.isProcessing());
    RingBuffer captureMono(1, 4), monitorStereo(2, 8), ignoredInput(2, 8), sourceMono(1, 8);
    struct Cleanup {
        AudioEngine& engine;
        std::vector<int> clients;
        int callback = -1;
        ~Cleanup() {
            if (callback >= 0) engine.unregisterAudioCallback(callback);
            for (int id : clients) engine.unregisterClient(id);
        }
    } cleanup{engine};
    const int recorder = engine.registerClient({AudioEngine::ClientType::Recorder, 1, &captureMono, nullptr, nullptr});
    const int monitor = engine.registerClient({AudioEngine::ClientType::Monitor, 2, &monitorStereo, nullptr, nullptr});
    const int deck = engine.registerClient({AudioEngine::ClientType::Deck, 1, &ignoredInput, &sourceMono, nullptr});
    cleanup.clients = {recorder, monitor, deck};
    QSignalSpy errors(&engine, &AudioEngine::errorOccurred);
    QVERIFY(!engine.connectClients(deck, recorder));
    QVERIFY(!engine.disconnectClients(deck, recorder));
    QVERIFY(!engine.connectClients(-1, -1));
    QCOMPARE(errors.size(), 3);
    QVERIFY(errors[0][0].toString().contains("not supported"));

    int callbackCount = 0;
    int lastInChannels = -1, lastOutChannels = -1;
    cleanup.callback = engine.registerAudioCallback([&](const float*, int inChannels, float* output,
                                                        int outChannels, int frames, double) {
        ++callbackCount;
        lastInChannels = inChannels;
        lastOutChannels = outChannels;
        if (output && outChannels > 0)
            for (int i = 0; i < frames * outChannels; ++i) output[i] += 0.1f;
    });
    const float input[] = {0.2f, 0.6f, -0.2f, 0.2f, 0.8f, 0.4f, -0.6f, -0.2f};
    QSignalSpy xruns(&engine, &AudioEngine::xrunOccurred);
    engine.processAudioBlock(input, 2, nullptr, 0, 4);
    QCOMPARE(callbackCount, 1);
    QCOMPARE(lastInChannels, 2);
    QCOMPARE(lastOutChannels, 0);
    QCOMPARE(captureMono.availableRead(), 4);
    QCOMPARE(monitorStereo.availableRead(), 4);
    QCOMPARE(ignoredInput.availableRead(), 0); // Deck clients are not capture clients.
    float mono[4]{};
    QCOMPARE(captureMono.peek(mono, 4, 1), 4);
    const float expected[] = {0.4f, 0.0f, 0.6f, -0.4f};
    for (int i = 0; i < 4; ++i) QVERIFY(std::abs(mono[i] - expected[i]) < 1e-6f);
    float copied[8]{};
    QCOMPARE(monitorStereo.read(copied, 4, 2), 4);
    QVERIFY(std::equal(copied, copied + 8, input));

    // Full capture buffers drop new frames but deliver one coalesced xrun.
    engine.processAudioBlock(input, 2, nullptr, 0, 4);
    engine.processAudioBlock(input, 2, nullptr, 0, 4);
    // Device and capture buffer overruns share the same pending notification.
    AudioEngine::paCallback(nullptr, nullptr, 0, nullptr, paOutputUnderflow, &engine);
    QCOMPARE(xruns.size(), 0);
    QCoreApplication::processEvents();
    QCOMPARE(xruns.size(), 1);
    QCOMPARE(captureMono.read(mono, 4, 1), 4);
    for (int i = 0; i < 4; ++i) QVERIFY(std::abs(mono[i] - expected[i]) < 1e-6f);
    monitorStereo.clear(); // No producer is active during these synchronous tests.

    // Output mixing runs without an input; mono is duplicated to stereo, and
    // a partial read leaves the callback's contribution in the remaining frames.
    const float source[] = {0.2f, -0.3f};
    QCOMPARE(sourceMono.write(source, 2, 1), 2);
    float output[8] = {99, 99, 99, 99, 99, 99, 99, 99};
    engine.processAudioBlock(nullptr, 0, output, 2, 4);
    QCOMPARE(lastInChannels, 0);
    QCOMPARE(lastOutChannels, 2);
    const float mixed[] = {0.3f, 0.3f, -0.2f, -0.2f, 0.1f, 0.1f, 0.1f, 0.1f};
    for (int i = 0; i < 8; ++i) QVERIFY(std::abs(output[i] - mixed[i]) < 1e-6f);
    QCOMPARE(sourceMono.availableRead(), 0);
    QCOMPARE(captureMono.availableRead(), 0);

    // Duplex fans the same input to independent clients while mixing output.
    QCOMPARE(sourceMono.write(source, 2, 1), 2);
    engine.processAudioBlock(input, 2, output, 2, 4);
    for (int i = 0; i < 8; ++i) QVERIFY(std::abs(output[i] - mixed[i]) < 1e-6f);
    QCOMPARE(captureMono.availableRead(), 4);
    QCOMPARE(monitorStereo.availableRead(), 4);
    QCOMPARE(xruns.size(), 1);
}

void SoundcoreTests::testNonFiniteOutputSafety()
{
    AudioEngine engine;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const float large = std::numeric_limits<float>::max();
    const float source[] = {nan, inf, -inf, 2.0f, -2.0f, 0.5f,
                            large, -large, 0.25f};
    bool inject = true;
    const int callback = engine.registerAudioCallback([&](const float*, int, float* out, int channels, int frames, double) {
        if (inject && out && channels == 3 && frames == 3)
            std::copy(std::begin(source), std::end(source), out);
    });
    float output[9]{};
    engine.processAudioBlock(nullptr, 0, output, 3, 3);
    QCOMPARE(output[0], 0.0f);
    QCOMPARE(output[1], 0.0f);
    QCOMPARE(output[2], 0.0f);
    QVERIFY(std::abs(output[3] - std::tanh(2.0f)) < 1e-6f);
    QVERIFY(std::abs(output[4] + std::tanh(2.0f)) < 1e-6f);
    QCOMPARE(output[5], 0.5f);
    QCOMPARE(output[6], 1.0f);
    QCOMPARE(output[7], -1.0f);
    QCOMPARE(output[8], 0.25f);
    QVERIFY(std::isfinite(engine.outputRmsLeft()));
    QVERIFY(std::isfinite(engine.outputRmsRight()));
    QVERIFY(engine.outputRmsLeft() > 0.0f && engine.outputRmsLeft() <= 1.0f);
    QVERIFY(engine.outputRmsRight() > 0.0f && engine.outputRmsRight() <= 1.0f);

    // An invalid ring-buffer contribution or overflow is contained too.
    inject = false;
    RingBuffer first(2, 4), second(2, 4);
    const int firstId = engine.registerClient({AudioEngine::ClientType::Deck, 2, nullptr, &first, nullptr});
    const int secondId = engine.registerClient({AudioEngine::ClientType::Deck, 2, nullptr, &second, nullptr});
    const float a[] = {nan, 0.2f, large, -large};
    const float b[] = {0.1f, 0.3f, large, -large};
    QCOMPARE(first.write(a, 2, 2), 2);
    QCOMPARE(second.write(b, 2, 2), 2);
    float stereo[4]{};
    engine.processAudioBlock(nullptr, 0, stereo, 2, 2);
    QCOMPARE(stereo[0], 0.0f);
    QVERIFY(std::abs(stereo[1] - 0.5f) < 1e-6f);
    QCOMPARE(stereo[2], 0.0f);
    QCOMPARE(stereo[3], 0.0f);
    QVERIFY(std::isfinite(engine.outputRmsLeft()));
    QVERIFY(std::isfinite(engine.outputRmsRight()));
    engine.unregisterClient(firstId);
    engine.unregisterClient(secondId);
    engine.unregisterAudioCallback(callback);
    engine.processAudioBlock(nullptr, 0, stereo, 2, 2);
    QCOMPARE(engine.outputRmsLeft(), 0.0f);
    QCOMPARE(engine.outputRmsRight(), 0.0f);
}

void SoundcoreTests::testCoalescedAudioXruns()
{
    AudioEngine engine;
    QSignalSpy xruns(&engine, &AudioEngine::xrunOccurred);
    const PaStreamCallbackFlags flags[] = {
        paInputUnderflow, paInputOverflow, paOutputUnderflow, paOutputOverflow
    };
    // Each distinct PortAudio loss/underrun flag generates a notification.
    for (const auto flag : flags) {
        const int before = xruns.size();
        QCOMPARE(AudioEngine::paCallback(nullptr, nullptr, 0, nullptr, flag, &engine), int(paContinue));
        QCOMPARE(xruns.size(), before);
        QCoreApplication::processEvents();
        QCOMPARE(xruns.size(), before + 1);
    }
    AudioEngine::paCallback(nullptr, nullptr, 0, nullptr, paPrimingOutput, &engine);
    QCoreApplication::processEvents();
    QCOMPARE(xruns.size(), 4); // Normal priming is not an xrun.

    // Concurrent callback bursts must queue only one event while the owning
    // thread is busy; a new event can be delivered after the queue is drained.
    std::vector<std::thread> writers;
    for (int i = 0; i < 4; ++i) {
        writers.emplace_back([&engine, i]() {
            const auto flag = i % 2 ? paInputOverflow : paOutputUnderflow;
            for (int n = 0; n < 1000; ++n)
                AudioEngine::paCallback(nullptr, nullptr, 0, nullptr, flag, &engine);
        });
    }
    for (auto& writer : writers) writer.join();
    QCOMPARE(xruns.size(), 4);
    QCoreApplication::processEvents();
    QCOMPARE(xruns.size(), 5);
    AudioEngine::paCallback(nullptr, nullptr, 0, nullptr, paInputUnderflow, &engine);
    QCoreApplication::processEvents();
    QCOMPARE(xruns.size(), 6);
}

void SoundcoreTests::testSampleRateConverterBackpressure()
{
    const auto input = makeSineStereo(44100, 0.5, 440.0);
    const int inputFrames = static_cast<int>(input.size() / 2);
    SampleRateConverter reference(44100, 48000, 2);
    std::vector<float> expected(30000 * 2);
    int expectedFrames = reference.process(input.data(), inputFrames, expected.data(), 30000);
    expectedFrames += reference.flush(expected.data() + expectedFrames * 2, 30000 - expectedFrames);
    QCOMPARE(expectedFrames, 24000);

    SampleRateConverter constrained(44100, 48000, 2);
    std::vector<float> actual;
    float output[17 * 2];
    for (int offset = 0; offset < inputFrames; offset += 731) {
        const int count = std::min(731, inputFrames - offset);
        int n = constrained.process(input.data() + offset * 2, count, output, 17);
        actual.insert(actual.end(), output, output + n * 2);
    }
    QVERIFY(constrained.latencyFrames() > 0);
    bool drained = false;
    for (int i = 0; i < 3000; ++i) {
        int n = constrained.flush(output, 17);
        if (n == 0) {
            drained = true;
            break;
        }
        actual.insert(actual.end(), output, output + n * 2);
    }
    QVERIFY(drained);
    QCOMPARE(actual.size(), static_cast<size_t>(expectedFrames * 2));
    for (size_t i = 0; i < actual.size(); ++i)
        QVERIFY(std::abs(actual[i] - expected[i]) < 1e-5f);
    QCOMPARE(constrained.process(input.data(), 1, output, 17), 0);

    // Reset discards both the queued input and the end-of-stream state.
    constrained.reset();
    std::vector<float> afterReset(30000 * 2);
    int resetFrames = constrained.process(input.data(), inputFrames, afterReset.data(), 30000);
    resetFrames += constrained.flush(afterReset.data() + resetFrames * 2, 30000 - resetFrames);
    QCOMPARE(resetFrames, expectedFrames);
    for (int i = 0; i < resetFrames * 2; ++i)
        QVERIFY(std::abs(afterReset[i] - expected[i]) < 1e-5f);

    SampleRateConverter invalid(0, 48000, 2);
    QCOMPARE(invalid.ratio(), 0.0);
    QCOMPARE(invalid.process(input.data(), inputFrames, output, 17), 0);
}

void SoundcoreTests::testAudioEncodeDecodeRoundTrip()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    QString wavPath = dir.filePath("test_440.wav");
    auto src = makeSineStereo(48000, 1.0, 440.0, 0.5f);

    QString err;
    QVERIFY2(AudioEncoder::encodeBuffer(wavPath, "WAV", src, 48000, 2, 16, &err), qPrintable(err));

    auto decoded = AudioDecoder::decodeFile(wavPath, 48000, 2);
    QVERIFY2(decoded.valid, qPrintable(decoded.error));
    QCOMPARE(decoded.sampleRate, 48000);
    QCOMPARE(decoded.channels, 2);
    QVERIFY(decoded.durationSeconds > 0.9 && decoded.durationSeconds < 1.1);
    QVERIFY(decoded.samples.size() >= 48000 * 2 - 100);

    auto peaks = AudioDecoder::computeWaveformPeaks(decoded.samples, 2, 100);
    QCOMPARE(peaks.size(), 200);
    float maxPeak = 0.0f;
    for (float p : peaks) maxPeak = std::max(maxPeak, std::abs(p));
    QVERIFY(maxPeak > 0.4f);
}

void SoundcoreTests::testWaveformPeakSafety()
{
    const float large = std::numeric_limits<float>::max();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const std::vector<float> multichannel = {
        large, large, -large, -large, // A float accumulator overflows before cancellation.
        large, large, -large, -large / 2.0f,
        nan, inf, -0.5f, -0.5f,
        0.9f // An incomplete frame must be ignored.
    };
    const QVector<float> expected = {0, 0, 0, 1, -0.25f, 0};
    QCOMPARE(AudioDecoder::computeWaveformPeaks(multichannel, 4, 3), expected);
    const QVector<float> highResolution = {0, 0, 0, 0, 0, 0, 0, 1, 0, 1, -0.25f, 0, -0.25f, 0};
    QCOMPARE(AudioDecoder::computeWaveformPeaks(multichannel, 4, 7), highResolution);
    QCOMPARE(AudioDecoder::computeWaveformPeaks(multichannel, 4, 1), (QVector<float>{-0.25f, 1.0f}));
    QVERIFY(AudioDecoder::computeWaveformPeaks(multichannel, 0, 1).isEmpty());
    QVERIFY(AudioDecoder::computeWaveformPeaks(multichannel, 20, 1).isEmpty());
    QVERIFY(AudioDecoder::computeWaveformPeaks(multichannel, 4, 0).isEmpty());
    QVERIFY(AudioDecoder::computeWaveformPeaks(multichannel, 4, AudioDecoder::MaxWaveformPeaks + 1).isEmpty());
    QVERIFY(AudioDecoder::computeWaveformPeaks(multichannel, 4, std::numeric_limits<int>::max()).isEmpty());

    // Actual recording samples remain untouched while their displayed peaks
    // are normalized and finite.
    AudacityIntegration rec;
    QVERIFY(rec.initialize());
    QVERIFY(rec.createProject(48000, 2));
    const float input[] = {large, large, -large, -large};
    QVERIFY(rec.startRecording());
    rec.processAudio(input, 2, nullptr, 0, 2, 48000);
    rec.stopRecording();
    QCOMPARE(rec.getWaveformPeaks(0, 2), (QVector<float>{0, 1, -1, 0}));
    QCOMPARE(rec.getWaveformData(0, 0, 2)[0], large);
    rec.shutdown();

    // Even malformed callers cannot feed invalid geometry to QPainter.
    WaveformWidget widget;
    widget.resize(320, 100);
    widget.setWaveformData({nan, inf, -2.0f, 2.0f, 0.25f, 0.75f, 17.0f});
    QCOMPARE(widget.waveformData(), (QVector<float>{0, 0, -1, 1, 0.25f, 0.75f}));
    widget.setPlayheadPosition(0.5);
    widget.setPlayheadPosition(std::numeric_limits<double>::quiet_NaN());
    widget.setPlayheadPosition(std::numeric_limits<double>::infinity());
    QCOMPARE(widget.playheadPosition(), 0.5);
    widget.setSelection(0.2, 0.8);
    widget.setSelection(std::numeric_limits<double>::quiet_NaN(), 1.0);
    QVERIFY(!widget.grab().isNull());
    widget.setWaveformData({0.1f}); // Incomplete peak pair.
    QVERIFY(widget.waveformData().isEmpty());
    QVERIFY(!widget.grab().isNull());
}

void SoundcoreTests::testDecoderErrorsAndResampling()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto source = makeSineStereo(44100, 1.0, 440.0);
    int testedFormats = 0;
    for (const auto& format : QStringList{"WAV", "FLAC", "MP3", "OGG", "M4A"}) {
        const QString path = dir.filePath("valid." + format.toLower());
        QString error;
        if (!AudioEncoder::encodeBuffer(path, format, source, 44100, 2, 16, &error))
            continue; // The FFmpeg build may not provide every optional encoder.
        const auto decoded = AudioDecoder::decodeFile(path, 48000, 2);
        QVERIFY2(decoded.valid, qPrintable(format + ": " + decoded.error));
        QVERIFY(decoded.error.isEmpty());
        QCOMPARE(decoded.samples.size() % 2, size_t(0));
        QVERIFY(std::abs(decoded.durationSeconds - 1.0) < 0.08);
        QVERIFY(std::all_of(decoded.samples.cbegin(), decoded.samples.cend(), [](float x) { return std::isfinite(x); }));
        if (format == "WAV" || format == "FLAC")
            QVERIFY(std::abs(static_cast<long long>(decoded.samples.size() / 2) - 48000) <= 2);
        ++testedFormats;
    }
    QVERIFY(testedFormats >= 2);

    // FLAC's frame CRC exposes a damaged packet after valid earlier audio.
    std::vector<float> noise(44100 * 4);
    quint32 rng = 0x12345678;
    for (auto& sample : noise) {
        rng = rng * 1664525u + 1013904223u;
        sample = (static_cast<int>((rng >> 16) & 0xffff) - 32768) / 40960.0f;
    }
    const QString good = dir.filePath("good.flac");
    const QString corrupt = dir.filePath("corrupt.flac");
    QString error;
    QVERIFY2(AudioEncoder::encodeBuffer(good, "FLAC", noise, 44100, 2, 16, &error), qPrintable(error));
    QFile f(good);
    QVERIFY(f.open(QIODevice::ReadOnly));
    QByteArray bytes = f.readAll();
    f.close();
    QVERIFY(bytes.size() > 16000);
    bytes[bytes.size() / 2] = static_cast<char>(bytes[bytes.size() / 2] ^ 0x55);
    QFile damaged(corrupt);
    QVERIFY(damaged.open(QIODevice::WriteOnly));
    QCOMPARE(damaged.write(bytes), static_cast<qint64>(bytes.size()));
    damaged.close();
    const auto invalid = AudioDecoder::decodeFile(corrupt, 44100, 2);
    QVERIFY2(!invalid.valid, "CRC-corrupted FLAC was accepted");
    QVERIFY(!invalid.error.isEmpty());
    QVERIFY(invalid.samples.empty());

    // Failed imports must not replace the deck or modify the project.
    MixxxIntegration dj;
    QVERIFY(dj.initialize());
    QVERIFY(dj.loadTrack(1, good));
    const auto previousPath = dj.trackPath(1);
    QVERIFY(!dj.loadTrack(1, corrupt));
    QCOMPARE(dj.trackPath(1), previousPath);
    QVERIFY(dj.isDeckLoaded(1));
    dj.shutdown();
    AudacityIntegration rec;
    QVERIFY(rec.initialize());
    QVERIFY(rec.importAudio(0, good));
    const auto before = rec.getWaveformData(0, 0, 512);
    QVERIFY(rec.saveProject(dir.filePath("recording.sceproj")));
    QVERIFY(!rec.importAudio(0, corrupt));
    QCOMPARE(rec.getWaveformData(0, 0, 512), before);
    QVERIFY(!rec.isProjectModified());
    rec.shutdown();

    // A floating-point WAV containing NaN is not safe for either engine.
    const QString floatPath = dir.filePath("float.wav");
    QVERIFY2(AudioEncoder::encodeBuffer(floatPath, "WAV", source, 44100, 2, 32, &error), qPrintable(error));
    QFile floatFile(floatPath);
    QVERIFY(floatFile.open(QIODevice::ReadWrite));
    QByteArray wav = floatFile.readAll();
    const qsizetype dataOffset = wav.indexOf("data", 12);
    QVERIFY(dataOffset >= 0 && dataOffset + 12 <= wav.size());
    // WAV PCM float is little endian: quiet NaN = 0x7fc00000.
    wav[dataOffset + 8] = 0;
    wav[dataOffset + 9] = 0;
    wav[dataOffset + 10] = static_cast<char>(0xc0);
    wav[dataOffset + 11] = static_cast<char>(0x7f);
    QVERIFY(floatFile.resize(0));
    QVERIFY(floatFile.seek(0));
    QCOMPARE(floatFile.write(wav), static_cast<qint64>(wav.size()));
    floatFile.close();
    const auto invalidFloat = AudioDecoder::decodeFile(floatPath, 44100, 2);
    QVERIFY(!invalidFloat.valid);
    QVERIFY(!invalidFloat.error.isEmpty());
    QVERIFY(invalidFloat.samples.empty());
}

void SoundcoreTests::testAudioEncoderFinalization()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto input = makeSineStereo(48000, 0.0521, 440.0);
    const QString path = dir.filePath("partial.wav");
    AudioEncoder encoder;
    QVERIFY2(encoder.open(path, "WAV", 48000, 2, 16), qPrintable(encoder.lastError()));
    QVERIFY(encoder.writeFrames(input.data(), 17));
    QVERIFY(encoder.writeFrames(input.data() + 34, static_cast<int>(input.size() / 2) - 17));
    QVERIFY2(encoder.close(), qPrintable(encoder.lastError()));
    auto decoded = AudioDecoder::decodeFile(path, 48000, 2);
    QVERIFY2(decoded.valid, qPrintable(decoded.error));
    QCOMPARE(decoded.samples.size(), input.size());
    QVERIFY(std::abs(decoded.samples.back() - input.back()) < 0.0002f);

    const QString flac = dir.filePath("partial.flac");
    QString error;
    QVERIFY2(AudioEncoder::encodeBuffer(flac, "FLAC", input, 48000, 2, 16, &error), qPrintable(error));
    auto decodedFlac = AudioDecoder::decodeFile(flac, 48000, 2);
    QVERIFY2(decodedFlac.valid, qPrintable(decodedFlac.error));
    QCOMPARE(decodedFlac.samples.size(), input.size());
    QVERIFY(std::abs(decodedFlac.samples.back() - input.back()) < 0.0002f);

    const QString unknown = dir.filePath("existing.unknown");
    QFile file(unknown);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write("original"), qint64(8));
    file.close();
    QVERIFY(!AudioEncoder::encodeBuffer(unknown, "unknown", input, 48000, 2, 16, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), QByteArray("original"));
    file.close();
    auto malformed = input;
    malformed.pop_back();
    QVERIFY(!AudioEncoder::encodeBuffer(unknown, "WAV", malformed, 48000, 2, 16, &error));
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), QByteArray("original"));
    file.close();

    MixxxIntegration rateDj;
    QVERIFY(rateDj.initialize());
    QSignalSpy rateErrors(&rateDj, &MixxxIntegration::errorOccurred);
    QSignalSpy rateStopped(&rateDj, &MixxxIntegration::recordingStopped);
    QVERIFY(rateDj.startRecording(dir.filePath("rate-change.wav")));
    std::vector<float> rateOut(1024 * 2, 0.0f);
    rateDj.renderFrames(rateOut.data(), 1024, 2, 44100);
    QVERIFY(!rateDj.isRecording());
    QTRY_COMPARE(rateErrors.size(), 1);
    QTRY_COMPARE(rateStopped.size(), 1);
    QVERIFY(rateErrors.at(0).at(0).toString().contains("sample rate"));
    rateDj.shutdown();

#ifdef Q_OS_LINUX
    // /dev/full accepts an open but reports ENOSPC, including errors that
    // occur only when buffered output is flushed during finalization.
    if (QFileInfo::exists("/dev/full")) {
        const std::vector<float> shortInput(20, 0.1f);
        QVERIFY(!AudioEncoder::encodeBuffer("/dev/full", "WAV", shortInput, 48000, 2, 16, &error));
        QVERIFY(!error.isEmpty());

        MixxxIntegration dj;
        QVERIFY(dj.initialize());
        QSignalSpy errors(&dj, &MixxxIntegration::errorOccurred);
        QSignalSpy stopped(&dj, &MixxxIntegration::recordingStopped);
        if (dj.startRecording("/dev/full")) {
            std::vector<float> out(4096 * 2, 0);
            for (int i = 0; i < 10 && dj.isRecording(); ++i)
                dj.renderFrames(out.data(), 4096, 2, 48000);
            if (dj.isRecording()) dj.stopRecording();
            QTRY_VERIFY(errors.size() >= 1);
            QTRY_COMPARE(stopped.size(), 1);
            QVERIFY(!dj.isRecording());
        } else {
            QCOMPARE(errors.size(), 1);
        }
        dj.shutdown();
    }
#endif
}

void SoundcoreTests::testAtomicExportFailure()
{
#ifdef Q_OS_UNIX
    if (qEnvironmentVariableIsSet("SOUNDCORE_ATOMIC_EXPORT_CHILD")) {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("existing.wav");
        QFile existing(path);
        QVERIFY(existing.open(QIODevice::WriteOnly));
        QCOMPARE(existing.write("original audio"), qint64(14));
        existing.close();
        struct rlimit limit{};
        QVERIFY(getrlimit(RLIMIT_FSIZE, &limit) == 0);
        if (limit.rlim_max != RLIM_INFINITY && limit.rlim_max < 4096)
            QSKIP("File size limit too small for this test");
        limit.rlim_cur = 4096;
        std::signal(SIGXFSZ, SIG_IGN);
        QVERIFY(setrlimit(RLIMIT_FSIZE, &limit) == 0);
        QString error;
        const auto large = makeSineStereo(48000, 0.25, 440);
        QVERIFY(!AudioEncoder::encodeBuffer(path, "WAV", large, 48000, 2, 16, &error));
        QVERIFY(!error.isEmpty());
        QVERIFY(existing.open(QIODevice::ReadOnly));
        QCOMPARE(existing.readAll(), QByteArray("original audio"));
        existing.close();
        const auto hidden = QDir(dir.path()).entryList({".soundcore-export-*"}, QDir::Files | QDir::Hidden);
        QVERIFY(hidden.isEmpty());
        return;
    }
    // A child process isolates the file-size limit and SIGXFSZ handling from
    // the rest of the test suite. The encoder must fail after output begins.
    QProcess child;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("SOUNDCORE_ATOMIC_EXPORT_CHILD", "1");
    child.setProcessEnvironment(env);
    child.start(QCoreApplication::applicationFilePath(), {"testAtomicExportFailure"});
    QVERIFY(child.waitForStarted(10000));
    QVERIFY(child.waitForFinished(30000));
    const QByteArray log = child.readAllStandardOutput() + child.readAllStandardError();
    QVERIFY2(child.exitStatus() == QProcess::NormalExit, log.constData());
    QVERIFY2(child.exitCode() == 0, log.constData());
#endif
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath("mix.wav");
    QFile target(path);
    QVERIFY(target.open(QIODevice::WriteOnly));
    QCOMPARE(target.write("old"), qint64(3));
    target.close();
    QString error;
    const auto signal = makeSineStereo(48000, 0.05, 330);
    // An empty format still resolves using the destination extension, not the
    // suffixless staging file.
    QVERIFY2(AudioEncoder::encodeBuffer(path, "", signal, 48000, 2, 16, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    const auto decoded = AudioDecoder::decodeFile(path, 48000, 2);
    QVERIFY(decoded.valid);
    QCOMPARE(decoded.samples.size(), signal.size());
    QVERIFY(!AudioEncoder::encodeBuffer(dir.path(), "WAV", signal, 48000, 2, 16, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(QDir(dir.path()).entryList({".soundcore-export-*"}, QDir::Files | QDir::Hidden).isEmpty());
}

void SoundcoreTests::testMixxxDjEngine()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString trackPath = dir.filePath("deck1.wav");
    auto src = makeSineStereo(48000, 2.0, 220.0, 0.6f);
    QVERIFY(AudioEncoder::encodeBuffer(trackPath, "WAV", src, 48000, 2, 16));

    MixxxIntegration dj;
    QVERIFY(dj.initialize());
    QVERIFY(dj.loadTrack(1, trackPath));
    QVERIFY(dj.isDeckLoaded(1));
    QCOMPARE(dj.waveformPeaks(1, 200).size(), 400);

    dj.setVolume(1, 0.9f);
    dj.setEq(1, 1.0f, 1.0f, 1.0f);
    dj.setCrossfader(-1.0f); // Full left (Deck 1)
    dj.play(1);
    QVERIFY(dj.isPlaying(1));

    // Record mix while rendering
    QString mixOut = dir.filePath("mix_rec.wav");
    QVERIFY(dj.startRecording(mixOut));

    std::vector<float> out(1024 * 2, 0.0f);
    dj.renderFrames(out.data(), 1024, 2, 48000.0);

    float energy = 0.0f;
    for (float s : out) energy += s * s;
    QVERIFY(energy > 1.0f);

    // Hotcue set & jump
    dj.setPosition(1, 0.5);
    dj.triggerHotcue(1, 1); // sets hotcue 1 at 0.5
    dj.setPosition(1, 0.1);
    dj.triggerHotcue(1, 1); // jumps back to 0.5
    QVERIFY(std::abs(dj.position(1) - 0.5) < 0.02);

    // Effect + Filter + Bypass + Parameters
    QVERIFY(dj.enableEffect(1, 1, "Delay"));
    dj.setEffectParameter(1, 1, "Mix", 0.5f);
    dj.setEffectParameter(1, 1, "Depth", 0.7f);
    dj.setEffectParameter(1, 1, "Rate", 0.4f);
    dj.setEffectParameter(1, 1, "Feedback", 0.35f);
    dj.setEffectBypass(1, 1, false);
    dj.setFilter(1, 800.0f, 0.4f);
    std::fill(out.begin(), out.end(), 0.0f);
    dj.renderFrames(out.data(), 1024, 2, 48000.0);
    dj.setEffectBypass(1, 1, true);

    dj.stopRecording();
    QVERIFY(QFileInfo::exists(mixOut));
    auto recDec = AudioDecoder::decodeFile(mixOut, 48000, 2);
    QVERIFY(recDec.valid);

    dj.scanLibrary({dir.path()});
    QCOMPARE(dj.libraryTracks().size(), 2);
    QVERIFY(dj.getCrates().contains("Recordings"));
    QStringList recs = dj.getPlaylistTracks("Recordings");
    QCOMPARE(recs.size(), 1);
    QVERIFY(recs[0].endsWith("mix_rec.wav"));
    QCOMPARE(dj.getPlaylistTracks("Recently Added").size(), 2);

    dj.shutdown();
}

void SoundcoreTests::testDjSampleRangeSafety()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString ordinary = dir.filePath("ordinary.wav");
    const auto source = makeSineStereo(48000, 1.0, 440.0, 0.3f);
    QVERIFY(AudioEncoder::encodeBuffer(ordinary, "WAV", source, 48000, 2, 32));
    auto patchSamples = [&](const QString& path, float value) {
        if (!QFile::copy(ordinary, path)) return false;
        QFile file(path);
        if (!file.open(QIODevice::ReadWrite)) return false;
        QByteArray wav = file.readAll();
        const qsizetype offset = wav.indexOf("data", 12);
        if (offset < 0 || offset + 16 > wav.size()) return false;
        const float values[] = {value, -value};
        for (int i = 0; i < 2; ++i) {
            const std::uint32_t bits = std::bit_cast<std::uint32_t>(values[i]);
            for (int b = 0; b < 4; ++b)
                wav[offset + 8 + i * 4 + b] = static_cast<char>((bits >> (8 * b)) & 0xff);
        }
        return file.resize(0) && file.seek(0) && file.write(wav) == wav.size();
    };
    const QString extreme = dir.filePath("extreme.wav");
    const QString headroom = dir.filePath("headroom.wav");
    QVERIFY(patchSamples(extreme, std::numeric_limits<float>::max()));
    QVERIFY(patchSamples(headroom, 16.0f));
    const auto decoded = AudioDecoder::decodeFile(extreme, 48000, 2);
    QVERIFY2(decoded.valid, qPrintable(decoded.error));
    QVERIFY(std::abs(decoded.samples[0]) > 16.0f); // Finite, but unsafe for DJ DSP.
    const auto supported = AudioDecoder::decodeFile(headroom, 48000, 2);
    QVERIFY2(supported.valid, qPrintable(supported.error));
    QCOMPARE(supported.samples[0], 16.0f);

    MixxxIntegration dj;
    QVERIFY(dj.initialize());
    QVERIFY(dj.loadTrack(1, ordinary));
    dj.play(1);
    const double position = dj.position(1);
    QSignalSpy errors(&dj, &MixxxIntegration::errorOccurred);
    QVERIFY(!dj.loadTrack(1, extreme));
    QCOMPARE(errors.size(), 1);
    QVERIFY(errors[0][0].toString().contains("supported DJ range"));
    QCOMPARE(dj.trackPath(1), ordinary);
    QVERIFY(dj.isPlaying(1));
    QCOMPARE(dj.position(1), position);

    QVERIFY(dj.loadTrack(1, headroom));
    dj.setCrossfader(-1.0f);
    dj.setVolume(1, 1.0f);
    dj.setMasterVolume(1.0f);
    dj.setEq(1, 2.0f, 2.0f, 2.0f);
    dj.setFilter(1, 800.0f, 0.8f);
    QVERIFY(dj.enableEffect(1, 1, "Delay"));
    QVERIFY(dj.enableEffect(1, 2, "Bitcrusher"));
    QVERIFY(dj.enableEffect(1, 3, "Compressor"));
    QVERIFY(dj.enableEffect(1, 4, "Filter"));
    for (int slot = 1; slot <= 4; ++slot) {
        // Keep a dry contribution: a fully wet default delay is longer than
        // this render window, and maximum bitcrushing can quantize it away.
        dj.setEffectParameter(1, slot, "Mix", 0.5f);
        dj.setEffectParameter(1, slot, "Depth", 0.7f);
        dj.setEffectParameter(1, slot, "Feedback", 0.85f);
    }
    const QString mix = dir.filePath("safe-mix.wav");
    QVERIFY(dj.startRecording(mix));
    dj.play(1);
    double energy = 0.0;
    for (int block = 0; block < 10; ++block) {
        std::vector<float> output(1024 * 2, 0.0f);
        dj.renderFrames(output.data(), 1024, 2, 48000);
        for (float sample : output) {
            QVERIFY(std::isfinite(sample));
            QVERIFY(std::abs(sample) <= 1.0f);
            if (block > 1) energy += static_cast<double>(sample) * sample;
        }
        QVERIFY(std::isfinite(dj.masterLevelLeft()));
        QVERIFY(std::isfinite(dj.masterLevelRight()));
    }
    QVERIFY(energy > 0.01); // DSP must recover rather than remain poisoned.
    QVERIFY(dj.stopRecording());
    const auto recorded = AudioDecoder::decodeFile(mix, 48000, 2);
    QVERIFY2(recorded.valid, qPrintable(recorded.error));
    QVERIFY(!recorded.samples.empty());
    QVERIFY(std::all_of(recorded.samples.cbegin(), recorded.samples.cend(),
                        [](float v) { return std::isfinite(v) && std::abs(v) <= 1.0f; }));
    dj.shutdown();
}

void SoundcoreTests::testDjTransportAndUi()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    // A short, constant signal makes the last frame observable.
    const QString path = dir.filePath("short.wav");
    const std::vector<float> samples(1000 * 2, 0.4f);
    QVERIFY(AudioEncoder::encodeBuffer(path, "WAV", samples, 48000, 2, 16));
    MixxxIntegration dj;
    QVERIFY(dj.initialize());
    DjModeWidget ui(&dj);
    QCOMPARE(ui.findChildren<DeckWidget*>().size(), 4);
    auto* deck1 = ui.findChild<DeckWidget*>("deckWidget1");
    QVERIFY(deck1);
    auto* play = deck1->findChild<QPushButton*>("deckPlay");
    auto* loop = deck1->findChild<QPushButton*>("deckLoop");
    auto* cue = deck1->findChild<QPushButton*>("deckCue");
    auto* pitch = deck1->findChild<QSlider*>("deckPitch");
    QVERIFY(play && loop && cue && pitch);
    play->click();
    QVERIFY(!play->isChecked());
    QVERIFY(!dj.isPlaying(1));
    loop->click();
    QVERIFY(!loop->isChecked());
    QVERIFY(!cue->isEnabled());
    QSignalSpy errors(&dj, &MixxxIntegration::errorOccurred);
    dj.setCue(1, true);
    QVERIFY(!dj.cue(1));
    QCOMPARE(errors.size(), 1);

    QVERIFY(dj.loadTrack(1, path));
    dj.setCrossfader(-1.0f);
    dj.setVolume(1, 1.0f);
    dj.setMasterVolume(1.0f);
    dj.setRate(1, 1.25);
    QCOMPARE(pitch->value(), 25);
    dj.setPosition(1, 0.5);
    QVERIFY(std::abs(dj.position(1) - 0.5) < 1e-10);
    dj.setPosition(1, std::numeric_limits<double>::quiet_NaN());
    dj.setRate(1, std::numeric_limits<double>::quiet_NaN());
    QVERIFY(std::abs(dj.position(1) - 0.5) < 1e-10);
    QCOMPARE(dj.rate(1), 1.25);
    // No reference deck means SYNC must not silently reset the pitch.
    QSignalSpy rateChanges(&dj, &MixxxIntegration::deckRateChanged);
    dj.syncDeck(1);
    QCOMPARE(dj.rate(1), 1.25);
    QCOMPARE(rateChanges.size(), 0);
    QVERIFY(dj.loadTrack(2, path));
    dj.setRate(2, 1.7);
    dj.play(2);
    dj.syncDeck(1);
    QVERIFY(std::abs(dj.rate(1) - 1.7) < 0.0001);
    QCOMPARE(pitch->value(), 70);
    bool bpmUpdated = false;
    for (auto* label : deck1->findChildren<QLabel*>())
        if (label->text() == "BPM: 204.0") bpmUpdated = true;
    QVERIFY(bpmUpdated);
    dj.stop(2);

    // Wrap fractional-rate loops without losing the overshoot on each cycle.
    dj.setRate(1, 1.7);
    dj.setPosition(1, 0.2);
    QVERIFY(dj.setLoop(1, true, 0.2, 0.206));
    dj.play(1);
    std::vector<float> out(5 * 2);
    dj.renderFrames(out.data(), 5, 2, 48000);
    QVERIFY(std::abs(dj.position(1) - 0.2025) < 1e-8);
    QVERIFY(dj.setLoop(1, false, 0.0, 0.0));
    QVERIFY(!dj.setLoop(1, true, 1.0, 1.0));
    const double beforeInvalidRate = dj.position(1);
    std::fill(out.begin(), out.end(), 0.0f);
    dj.renderFrames(out.data(), 5, 2, std::numeric_limits<double>::quiet_NaN());
    QCOMPARE(dj.position(1), beforeInvalidRate);
    QVERIFY(std::all_of(out.cbegin(), out.cend(), [](float x) { return x == 0.0f; }));
    dj.stop(1);

    // The final sample is rendered, position reaches exactly 100%, and the
    // transport sends a stop notification even for very short tracks.
    dj.setRate(1, 1.0);
    QSignalSpy stopped(&dj, &MixxxIntegration::deckPlayingChanged);
    QSignalSpy positions(&dj, &MixxxIntegration::deckPositionChanged);
    dj.play(1);
    std::vector<float> full(1000 * 2);
    dj.renderFrames(full.data(), 1000, 2, 48000);
    QVERIFY(!dj.isPlaying(1));
    QVERIFY(std::abs(full[1998]) > 0.05f);
    QCOMPARE(dj.position(1), 1.0);
    QTRY_VERIFY(!play->isChecked());
    QCOMPARE(stopped.last()[0].toInt(), 1);
    QCOMPARE(stopped.last()[1].toBool(), false);
    bool sawFinalPosition = false;
    for (const auto& event : positions)
        if (event[0].toInt() == 1 && event[1].toDouble() == 1.0) sawFinalPosition = true;
    QVERIFY(sawFinalPosition);

    // A stale queued end event must not stop a newly restarted deck.
    stopped.clear();
    dj.play(1);
    dj.renderFrames(full.data(), 1000, 2, 48000);
    dj.play(1);
    QVERIFY(dj.isPlaying(1));
    QCoreApplication::processEvents();
    QVERIFY(play->isChecked());
    for (const auto& event : stopped)
        QVERIFY(event[0].toInt() != 1 || event[1].toBool());
    dj.stop(1);
    dj.shutdown();
}

void SoundcoreTests::testDjActiveDeckOverview()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString first = dir.filePath("first.wav");
    const QString second = dir.filePath("second.wav");
    QVERIFY(AudioEncoder::encodeBuffer(first, "WAV", makeSineStereo(48000, 0.2, 220, 0.2f), 48000, 2, 16));
    QVERIFY(AudioEncoder::encodeBuffer(second, "WAV", makeSineStereo(48000, 0.2, 500, 0.8f), 48000, 2, 16));
    MixxxIntegration dj;
    QVERIFY(dj.initialize());
    QVERIFY(dj.loadTrack(1, first));
    dj.setPosition(1, 0.25);
    DjModeWidget ui(&dj); // Also initialize correctly with a preloaded engine.
    auto* overview = ui.findChild<WaveformWidget*>("mainDjWaveform");
    auto* label = ui.findChild<QLabel*>("activeDeckLabel");
    auto* deck1 = ui.findChild<DeckWidget*>("deckWidget1");
    auto* deck2 = ui.findChild<DeckWidget*>("deckWidget2");
    auto* deck3 = ui.findChild<DeckWidget*>("deckWidget3");
    QVERIFY(overview && label && deck1 && deck2 && deck3);
    auto* select1 = deck1->findChild<QPushButton*>("deckSelect");
    auto* select2 = deck2->findChild<QPushButton*>("deckSelect");
    auto* select3 = deck3->findChild<QPushButton*>("deckSelect");
    auto* play1 = deck1->findChild<QPushButton*>("deckPlay");
    auto* deck2Wave = deck2->findChild<WaveformWidget*>("deckWaveform");
    QVERIFY(select1 && select2 && select3 && play1 && deck2Wave);
    QCOMPARE(overview->waveformData(), dj.waveformPeaks(1));
    QCOMPARE(overview->playheadPosition(), 0.25);
    QVERIFY(select1->isChecked());

    QVERIFY(dj.loadTrack(2, second));
    dj.setPosition(2, 0.6);
    QVERIFY(dj.waveformPeaks(1) != dj.waveformPeaks(2));
    QCOMPARE(overview->waveformData(), dj.waveformPeaks(2));
    QCOMPARE(overview->playheadPosition(), 0.6);
    QVERIFY(select2->isChecked());
    QVERIFY(!select1->isChecked());
    select1->click();
    QCOMPARE(label->text(), QString("Active deck: 1"));
    QCOMPARE(overview->waveformData(), dj.waveformPeaks(1));
    QCOMPARE(overview->playheadPosition(), 0.25);
    dj.setPosition(2, 0.4);
    QCOMPARE(overview->playheadPosition(), 0.25); // Inactive updates do not affect it.

    overview->resize(1001, 100);
    QMouseEvent seek(QEvent::MouseButtonPress, QPointF(750, 40), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(overview, &seek);
    QCOMPARE(dj.position(1), 0.75);
    QCOMPARE(dj.position(2), 0.4);
    ui.playOrPauseActive();
    QVERIFY(dj.isPlaying(1));
    QVERIFY(!dj.isPlaying(2));
    ui.playOrPauseActive();
    QVERIFY(!dj.isPlaying(1));

    // Seeking a deck waveform also selects it; shift does not create a dead selection in DJ mode.
    deck2Wave->resize(1001, 100);
    QMouseEvent deckSeek(QEvent::MouseButtonPress, QPointF(800, 40), Qt::LeftButton, Qt::LeftButton, Qt::ShiftModifier);
    QApplication::sendEvent(deck2Wave, &deckSeek);
    QCOMPARE(dj.position(2), 0.8);
    QCOMPARE(overview->waveformData(), dj.waveformPeaks(2));
    QCOMPARE(overview->playheadPosition(), 0.8);
    QVERIFY(select2->isChecked());
    play1->click();
    QVERIFY(dj.isPlaying(1));
    QCOMPARE(overview->waveformData(), dj.waveformPeaks(1));
    QCOMPARE(overview->playheadPosition(), 0.75);
    dj.pause(1);

    // An empty deck clears the overview and cannot produce a false seek position.
    select3->click();
    QVERIFY(overview->waveformData().isEmpty());
    QCOMPARE(overview->playheadPosition(), 0.0);
    QApplication::sendEvent(overview, &seek);
    QCOMPARE(overview->playheadPosition(), 0.0);
    QCOMPARE(dj.position(3), 0.0);
    select3->click(); // The selected button cannot be toggled off.
    QVERIFY(select3->isChecked());

    select1->click();
    dj.setPosition(1, 1.0);
    dj.play(1); // Restarting at EOF updates the playhead immediately.
    QCOMPARE(dj.position(1), 0.0);
    QCOMPARE(overview->playheadPosition(), 0.0);
    dj.shutdown();
}

void SoundcoreTests::testMonoAudioOutput()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    constexpr int frames = 512;
    // Right-only audio would be silent if mono output discarded the right side.
    std::vector<float> rightOnly(2048 * 2, 0.0f);
    for (int i = 0; i < 2048; ++i)
        rightOnly[2 * i + 1] = 0.65f * std::sin(2.0 * M_PI * 440.0 * i / 48000.0);
    const QString path = dir.filePath("right-only.wav");
    QVERIFY(AudioEncoder::encodeBuffer(path, "WAV", rightOnly, 48000, 2, 16));

    MixxxIntegration dj;
    QVERIFY(dj.initialize());
    QVERIFY(dj.loadTrack(1, path));
    dj.setCrossfader(-1.0f);
    dj.setVolume(1, 1.0f);
    dj.setMasterVolume(1.0f);
    dj.play(1);
    std::vector<float> stereo(frames * 2, 0.0f);
    dj.renderFrames(stereo.data(), frames, 2, 48000);
    QVERIFY(std::abs(stereo[2 * 27 + 1]) > 0.1f);
    QVERIFY(std::abs(stereo[2 * 27]) < 1e-6f);

    // Reload resets the DSP history, so the two renders are comparable.
    QVERIFY(dj.loadTrack(1, path));
    const QString mixPath = dir.filePath("mix.wav");
    QVERIFY(dj.startRecording(mixPath));
    dj.play(1);
    std::vector<float> mono(frames, 0.125f); // Callback output is additive.
    dj.renderFrames(mono.data(), frames, 1, 48000);
    dj.stopRecording();
    for (int i = 0; i < frames; ++i)
        QVERIFY(std::abs(mono[i] - (0.125f + 0.5f * (stereo[2*i] + stereo[2*i+1]))) < 1e-5f);
    const auto recorded = AudioDecoder::decodeFile(mixPath, 48000, 2);
    QVERIFY(recorded.valid);
    QVERIFY(recorded.samples.size() >= stereo.size());
    for (int i = 0; i < frames; ++i) {
        QVERIFY(std::abs(recorded.samples[2*i] - stereo[2*i]) < 1e-4f);
        QVERIFY(std::abs(recorded.samples[2*i+1] - stereo[2*i+1]) < 1e-4f);
    }
    // Equal channels retain their level; opposite-polarity channels cancel.
    for (float rightPolarity : {1.0f, -1.0f}) {
        std::vector<float> signal(2048 * 2);
        for (int i = 0; i < 2048; ++i) {
            signal[2*i] = 0.4f;
            signal[2*i+1] = 0.4f * rightPolarity;
        }
        const QString phasePath = dir.filePath(rightPolarity > 0 ? "equal.wav" : "opposite.wav");
        QVERIFY(AudioEncoder::encodeBuffer(phasePath, "WAV", signal, 48000, 2, 16));
        QVERIFY(dj.loadTrack(1, phasePath));
        dj.play(1);
        std::fill(stereo.begin(), stereo.end(), 0.0f);
        dj.renderFrames(stereo.data(), frames, 2, 48000);
        QVERIFY(dj.loadTrack(1, phasePath));
        dj.play(1);
        std::fill(mono.begin(), mono.end(), 0.0f);
        dj.renderFrames(mono.data(), frames, 1, 48000);
        for (int i = 0; i < frames; ++i) {
            const float expected = rightPolarity > 0 ? stereo[2*i] : 0.0f;
            QVERIFY(std::abs(mono[i] - expected) < 5e-5f);
        }
    }
    dj.shutdown();

    AudacityIntegration rec;
    QVERIFY(rec.initialize());
    QVERIFY(rec.importAudio(0, path));
    rec.setTrackPan(0, 1.0f); // Hard right must still be heard on mono output.
    rec.setMasterVolume(1.0f);
    rec.play();
    std::fill(stereo.begin(), stereo.end(), 0.0f);
    rec.processAudio(nullptr, 0, stereo.data(), 2, frames, 48000);
    QVERIFY(std::abs(stereo[2 * 27 + 1]) > 0.1f);
    QVERIFY(std::abs(stereo[2 * 27]) < 1e-6f);
    rec.stop();
    rec.play();
    std::fill(mono.begin(), mono.end(), 0.125f);
    rec.processAudio(nullptr, 0, mono.data(), 1, frames, 48000);
    for (int i = 0; i < frames; ++i)
        QVERIFY(std::abs(mono[i] - (0.125f + 0.5f * (stereo[2*i] + stereo[2*i+1]))) < 1e-5f);
    rec.stop();

    // Monitoring uses the same stereo-to-mono output path as playback.
    QVERIFY(rec.createProject(48000, 2));
    rec.setTrackMonitor(0, 1);
    rec.setTrackPan(0, 1.0f);
    QVERIFY(rec.startRecording());
    std::fill(mono.begin(), mono.end(), 0.0f);
    rec.processAudio(rightOnly.data(), 2, mono.data(), 1, frames, 48000);
    QVERIFY(std::abs(mono[27]) > 0.1f);
    const auto captured = rec.getWaveformData(0, 0, frames);
    QVERIFY(captured.size() >= frames * 2);
    QVERIFY(std::abs(captured[2 * 27]) < 1e-6f);
    QVERIFY(std::abs(captured[2 * 27 + 1] - rightOnly[2 * 27 + 1]) < 1e-6f);
    rec.stopRecording();
    rec.shutdown();
}

void SoundcoreTests::testDjEffectsRatesAndUi()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    constexpr int inputRate = 48000;
    std::vector<float> pulse(inputRate * 2 * 2, 0.0f);
    pulse[100 * 2] = pulse[100 * 2 + 1] = 0.8f;
    const QString pulsePath = dir.filePath("pulse.wav");
    const QString silencePath = dir.filePath("silence.wav");
    QVERIFY(AudioEncoder::encodeBuffer(pulsePath, "WAV", pulse, inputRate, 2, 16));
    QVERIFY(AudioEncoder::encodeBuffer(silencePath, "WAV", std::vector<float>(pulse.size(), 0.0f), inputRate, 2, 16));
    MixxxIntegration dj;
    QVERIFY(dj.initialize());
    dj.setCrossfader(-1.0f);
    dj.setMasterVolume(0.8f);
    dj.setVolume(1, 1.0f);

    // Delays are measured in seconds at the output rate, not fixed 48 kHz.
    for (int sr : {44100, 48000, 96000, 192000}) {
        QVERIFY(dj.loadTrack(1, pulsePath));
        QVERIFY(dj.enableEffect(1, 1, "Delay"));
        dj.setEffectParameter(1, 1, "Mix", 1.0f);
        dj.setEffectParameter(1, 1, "Rate", 0.0f);
        dj.setEffectParameter(1, 1, "Feedback", 0.0f);
        dj.play(1);
        const int count = static_cast<int>(sr * 0.08);
        std::vector<float> out(count * 2, 0.0f);
        dj.renderFrames(out.data(), count, 2, sr);
        int peak = 0;
        for (int i = 1; i < count; ++i)
            if (std::abs(out[i * 2]) > std::abs(out[peak * 2])) peak = i;
        const int expected = qRound((100.0 / inputRate + 0.05) * sr);
        QVERIFY(std::abs(peak - expected) <= 3);
        QVERIFY(std::abs(out[peak * 2]) > 0.2f);
    }
    // The maximum 0.5 second delay must fit a high-rate output buffer.
    QVERIFY(dj.loadTrack(1, pulsePath));
    dj.setEffectParameter(1, 1, "Rate", 1.0f);
    dj.play(1);
    const int highFrames = static_cast<int>(192000 * 0.52);
    std::vector<float> highOut(highFrames * 2, 0.0f);
    dj.renderFrames(highOut.data(), highFrames, 2, 192000);
    const int highExpected = 400 + 96000;
    QVERIFY(std::abs(highOut[highExpected * 2]) > 0.2f);

    // Old delay contents are never replayed into a newly loaded track.
    QVERIFY(dj.loadTrack(1, pulsePath));
    dj.setEffectParameter(1, 1, "Rate", 0.0f);
    dj.play(1);
    std::vector<float> first(200 * 2, 0.0f);
    dj.renderFrames(first.data(), 200, 2, 48000);
    QVERIFY(dj.loadTrack(1, silencePath));
    dj.play(1);
    std::vector<float> silence(6000 * 2, 0.0f);
    dj.renderFrames(silence.data(), 6000, 2, 48000);
    QVERIFY(std::all_of(silence.cbegin(), silence.cend(), [](float v) { return std::abs(v) < 1e-6f; }));

    // Bypass/re-enable and output-rate changes likewise discard old tails.
    QVERIFY(dj.loadTrack(1, pulsePath));
    dj.play(1);
    dj.renderFrames(first.data(), 200, 2, 48000);
    dj.setEffectBypass(1, 1, true);
    dj.setEffectBypass(1, 1, false);
    std::fill(silence.begin(), silence.end(), 0.0f);
    dj.renderFrames(silence.data(), 6000, 2, 48000);
    QVERIFY(std::all_of(silence.cbegin(), silence.cend(), [](float v) { return std::abs(v) < 1e-6f; }));
    QVERIFY(dj.loadTrack(1, pulsePath));
    dj.play(1);
    dj.renderFrames(first.data(), 200, 2, 48000);
    std::fill(silence.begin(), silence.end(), 0.0f);
    dj.renderFrames(silence.data(), 6000, 2, 96000);
    QVERIFY(std::all_of(silence.cbegin(), silence.cend(), [](float v) { return std::abs(v) < 1e-6f; }));

    // EQ coefficients follow the output rate, rather than the rate at which
    // the deck's file was decoded. Compare boosted-to-flat gain at both rates.
    QVERIFY(dj.enableEffect(1, 1, ""));
    const QString eqPath = dir.filePath("eq.wav");
    QVERIFY(AudioEncoder::encodeBuffer(eqPath, "WAV", makeSineStereo(inputRate, 0.4, 6000, 0.2f), inputRate, 2, 16));
    dj.setMasterVolume(0.2f);
    auto measure = [&](int sr, float high) {
        dj.setEq(1, high, 1.0f, 1.0f);
        if (!dj.loadTrack(1, eqPath)) return -1.0;
        dj.play(1);
        const int frames = static_cast<int>(sr * 0.2);
        std::vector<float> output(frames * 2, 0.0f);
        dj.renderFrames(output.data(), frames, 2, sr);
        double sum = 0;
        for (int i = frames / 2; i < frames; ++i) sum += output[i * 2] * output[i * 2];
        return std::sqrt(sum / (frames / 2));
    };
    const double dry48 = measure(48000, 1.0f), boosted48 = measure(48000, 2.0f);
    const double dry96 = measure(96000, 1.0f), boosted96 = measure(96000, 2.0f);
    QVERIFY(dry48 > 0.001 && dry96 > 0.001);
    const double gain48 = boosted48 / dry48, gain96 = boosted96 / dry96;
    QVERIFY(gain48 > 1.5);
    QVERIFY(std::abs(gain48 - gain96) / gain48 < 0.15);
    dj.setEq(1, 1.0f, 1.0f, 1.0f);

    // A fresh rack must allow effect selection and show actual engine values.
    dj.setEffectParameter(1, 1, "Rate", 0.73f);
    EffectRackWidget rack(1, &dj);
    auto* combo = rack.findChild<QComboBox*>("effectSelect1");
    auto* toggle = rack.findChild<QPushButton*>("effectToggle1");
    auto* feedback = rack.findChild<QSlider*>("effect1Feedback");
    auto* rate = rack.findChild<QSlider*>("effect1Rate");
    QVERIFY(combo && toggle && feedback && rate);
    auto* defaultFeedback = rack.findChild<QSlider*>("effect2Feedback");
    QVERIFY(defaultFeedback);
    QCOMPARE(defaultFeedback->value(), 40);
    QVERIFY(combo->isEnabled());
    QVERIFY(!toggle->isEnabled());
    QCOMPARE(feedback->value(), 0); // The engine's existing setting, not a UI default.
    QCOMPARE(rate->value(), 73);
    combo->setCurrentIndex(combo->findData("Delay"));
    QVERIFY(toggle->isEnabled());
    QVERIFY(toggle->isChecked());
    QCOMPARE(dj.effectName(1, 1), QString("Delay"));
    QVERIFY(dj.isEffectEnabled(1, 1));
    feedback->setValue(30);
    QVERIFY(std::abs(dj.effectParameter(1, 1, "Feedback") - 0.3f) < 1e-6f);
    dj.setEffectParameter(1, 1, "feedback", 0.25f);
    QCOMPARE(feedback->value(), 25);
    dj.setEffectBypass(1, 1, true);
    QVERIFY(!toggle->isChecked());
    QVERIFY(combo->isEnabled());
    QVERIFY(dj.enableEffect(1, 1, "Filter"));
    QCOMPARE(combo->currentData().toString(), QString("Filter"));
    QVERIFY(toggle->isChecked());
    combo->setCurrentIndex(0);
    QVERIFY(dj.effectName(1, 1).isEmpty());
    QVERIFY(!toggle->isEnabled());
    dj.shutdown();
}

void SoundcoreTests::testUnsupportedOperationsAndCompressor()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    auto input = makeSineStereo(48000, 0.25, 440.0, 0.9f);
    const QString path = dir.filePath("loud.wav");
    QVERIFY(AudioEncoder::encodeBuffer(path, "WAV", input, 48000, 2, 16));
    MixxxIntegration dj;
    QVERIFY(dj.initialize());
    QSignalSpy djErrors(&dj, &MixxxIntegration::errorOccurred);
    QSignalSpy broadcast(&dj, &MixxxIntegration::broadcastStarted);
    QVERIFY(!dj.startBroadcast("example.invalid", 8000, "/mix", ""));
    QVERIFY(!dj.isBroadcasting());
    QCOMPARE(broadcast.size(), 0);
    QVERIFY(dj.availableMappings().isEmpty());
    QVERIFY(!dj.loadControllerMapping("Keyboard"));
    QCOMPARE(djErrors.size(), 2);
    DjModeWidget djUi(&dj);
    bool foundDisabledBroadcast = false;
    for (auto* button : djUi.findChildren<QPushButton*>()) {
        if (button->text() == "LIVE STREAM") foundDisabledBroadcast = !button->isEnabled();
    }
    QVERIFY(foundDisabledBroadcast);

    QVERIFY(dj.loadTrack(1, path));
    dj.setCrossfader(-1.0f);
    dj.setVolume(1, 1.0f);
    dj.setMasterVolume(0.5f);
    dj.play(1);
    std::vector<float> dry(4096 * 2), wet(4096 * 2);
    dj.renderFrames(dry.data(), 4096, 2, 48000);
    dj.setPosition(1, 0.0);
    QVERIFY(dj.enableEffect(1, 1, "Compressor"));
    QVERIFY(!dj.enableEffect(1, 1, "Not an effect"));
    dj.setEffectParameter(1, 1, "Mix", 1.0f);
    dj.setEffectParameter(1, 1, "Depth", 1.0f);
    dj.renderFrames(wet.data(), 4096, 2, 48000);
    double dryEnergy = 0, wetEnergy = 0;
    for (size_t i = 2048; i < dry.size(); ++i) {
        dryEnergy += dry[i] * dry[i];
        wetEnergy += wet[i] * wet[i];
    }
    QVERIFY(dryEnergy > 1.0);
    QVERIFY(wetEnergy < dryEnergy * 0.75);
    dj.shutdown();

    AudacityIntegration rec;
    QVERIFY(rec.initialize());
    QVERIFY(rec.importAudio(0, path));
    QVERIFY(rec.saveProject(dir.filePath("edits.sceproj")));
    const auto samples = rec.getWaveformData(0, 5800, 400);
    QVERIFY(!samples.isEmpty());
    QSignalSpy recErrors(&rec, &AudacityIntegration::errorOccurred);
    rec.splitClip(0, 0.5);
    rec.joinClips(0);
    QVERIFY(!rec.applyEffect(0, "Unknown Effect"));
    QVERIFY(!rec.applyEffectToSelection("Unknown Effect"));
    QCOMPARE(recErrors.size(), 4);
    QCOMPARE(rec.getWaveformData(0, 5800, 400), samples);
    QVERIFY(!rec.isProjectModified());
    rec.shutdown();

    auto& tidal = TidalManager::instance();
    QSignalSpy tidalErrors(&tidal, &TidalManager::errorOccurred);
    QSignalSpy paused(&tidal, &TidalManager::playbackPaused);
    QSignalSpy position(&tidal, &TidalManager::positionChanged);
    tidal.pause();
    tidal.stop();
    tidal.seek(500);
    tidal.setVolume(0.5f);
    QCOMPARE(tidalErrors.size(), 4);
    QCOMPARE(paused.size(), 0);
    QCOMPARE(position.size(), 0);
}

void SoundcoreTests::testAudacityRecordingAndSqliteRoundTrip()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    AudacityIntegration rec;
    QVERIFY(rec.initialize());
    QVERIFY(rec.trackCount() >= 1);
    rec.setTrackArmed(0, true);
    QVERIFY(rec.startRecording());

    auto inputSig = makeSineStereo(48000, 0.1, 330.0, 0.4f);
    std::vector<float> outBuf(inputSig.size(), 0.0f);
    rec.processAudio(inputSig.data(), 2, outBuf.data(), 2, static_cast<int>(inputSig.size() / 2), 48000.0);
    rec.stopRecording();

    QVERIFY(rec.duration() > 0.05);
    auto peaks = rec.getWaveformPeaks(0, 50);
    QCOMPARE(peaks.size(), 100);

    // Normalize + Parameterized FX + Undo/Redo
    QVERIFY(rec.applyEffect(0, "Normalize"));
    QVERIFY(rec.applyEffect(0, "Amplify", {{"gain", 1.2}}));
    QVERIFY(rec.applyEffect(0, "Delay", {{"delaySec", 0.05}, {"feedback", 0.3}, {"mix", 0.4}}));
    QVERIFY(rec.applyEffect(0, "Compressor", {{"threshold", 0.4}, {"ratio", 4.0}}));
    QVERIFY(rec.canUndo());
    QVERIFY(rec.undo());
    QVERIFY(rec.canRedo());
    QVERIFY(rec.redo());

    // Save SQLite .aup3 project and reload in a fresh instance
    QString projPath = dir.filePath("session.aup3");
    QVERIFY(rec.saveProject(projPath));
    QVERIFY(QFileInfo::exists(projPath));

    AudacityIntegration rec2;
    QVERIFY(rec2.initialize());
    QVERIFY(rec2.openProject(projPath));
    QVERIFY(rec2.duration() > 0.05);

    // Export WAV
    QString exportPath = dir.filePath("export.wav");
    QVERIFY(rec2.exportAudio(exportPath, "WAV", 48000, 16));
    auto decExport = AudioDecoder::decodeFile(exportPath, 48000, 2);
    QVERIFY(decExport.valid);

    rec2.shutdown();
    rec.shutdown();
}

void SoundcoreTests::testUnsavedProjectProtection()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    AudacityIntegration rec;
    QVERIFY(rec.initialize());
    QVERIFY(!rec.isProjectModified());
    RecordModeWidget widget(&rec);
    const QString path = dir.filePath("saved.sceproj");
    QVERIFY(rec.saveProject(path));
    QVERIFY(!rec.isProjectModified());
    rec.setTrackName(0, "Unchanged name is a no-op");
    QVERIFY(rec.isProjectModified());
    QVERIFY(rec.saveProject());
    QVERIFY(!rec.isProjectModified());
    rec.setTrackName(0, "Unchanged name is a no-op");
    QVERIFY(!rec.isProjectModified());
    rec.setTrackMute(0, true);
    QVERIFY(rec.isProjectModified());
    QVERIFY(rec.saveProject());
    rec.setTrackVolume(0, 0.5f);
    QVERIFY(rec.isProjectModified());
    QVERIFY(rec.saveProject());
    rec.setTrackPan(0, -0.5f);
    QVERIFY(rec.isProjectModified());
    QVERIFY(rec.saveProject());
    rec.setTrackInputChannel(0, 1);
    QVERIFY(rec.isProjectModified());
    QVERIFY(rec.saveProject());
    rec.setTrackInputChannel(0, 0);
    QVERIFY(rec.saveProject());

    // A snapshot taken during capture is clean only until the next block.
    QVERIFY(rec.startRecording());
    QVERIFY(rec.isProjectModified());
    QVERIFY(rec.saveProject());
    QVERIFY(!rec.isProjectModified());
    bool activePromptSeen = false;
    QTimer::singleShot(0, &widget, [&]() {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (box && box->button(QMessageBox::Cancel)) {
            activePromptSeen = true;
            box->button(QMessageBox::Cancel)->click();
        }
    });
    QVERIFY(!widget.confirmProjectChange());
    QVERIFY(activePromptSeen);
    QVERIFY(rec.isRecording());
    auto input = makeSineStereo(48000, 0.02, 330);
    std::vector<float> output(input.size());
    rec.processAudio(input.data(), 2, output.data(), 2, static_cast<int>(input.size() / 2), 48000);
    QVERIFY(rec.isProjectModified());
    rec.stopRecording();

    bool promptSeen = false;
    auto choose = [&](QMessageBox::StandardButton choice) {
        QTimer::singleShot(0, &widget, [&promptSeen, choice]() {
            auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if (box) {
                promptSeen = true;
                if (auto* button = box->button(choice)) button->click();
            }
        });
    };
    const auto original = rec.getWaveformData(0, 0, 100);
    choose(QMessageBox::Cancel);
    widget.newProject();
    QVERIFY(promptSeen);
    QVERIFY(rec.isProjectModified());
    QCOMPARE(rec.currentProjectPath(), path);
    QCOMPARE(rec.getWaveformData(0, 0, 100), original);

    // A failed save must not allow the new-project action to discard edits.
    {
        QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", "fail_unsaved_save");
        db.setDatabaseName(path);
        QVERIFY(db.open());
        QSqlQuery q(db);
        QVERIFY(q.exec("CREATE TRIGGER fail_save BEFORE INSERT ON tracks BEGIN SELECT RAISE(ABORT, 'forced failure'); END"));
    }
    QSqlDatabase::removeDatabase("fail_unsaved_save");
    promptSeen = false;
    choose(QMessageBox::Save);
    widget.newProject();
    QVERIFY(promptSeen);
    QVERIFY(rec.isProjectModified());
    QCOMPARE(rec.getWaveformData(0, 0, 100), original);
    {
        QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", "restore_unsaved_save");
        db.setDatabaseName(path);
        QVERIFY(db.open());
        QSqlQuery q(db);
        QVERIFY(q.exec("DROP TRIGGER fail_save"));
    }
    QSqlDatabase::removeDatabase("restore_unsaved_save");

    promptSeen = false;
    choose(QMessageBox::Save);
    widget.newProject();
    QVERIFY(promptSeen);
    QVERIFY(!rec.isProjectModified());
    QCOMPARE(rec.trackCount(), 14);
    AudacityIntegration saved;
    QVERIFY(saved.initialize());
    QVERIFY(saved.openProject(path));
    QCOMPARE(saved.getWaveformData(0, 0, 100), original);
    saved.shutdown();
    rec.shutdown();
}

void SoundcoreTests::testRecordingInputSafety()
{
    AudacityIntegration rec;
    QVERIFY(rec.initialize());
    QVERIFY(rec.createProject(48000, 2));
    QSignalSpy errors(&rec, &AudacityIntegration::errorOccurred);
    QSignalSpy stopped(&rec, &AudacityIntegration::recordingStopped);
    auto input = makeSineStereo(48000, 0.05, 330.0);
    std::vector<float> out(input.size());
    QVERIFY(rec.startRecording());
    rec.processAudio(input.data(), 2, out.data(), 2, static_cast<int>(input.size() / 2), 48000);
    rec.stopRecording();
    const auto original = rec.getWaveformData(0, 0, 200);
    QVERIFY(!original.isEmpty());
    rec.setPosition(0);

    QVERIFY(rec.startRecording());
    rec.processAudio(nullptr, 0, out.data(), 2, 128, 48000);
    QVERIFY(!rec.isRecording());
    QTRY_COMPARE(errors.size(), 1);
    QCOMPARE(rec.getWaveformData(0, 0, 200), original);
    QVERIFY(errors.at(0).at(0).toString().contains("no audio input"));

    rec.setTrackInputChannel(0, 1); // Stereo requires channels 1 and 2.
    QVERIFY(rec.startRecording());
    rec.processAudio(input.data(), 2, out.data(), 2, 128, 48000);
    QVERIFY(!rec.isRecording());
    QTRY_COMPARE(errors.size(), 2);
    QCOMPARE(rec.getWaveformData(0, 0, 200), original);
    QVERIFY(errors.at(1).at(0).toString().contains("unavailable input"));

    rec.setTrackInputChannel(0, 0);
    QVERIFY(rec.startRecording());
    rec.processAudio(input.data(), 2, out.data(), 2, 128, 44100);
    QVERIFY(!rec.isRecording());
    QTRY_COMPARE(errors.size(), 3);
    QCOMPARE(rec.getWaveformData(0, 0, 200), original);
    QVERIFY(errors.at(2).at(0).toString().contains("does not match"));
    QCOMPARE(stopped.size(), 4); // one normal stop and three rejected callbacks
    rec.shutdown();
}

void SoundcoreTests::testExtremeRecordingLevels()
{
    AudacityIntegration rec;
    QVERIFY(rec.initialize());
    QVERIFY(rec.createProject(48000, 2));
    constexpr int frames = 32;
    const float large = std::numeric_limits<float>::max();
    std::vector<float> input(frames * 2), output(frames * 2);
    for (int f = 0; f < frames; ++f) {
        input[f * 2] = large;
        input[f * 2 + 1] = -large;
    }
    rec.setTrackVolume(0, 2.0f);
    rec.setTrackMonitor(0, 2);
    rec.setMasterVolume(0.0f);
    rec.processAudio(input.data(), 2, output.data(), 2, frames, 48000);
    QVERIFY(std::all_of(output.cbegin(), output.cend(), [](float x) { return x == 0.0f; }));

    QVERIFY(rec.startRecording());
    rec.processAudio(input.data(), 2, output.data(), 2, frames, 48000);
    QCOMPARE(rec.trackLevel(0), 1.0f);
    QVERIFY(std::all_of(output.cbegin(), output.cend(), [](float x) { return x == 0.0f; }));
    rec.stopRecording();
    const auto captured = rec.getWaveformData(0, 0, frames);
    QCOMPARE(captured[0], large); // Meter safety does not clip captured samples.
    QCOMPARE(captured[1], -large);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString silentPath = dir.filePath("muted-master.wav");
    QVERIFY(rec.exportAudio(silentPath, "WAV", 48000, 16));
    const auto silent = AudioDecoder::decodeFile(silentPath, 48000, 2);
    QVERIFY2(silent.valid, qPrintable(silent.error));
    QVERIFY(!silent.samples.empty());
    QVERIFY(std::all_of(silent.samples.cbegin(), silent.samples.cend(),
                        [](float x) { return std::isfinite(x) && std::abs(x) < 0.001f; }));
    rec.setTrackMonitor(0, 0);
    rec.setMasterVolume(1.0f);
    rec.setPosition(0.0);
    rec.play();
    std::fill(output.begin(), output.end(), 0.0f);
    rec.processAudio(nullptr, 0, output.data(), 2, frames, 48000);
    QCOMPARE(output[0], 1.0f);
    QCOMPARE(output[1], -1.0f);
    QCOMPARE(rec.trackLevel(0), 1.0f);
    rec.shutdown();
}

void SoundcoreTests::testLiveInputMonitoring()
{
    AudacityIntegration rec;
    QVERIFY(rec.initialize());
    QVERIFY(rec.createProject(48000, 2));
    constexpr int frames = 128;
    std::vector<float> input(frames * 2, 0.3f), output(frames * 2);
    auto render = [&]() {
        std::fill(output.begin(), output.end(), 0.0f);
        rec.processAudio(input.data(), 2, output.data(), 2, frames, 48000);
        return output[0];
    };
    // Neither Off nor Auto should monitor stopped, even on an armed track.
    rec.setTrackMonitor(0, 0);
    QCOMPARE(render(), 0.0f);
    rec.setTrackMonitor(0, 1);
    QCOMPARE(render(), 0.0f);
    rec.setTrackMonitor(0, 2);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(rec.saveProject(dir.filePath("monitor.sceproj")));
    QSignalSpy levels(&rec, &AudacityIntegration::masterLevelsChanged);
    QSignalSpy positions(&rec, &AudacityIntegration::positionChanged);
    QVERIFY(std::abs(render() - std::tanh(0.3f)) < 0.001f);
    QTRY_VERIFY_WITH_TIMEOUT(!levels.isEmpty(), 2000);
    QVERIFY(levels.last()[0].toFloat() > 0.1f);
    QVERIFY(rec.trackLevel(0) > 0.2f);
    QCOMPARE(rec.position(), 0.0);
    QCOMPARE(rec.duration(), 0.0);
    QVERIFY(!rec.isProjectModified());
    QVERIFY(positions.isEmpty());

    rec.setTrackMute(0, true);
    QCOMPARE(render(), 0.0f);
    QCOMPARE(rec.trackLevel(0), 0.0f);
    rec.setTrackMute(0, false);
    QVERIFY(rec.addTrack(1));
    rec.setTrackSolo(1, true);
    QCOMPARE(render(), 0.0f);
    rec.setTrackSolo(1, false);
    rec.setTrackInputChannel(0, 1); // Stereo pair is unavailable.
    QCOMPARE(render(), 0.0f);
    rec.setTrackInputChannel(0, 0);
    input[0] = std::numeric_limits<float>::quiet_NaN();
    input[1] = std::numeric_limits<float>::infinity();
    QCOMPARE(render(), 0.0f);
    QVERIFY(std::isfinite(output[0]) && std::isfinite(output[1]));
    std::fill(input.begin(), input.end(), 0.3f);
    rec.processAudio(input.data(), 2, nullptr, 0, frames, 48000);
    QCOMPARE(rec.trackLevel(0), 0.0f);
    std::fill(output.begin(), output.end(), 0.0f);
    rec.processAudio(nullptr, 0, output.data(), 2, frames, 48000);
    QCOMPARE(output[0], 0.0f);

    // Create a clip; On adds live input, Auto selects the clip instead.
    rec.setTrackMonitor(0, 0);
    std::fill(input.begin(), input.end(), 0.2f);
    QVERIFY(rec.startRecording());
    render();
    rec.stopRecording();
    const auto waveform = rec.getWaveformData(0, 0, 64);
    rec.setPosition(0);
    std::fill(input.begin(), input.end(), 0.3f);
    rec.setTrackMonitor(0, 1);
    rec.play();
    QVERIFY(std::abs(render() - std::tanh(0.2f)) < 0.001f);
    rec.stop();
    rec.setTrackMonitor(0, 2);
    rec.play();
    QVERIFY(std::abs(render() - std::tanh(0.5f)) < 0.001f);
    rec.stop();
    QCOMPARE(rec.getWaveformData(0, 0, 64), waveform);

    // A fake stream exercises UI clearing and delayed meter updates without hardware.
    FakeAudioStream backend;
    fakeStream = &backend;
    AudioEngine engine;
    engine.m_streamApi.open = &fakeOpen;
    engine.m_streamApi.start = &fakeStart;
    engine.m_streamApi.stop = &fakeStop;
    engine.m_streamApi.isActive = &fakeIsActive;
    engine.m_streamApi.close = &fakeClose;
    engine.m_streamApi.terminate = &fakeTerminate;
    engine.m_initialized = true;
    PaStreamParameters in{};
    in.device = 2; in.channelCount = 2; in.sampleFormat = paFloat32;
    PaStreamParameters out{};
    out.device = 3; out.channelCount = 2; out.sampleFormat = paFloat32;
    QVERIFY(engine.applyInputDevice(in, "fake-in"));
    QVERIFY(engine.applyOutputDevice(out, "fake-out"));
    RecordModeWidget widget(&rec);
    widget.setAudioEngine(&engine);
    engine.setMode(AudioEngine::Mode::Recording);
    QVERIFY(engine.startProcessing());
    auto* trackMeter = widget.findChild<QProgressBar*>("recordTrackMeter0");
    auto* masterMeter = widget.findChild<QProgressBar*>("recordMasterMeterLeft");
    QVERIFY(trackMeter && masterMeter);
    render();
    QTRY_VERIFY_WITH_TIMEOUT(trackMeter->value() > 0 && masterMeter->value() > 0, 2000);
    engine.setMode(AudioEngine::Mode::DJ);
    QCOMPARE(rec.trackLevel(0), 0.0f);
    QCOMPARE(trackMeter->value(), 0);
    QCOMPARE(masterMeter->value(), 0);
    emit rec.levelMeterUpdate(0, 0.7f);
    emit rec.masterLevelsChanged(0.7f, 0.7f);
    QCOMPARE(trackMeter->value(), 0);
    QCOMPARE(masterMeter->value(), 0);
    engine.setMode(AudioEngine::Mode::Recording);
    render();
    QTRY_VERIFY_WITH_TIMEOUT(trackMeter->value() > 0 && masterMeter->value() > 0, 2000);
    engine.stopProcessing();
    QCOMPARE(rec.trackLevel(0), 0.0f);
    QCOMPARE(trackMeter->value(), 0);
    QCOMPARE(masterMeter->value(), 0);
    QTest::qWait(100);
    QCOMPARE(trackMeter->value(), 0);
    QCOMPARE(masterMeter->value(), 0);
    engine.shutdown();
    fakeStream = nullptr;
    rec.shutdown();
}

void SoundcoreTests::testRecordingTransportTransitions()
{
    AudacityIntegration rec;
    QVERIFY(rec.initialize());
    QVERIFY(rec.createProject(48000, 2));
    RecordModeWidget widget(&rec);
    QSignalSpy errors(&rec, &AudacityIntegration::errorOccurred);
    QSignalSpy paused(&rec, &AudacityIntegration::recordingPaused);
    QSignalSpy playbackStopped(&rec, &AudacityIntegration::playbackStopped);
    QSignalSpy waveform(&rec, &AudacityIntegration::trackWaveformChanged);
    QSignalSpy positions(&rec, &AudacityIntegration::positionChanged);

    // Playing an empty project must not leave the controls in a playing state.
    widget.togglePlay();
    QVERIFY(!rec.isPlaying());
    QCOMPARE(errors.size(), 1);

    rec.setTrackArmed(0, false);
    QSignalSpy armed(&rec, &AudacityIntegration::trackArmedChanged);
    widget.toggleRecord();
    QVERIFY(rec.isRecording());
    QVERIFY(rec.isPlaying());
    QVERIFY(rec.isTrackArmed(0));
    QCOMPARE(armed.size(), 1);
    auto input = makeSineStereo(48000, 0.02, 330.0);
    std::vector<float> output(input.size());
    const int frames = static_cast<int>(input.size() / 2);
    rec.processAudio(input.data(), 2, output.data(), 2, frames, 48000);
    const auto captured = rec.getWaveformData(0, 0, 128);
    QVERIFY(!captured.isEmpty());

    // Play/Pause during recording must stop capture too, preserving position.
    widget.togglePlay();
    QVERIFY(!rec.isPlaying());
    QVERIFY(!rec.isRecording());
    QCOMPARE(paused.size(), 1);
    QCOMPARE(playbackStopped.size(), 1);
    QVERIFY(!waveform.isEmpty());
    const double pausedPosition = rec.position();
    rec.processAudio(input.data(), 2, output.data(), 2, frames, 48000);
    QCOMPARE(rec.position(), pausedPosition);
    QCOMPARE(rec.getWaveformData(0, 0, 128), captured);

    // Recording resumes at the paused position; Stop refreshes the waveform.
    widget.toggleRecord();
    QVERIFY(rec.isRecording());
    rec.processAudio(input.data(), 2, output.data(), 2, frames, 48000);
    rec.setTrackArmed(0, false); // Even disarmed tracks need a final refresh.
    waveform.clear();
    widget.stopTransport();
    QVERIFY(!rec.isRecording());
    QVERIFY(!rec.isPlaying());
    QVERIFY(!waveform.isEmpty());
    QCOMPARE(rec.position(), 0.0);
    QVERIFY(rec.duration() >= 0.04);

    // EOF reports its final position and stops the UI, including with no output.
    playbackStopped.clear();
    positions.clear();
    widget.togglePlay();
    QVERIFY(rec.isPlaying());
    rec.processAudio(nullptr, 0, nullptr, 0, frames * 3, 48000);
    QVERIFY(!rec.isPlaying());
    QTRY_COMPARE(playbackStopped.size(), 1);
    QVERIFY(!positions.isEmpty());
    QCOMPARE(positions.last().at(0).toDouble(), 1.0);
    widget.togglePlay();
    QVERIFY(rec.isPlaying());
    rec.stop();

    // A queued EOF notification from a previous run must not stop a restart.
    playbackStopped.clear();
    rec.play();
    rec.processAudio(nullptr, 0, nullptr, 0, frames * 3, 48000);
    QVERIFY(!rec.isPlaying());
    rec.play();
    QVERIFY(rec.isPlaying());
    QCoreApplication::processEvents();
    QCOMPARE(playbackStopped.size(), 0);
    QVERIFY(rec.isPlaying());
    rec.stop();
    rec.shutdown();
}

void SoundcoreTests::testRecordingEditingAndHistory()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString firstFile = dir.filePath("first.wav");
    const QString secondFile = dir.filePath("second.wav");
    QVERIFY(AudioEncoder::encodeBuffer(firstFile, "WAV", makeSineStereo(48000, 0.1, 330), 48000, 2, 16));
    QVERIFY(AudioEncoder::encodeBuffer(secondFile, "WAV", makeSineStereo(48000, 0.1, 770), 48000, 2, 16));
    AudacityIntegration rec;
    QVERIFY(rec.initialize());
    RecordModeWidget widget(&rec);
    auto* table = widget.findChild<QTableView*>();
    auto* wave = widget.findChild<WaveformWidget*>();
    QVERIFY(table);
    QVERIFY(wave);
    wave->resize(1001, 100);
    QVERIFY(rec.addTrack(2));
    QCOMPARE(table->model()->rowCount(), 2);
    QVERIFY(rec.importAudio(0, firstFile));
    QVERIFY(rec.importAudio(1, secondFile));
    const auto first = rec.getWaveformData(0, 0, 10000);
    const auto second = rec.getWaveformData(1, 0, 10000);
    QCOMPARE(first.size(), second.size());
    QVERIFY(!first.isEmpty());

    // Merely selecting a different table row must target editing at that track.
    table->selectionModel()->setCurrentIndex(table->model()->index(1, 0),
                                             QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    // Shift-drag creates a range, including in reverse direction.
    const QPointF from(wave->width() * 0.75, 40), to(wave->width() * 0.25, 40);
    QMouseEvent press(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton, Qt::ShiftModifier);
    QMouseEvent move(QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton, Qt::ShiftModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton, Qt::ShiftModifier);
    QApplication::sendEvent(wave, &press);
    QApplication::sendEvent(wave, &move);
    QApplication::sendEvent(wave, &release);
    rec.cut();
    QCOMPARE(rec.getWaveformData(0, 0, 10000), first);
    const auto cutTrack = rec.getWaveformData(1, 0, 10000);
    QVERIFY(cutTrack.size() < second.size() * 3 / 4);
    QVERIFY(cutTrack.size() > second.size() / 4);

    // An unrelated mixer edit after the cut survives undo and redo.
    rec.setTrackName(1, "Edited later");
    rec.setTrackVolume(1, 0.5f);
    QVERIFY(rec.undo());
    QCOMPARE(rec.getWaveformData(1, 0, 10000), second);
    QCOMPARE(rec.trackName(1), QString("Edited later"));
    QCOMPARE(rec.trackVolume(1), 0.5f);
    QVERIFY(rec.redo());
    QCOMPARE(rec.getWaveformData(1, 0, 10000), cutTrack);
    QCOMPARE(rec.trackName(1), QString("Edited later"));

    // Both whole-track and selected-range effects need independent snapshots.
    QVERIFY(rec.applyEffect(1, "Amplify", {{"gain", 0.5}}));
    QVERIFY(rec.getWaveformData(1, 0, 10000) != cutTrack);
    QVERIFY(rec.undo());
    QCOMPARE(rec.getWaveformData(1, 0, 10000), cutTrack);
    QVERIFY(rec.redo());
    QVERIFY(rec.undo());
    QVERIFY(rec.applyEffectToSelection("Amplify", {{"gain", 0.5}}));
    QVERIFY(rec.getWaveformData(1, 0, 10000) != cutTrack);
    QVERIFY(rec.undo());
    QCOMPARE(rec.getWaveformData(1, 0, 10000), cutTrack);

    // Structure restoration refreshes the table and preserves properties by
    // identity, not by a shifted track index.
    QVERIFY(rec.removeTrack(0));
    QCOMPARE(table->model()->rowCount(), 1);
    rec.setTrackName(0, "Remaining");
    rec.setTrackMute(0, true);
    QVERIFY(rec.undo());
    QCOMPARE(table->model()->rowCount(), 2);
    QCOMPARE(rec.trackName(1), QString("Remaining"));
    QVERIFY(rec.isTrackMuted(1));
    QCOMPARE(rec.getWaveformData(0, 0, 10000), first);
    QCOMPARE(rec.getWaveformData(1, 0, 10000), cutTrack);
    QVERIFY(rec.redo());
    QCOMPARE(table->model()->rowCount(), 1);
    QCOMPARE(rec.trackName(0), QString("Remaining"));

    QVERIFY(rec.createProject(48000, 2));
    QVERIFY(rec.addTrack(1));
    QCOMPARE(table->model()->rowCount(), 2);
    QVERIFY(rec.undo());
    QCOMPARE(table->model()->rowCount(), 1);
    QVERIFY(rec.redo());
    QCOMPARE(table->model()->rowCount(), 2);
    QVERIFY(!rec.addTrack(3));

    // Snapshot restores cannot erase samples while callbacks are recording.
    QSignalSpy errors(&rec, &AudacityIntegration::errorOccurred);
    QVERIFY(rec.startRecording());
    const auto input = makeSineStereo(48000, 0.02, 440);
    std::vector<float> output(input.size());
    rec.processAudio(input.data(), 2, output.data(), 2, static_cast<int>(input.size() / 2), 48000);
    const auto recorded = rec.getWaveformData(0, 0, 100);
    QVERIFY(!recorded.isEmpty());
    QVERIFY(!rec.undo());
    QVERIFY(!rec.redo());
    QVERIFY(!rec.removeTrack(0));
    QVERIFY(!rec.addTrack());
    QVERIFY(!rec.applyEffect(0, "Amplify"));
    rec.deleteSelection();
    rec.paste();
    QVERIFY(errors.size() >= 7);
    QCOMPARE(rec.getWaveformData(0, 0, 100), recorded);
    QVERIFY(rec.isRecording());
    rec.stopRecording();
    QVERIFY(rec.undo());
    QVERIFY(rec.getWaveformData(0, 0, 100).isEmpty());
    rec.shutdown();
}

void SoundcoreTests::testRecordingEffectValidation()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString wav = dir.filePath("source.wav");
    QVERIFY(AudioEncoder::encodeBuffer(wav, "WAV", makeSineStereo(48000, 0.1, 330), 48000, 2, 16));
    AudacityIntegration rec;
    QVERIFY(rec.initialize());
    QVERIFY(rec.importAudio(0, wav));
    QVERIFY(rec.applyEffect(0, "Amplify", {{"gain", 0.5}}));
    QVERIFY(rec.undo());
    QVERIFY(rec.canRedo());
    const QString project = dir.filePath("safe.sceproj");
    QVERIFY(rec.saveProject(project));
    const auto original = rec.getWaveformData(0, 0, 10000);
    const bool canUndo = rec.canUndo();
    QVERIFY(!rec.isProjectModified());
    QSignalSpy errors(&rec, &AudacityIntegration::errorOccurred);
    connect(&rec, &AudacityIntegration::errorOccurred, &rec, [&](const QString&) {
        // Direct listeners must be able to inspect the project on any failure.
        (void)rec.trackCount();
    });
    struct Invalid { QString effect; QMap<QString, QVariant> params; };
    const std::vector<Invalid> cases = {
        {"Normalize", {{"target", std::numeric_limits<double>::quiet_NaN()}}},
        {"Amplify", {{"gain", std::numeric_limits<double>::infinity()}}},
        {"Amplify", {{"gain", "not a number"}}},
        {"Low Pass Filter", {{"frequency", -1.0}}},
        {"High Pass Filter", {{"frequency", std::numeric_limits<double>::max()}}},
        {"Delay", {{"delaySec", -0.1}}},
        {"Delay", {{"delaySec", std::numeric_limits<double>::max()}}},
        {"Delay", {{"feedback", 1.0}}},
        {"Reverb", {{"mix", 1.1}}},
        {"Compressor", {{"threshold", -0.1}}},
        {"Compressor", {{"ratio", 0.0}}},
        {"Distortion", {{"drive", std::numeric_limits<double>::quiet_NaN()}}},
        {"Bitcrusher", {{"bits", 1000.0}}},
        {"Noise Reduction", {{"threshold", std::numeric_limits<double>::infinity()}}}
    };
    rec.setSelection(0, 0.25, 0.75);
    for (const auto& invalid : cases) {
        QVERIFY(!rec.applyEffect(0, invalid.effect, invalid.params));
        QVERIFY(!rec.applyEffectToSelection(invalid.effect, invalid.params));
        QCOMPARE(rec.getWaveformData(0, 0, 10000), original);
        QCOMPARE(rec.canUndo(), canUndo);
        QVERIFY(rec.canRedo());
        QVERIFY(!rec.isProjectModified());
    }
    QCOMPARE(errors.size(), static_cast<qsizetype>(cases.size() * 2));
    QVERIFY(rec.applyEffectToSelection("Amplify", {{"gain", 0.5}}));
    QVERIFY(rec.isProjectModified());
    QVERIFY(rec.undo());
    QCOMPARE(rec.getWaveformData(0, 0, 10000), original);

    // A valid project can contain extreme finite floats. A feedback effect
    // that overflows internally must not commit a NaN or change history.
    const QString extreme = dir.filePath("extreme.sceproj");
    QVERIFY(QFile::copy(project, extreme));
    {
        QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", "effect_extreme");
        db.setDatabaseName(extreme);
        QVERIFY(db.open());
        std::vector<float> huge(16, std::numeric_limits<float>::max());
        QSqlQuery query(db);
        query.prepare("UPDATE tracks SET audio_blob = ?");
        query.addBindValue(QByteArray(reinterpret_cast<const char*>(huge.data()),
                                      static_cast<qsizetype>(huge.size() * sizeof(float))));
        QVERIFY(query.exec());
    }
    QSqlDatabase::removeDatabase("effect_extreme");
    QVERIFY(rec.openProject(extreme));
    const auto originalExtreme = rec.getWaveformData(0, 0, 8);
    QVERIFY(!originalExtreme.isEmpty());
    QVERIFY(!rec.canUndo());
    QVERIFY(!rec.isProjectModified());
    QVERIFY(!rec.applyEffect(0, "Delay", {{"delaySec", 1.0 / 48000.0}, {"feedback", 0.99}, {"mix", 0.0}}));
    QVERIFY(errors.last()[0].toString().contains("invalid audio"));
    QCOMPARE(rec.getWaveformData(0, 0, 8), originalExtreme);
    QVERIFY(!rec.canUndo());
    QVERIFY(!rec.isProjectModified());
    rec.shutdown();
}

void SoundcoreTests::testRecordingModeAndProjectUi()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    MainWindow window;
    auto* status = window.findChild<QLabel*>("applicationStatus");
    QVERIFY(status);
    AudioEngine::instance().xrunOccurred();
    QVERIFY(status->text().contains("overrun or underrun"));
    AudioEngine::instance().errorOccurred("audio test error");
    QVERIFY(status->text().contains("audio test error"));
    // Applying the real dialog while MainWindow listens must not deadlock on
    // direct audioSettingsChanged handlers that immediately read settings.
    SettingsDialog settingsDialog(nullptr, &window);
    QVERIFY(QMetaObject::invokeMethod(&settingsDialog, "onApply"));
    auto* rec = window.findChild<AudacityIntegration*>();
    auto* dj = window.findChild<MixxxIntegration*>();
    auto* widget = window.findChild<RecordModeWidget*>();
    QVERIFY(rec);
    QVERIFY(dj);
    QVERIFY(widget);
    // Switching modes must not leave DJ decks or mix recording silently active.
    QVERIFY(QMetaObject::invokeMethod(&window, "onModeChanged", Q_ARG(int, 0)));
    const QString djTrack = dir.filePath("dj-track.wav");
    const QString djMix = dir.filePath("dj-mix.wav");
    QVERIFY(AudioEncoder::encodeBuffer(djTrack, "WAV", makeSineStereo(48000, 0.1, 220), 48000, 2, 16));
    QVERIFY(dj->loadTrack(1, djTrack));
    dj->play(1);
    QVERIFY(dj->startRecording(djMix));
    std::vector<float> djBlock(256 * 2);
    dj->renderFrames(djBlock.data(), 256, 2, AudioEngine::instance().sampleRate());
    AudioEngine::instance().setMode(AudioEngine::Mode::Recording);
    auto* modeCombo = window.findChild<QComboBox*>("applicationMode");
    QVERIFY(modeCombo);
    QCOMPARE(modeCombo->currentIndex(), 1);
    QVERIFY(!dj->isPlaying(1));
    QVERIFY(!dj->isRecording());
    QVERIFY(status->text().contains("DJ playback paused and mix recording stopped"));
    QVERIFY(status->text().contains("mode changed"));
    QVERIFY(AudioDecoder::decodeFile(djMix, 48000, 2).valid);
    // Even a same-mode UI refresh must not erase a finalization error.
    AudioEngine::instance().setMode(AudioEngine::Mode::DJ);
    QVERIFY(dj->startRecording(dir.filePath("mode-error.wav")));
    auto failOnStop = connect(dj, &MixxxIntegration::recordingStopped, dj, [&]() {
        emit dj->errorOccurred("simulated mix finalization failure");
    });
    QVERIFY(QMetaObject::invokeMethod(&window, "onModeChanged", Q_ARG(int, 1)));
    QVERIFY(status->text().contains("simulated mix finalization failure"));
    QObject::disconnect(failOnStop);
    QVERIFY(QMetaObject::invokeMethod(&window, "onModeChanged", Q_ARG(int, 1)));
    QVERIFY(status->text().contains("simulated mix finalization failure"));
    QVERIFY(rec->createProject(48000, 2));
    rec->setTrackName(0, "Keep This Track");
    auto input = makeSineStereo(48000, 0.05, 330.0);
    std::vector<float> out(input.size());
    QVERIFY(rec->startRecording());
    rec->processAudio(input.data(), 2, out.data(), 2, static_cast<int>(input.size() / 2), 48000);
    QVERIFY(rec->isRecording());
    const auto original = rec->getWaveformData(0, 0, 200);
    QVERIFY(!original.isEmpty());
    // Switching modes pauses capture without rewinding the recording playhead.
    rec->setPosition(0.5);
    const double positionBeforeSwitch = rec->position();
    QVERIFY(positionBeforeSwitch > 0.0);
    AudioEngine::instance().setMode(AudioEngine::Mode::DJ);
    QCOMPARE(modeCombo->currentIndex(), 0);
    QVERIFY(!rec->isRecording());
    QVERIFY(status->text().contains("Recording paused because the mode changed"));
    QCOMPARE(rec->position(), positionBeforeSwitch);
    AudioEngine::instance().setMode(AudioEngine::Mode::Recording);
    QCOMPARE(modeCombo->currentIndex(), 1);
    // The shared toolbar must target the newly selected recording transport.
    QVERIFY(rec->startRecording());
    auto* pauseAction = window.findChild<QAction*>("toolbarPause");
    QVERIFY(pauseAction);
    pauseAction->trigger();
    QVERIFY(!rec->isRecording());
    QVERIFY(!rec->isPlaying());
    QCOMPARE(rec->trackCount(), 1);
    QCOMPARE(rec->trackName(0), QString("Keep This Track"));
    QCOMPARE(rec->getWaveformData(0, 0, 200), original);
    // A reentrant request must not leave the toolbar and engine on different modes.
    auto reentrant = connect(&AudioEngine::instance(), &AudioEngine::modeChanged, &window,
        [&](AudioEngine::Mode mode) {
            if (mode == AudioEngine::Mode::DJ)
                AudioEngine::instance().setMode(AudioEngine::Mode::Recording);
        });
    QVERIFY(QMetaObject::invokeMethod(&window, "onModeChanged", Q_ARG(int, 0)));
    QCOMPARE(AudioEngine::instance().getMode(), AudioEngine::Mode::Recording);
    QCOMPARE(modeCombo->currentIndex(), 1);
    QObject::disconnect(reentrant);
    rec->setupMixcastRecording();
    QCOMPARE(rec->trackCount(), 1);
    QCOMPARE(rec->getWaveformData(0, 0, 200), original);

    rec->setTrackMute(0, true);
    rec->setTrackArmed(0, false);
    rec->setTrackVolume(0, 0.5f);
    const QString path = dir.filePath("session.sceproj");
    QVERIFY(rec->saveProject(path));
    QVERIFY(rec->createProject(48000, 2));
    QVERIFY(rec->startRecording());
    // Opening replaces the active recording only after validation and stops it.
    QVERIFY(rec->openProject(path));
    QVERIFY(!rec->isRecording());
    QCOMPARE(rec->trackName(0), QString("Keep This Track"));
    QVERIFY(rec->isTrackMuted(0));
    QVERIFY(!rec->isTrackArmed(0));
    QVERIFY(std::abs(rec->trackVolume(0) - 0.5f) < 1e-5f);
    auto* table = widget->findChild<QTableView*>();
    QVERIFY(table);
    QCOMPARE(table->model()->rowCount(), 1);
    QCOMPARE(table->model()->index(0, 0).data().toString(), QString("Keep This Track"));
    QCOMPARE(table->model()->index(0, 2).data().toString(), QString("Ready"));
    auto* headers = widget->findChild<TrackHeaderWidget*>();
    QVERIFY(headers);
    const auto buttons = headers->findChildren<QPushButton*>();
    bool muteChecked = false;
    bool armChecked = true;
    for (auto* button : buttons) {
        if (button->text() == "M") muteChecked = button->isChecked();
        if (button->text() == QString::fromUtf8("●")) armChecked = button->isChecked();
    }
    QVERIFY(muteChecked);
    QVERIFY(!armChecked);

    // Closing the main window must use the same save/discard/cancel guard.
    rec->setTrackName(0, "Unsaved rename");
    bool closePromptSeen = false;
    QTimer::singleShot(0, &window, [&]() {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (box && box->button(QMessageBox::Cancel)) {
            closePromptSeen = true;
            box->button(QMessageBox::Cancel)->click();
        }
    });
    QCloseEvent cancelledClose;
    QApplication::sendEvent(&window, &cancelledClose);
    QVERIFY(closePromptSeen);
    QVERIFY(!cancelledClose.isAccepted());
    QVERIFY(rec->isProjectModified());
    closePromptSeen = false;
    QTimer::singleShot(0, &window, [&]() {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (box && box->button(QMessageBox::Discard)) {
            closePromptSeen = true;
            box->button(QMessageBox::Discard)->click();
        }
    });
    QCloseEvent discardClose;
    QApplication::sendEvent(&window, &discardClose);
    QVERIFY(closePromptSeen);
    QVERIFY(discardClose.isAccepted());
}

void SoundcoreTests::testDjMixOutputProtection()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString track = dir.filePath("track.wav");
    QVERIFY(AudioEncoder::encodeBuffer(track, "WAV", makeSineStereo(48000, 0.1, 440), 48000, 2, 16));
    QFile source(track);
    QVERIFY(source.open(QIODevice::ReadOnly));
    const QByteArray sourceBytes = source.readAll();
    source.close();
    MixxxIntegration dj;
    QVERIFY(dj.initialize());
    QVERIFY(dj.loadTrack(3, track));
    dj.play(3);
    QSignalSpy errors(&dj, &MixxxIntegration::errorOccurred);
    connect(&dj, &MixxxIntegration::errorOccurred, &dj, [&](const QString&) {
        // Error delivery is outside the deck mutex.
        QCOMPARE(dj.trackPath(3), track);
    });
    QVERIFY(!dj.startRecording(track));
    QVERIFY(dj.isPlaying(3));
    QVERIFY(!dj.isRecording());
    QVERIFY(errors.last()[0].toString().contains("loaded deck"));
    const QString symlink = dir.filePath("deck-symlink.wav");
    if (QFile::link(track, symlink)) {
        QVERIFY(!dj.startRecording(symlink));
        QVERIFY(errors.last()[0].toString().contains("loaded deck"));
    }
    const QString hardlink = dir.filePath("deck-hardlink.wav");
    std::error_code ec;
    std::filesystem::create_hard_link(std::filesystem::path(QFile::encodeName(track).constData()),
                                      std::filesystem::path(QFile::encodeName(hardlink).constData()), ec);
    if (!ec) {
        QVERIFY(!dj.startRecording(hardlink));
        QVERIFY(errors.last()[0].toString().contains("loaded deck"));
    }
    QVERIFY(source.open(QIODevice::ReadOnly));
    QCOMPARE(source.readAll(), sourceBytes);
    source.close();
    QVERIFY(dj.startRecording(dir.filePath("mix.wav")));
    std::vector<float> out(512 * 2, 0.0f);
    dj.renderFrames(out.data(), 512, 2, AudioEngine::instance().sampleRate());
    QVERIFY(dj.stopRecording());
    QVERIFY(AudioDecoder::decodeFile(dir.filePath("mix.wav"), 48000, 2).valid);
    dj.shutdown();

    // MainWindow supplies and updates the separate recording project's path.
    MainWindow window;
    auto* project = window.findChild<AudacityIntegration*>();
    auto* mix = window.findChild<MixxxIntegration*>();
    auto* status = window.findChild<QLabel*>("applicationStatus");
    QVERIFY(project && mix && status);
    const QString projectPath = dir.filePath("project.wav");
    QVERIFY(project->createProject(48000, 2));
    QVERIFY(project->saveProject(projectPath));
    QFile projectFile(projectPath);
    QVERIFY(projectFile.open(QIODevice::ReadOnly));
    const QByteArray projectBytes = projectFile.readAll();
    projectFile.close();
    QVERIFY(!mix->startRecording(projectPath));
    QVERIFY(status->text().contains("current project"));
    const QString projectLink = dir.filePath("project-link.wav");
    if (QFile::link(projectPath, projectLink)) {
        QVERIFY(!mix->startRecording(projectLink));
        QVERIFY(status->text().contains("current project"));
    }
    QVERIFY(projectFile.open(QIODevice::ReadOnly));
    QCOMPARE(projectFile.readAll(), projectBytes);
    projectFile.close();
    const QString newProject = dir.filePath("second-project.wav");
    QVERIFY(project->saveProject(newProject));
    QVERIFY(!mix->startRecording(newProject));
    QVERIFY(project->openProject(projectPath));
    QVERIFY(!mix->startRecording(projectPath));
}

void SoundcoreTests::testDjRecordingCloseGuard()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    MainWindow window;
    auto* dj = window.findChild<MixxxIntegration*>();
    auto* rec = window.findChild<AudacityIntegration*>();
    auto* status = window.findChild<QLabel*>("applicationStatus");
    QVERIFY(dj && rec && status);
    AudioEngine::instance().setMode(AudioEngine::Mode::DJ);
    QVERIFY(rec->createProject(48000, 2));
    QVERIFY(rec->saveProject(dir.filePath("session.sceproj")));
    const QString mix = dir.filePath("exit-mix.wav");
    QVERIFY(dj->startRecording(mix));
    std::vector<float> output(512 * 2, 0.0f);
    dj->renderFrames(output.data(), 512, 2, AudioEngine::instance().sampleRate());

    // The first confirmation can be declined without stopping the recording.
    bool sawMixPrompt = false;
    QTimer::singleShot(0, &window, [&]() {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (box && box->text().contains("DJ mix recording") && box->button(QMessageBox::No)) {
            sawMixPrompt = true;
            box->button(QMessageBox::No)->click();
        }
    });
    QCloseEvent declined;
    QApplication::sendEvent(&window, &declined);
    QVERIFY(sawMixPrompt);
    QVERIFY(!declined.isAccepted());
    QVERIFY(dj->isRecording());

    // Accepting the DJ prompt but cancelling the project prompt must also
    // leave the mix recording active.
    rec->setTrackName(0, "Unsaved");
    int mixPrompts = 0, projectPrompts = 0;
    bool discard = false;
    QTimer answer;
    answer.setInterval(1);
    connect(&answer, &QTimer::timeout, &window, [&]() {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (!box) return;
        if (box->text().contains("DJ mix recording") && box->button(QMessageBox::Yes)) {
            ++mixPrompts;
            box->button(QMessageBox::Yes)->click();
        } else if (box->button(QMessageBox::Cancel) && box->button(QMessageBox::Discard)) {
            ++projectPrompts;
            box->button(discard ? QMessageBox::Discard : QMessageBox::Cancel)->click();
        }
    });
    answer.start();
    QCloseEvent cancelled;
    QApplication::sendEvent(&window, &cancelled);
    QVERIFY(!cancelled.isAccepted());
    QCOMPARE(mixPrompts, 1);
    QCOMPARE(projectPrompts, 1);
    QVERIFY(dj->isRecording());

    discard = true;
    QCloseEvent accepted;
    QApplication::sendEvent(&window, &accepted);
    answer.stop();
    QVERIFY(accepted.isAccepted());
    QCOMPARE(mixPrompts, 2);
    QCOMPARE(projectPrompts, 2);
    QVERIFY(!dj->isRecording());
    QVERIFY(AudioDecoder::decodeFile(mix, 48000, 2).valid);

    // Callback failures are retained even before the queued notification runs.
    QVERIFY(rec->saveProject(dir.filePath("session.sceproj")));
    QVERIFY(dj->startRecording(dir.filePath("failure.wav")));
    dj->renderFrames(output.data(), 512, 2, AudioEngine::instance().sampleRate() + 1234.0);
    QVERIFY(!dj->isRecording());
    bool sawFailure = false;
    QTimer::singleShot(0, &window, [&]() {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (box && box->windowTitle().contains("DJ mix recording failed")) {
            sawFailure = true;
            box->accept();
        }
    });
    QCloseEvent failedClose;
    QApplication::sendEvent(&window, &failedClose);
    QVERIFY(sawFailure);
    QVERIFY(!failedClose.isAccepted());
    QVERIFY(status->text().contains("sample rate"));
    QCoreApplication::processEvents();

#ifdef Q_OS_LINUX
    // Exercise an actual finalization failure if the platform permits opening
    // /dev/full: buffered WAV output fails when flushed/closed.
    if (QFileInfo::exists("/dev/full") && dj->startRecording("/dev/full")) {
        int prompts = 0, warnings = 0;
        QTimer errors;
        errors.setInterval(1);
        connect(&errors, &QTimer::timeout, &window, [&]() {
            auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if (!box) return;
            if (box->windowTitle() == "Confirm Exit") {
                ++prompts;
                box->button(QMessageBox::Yes)->click();
            } else if (box->windowTitle().contains("DJ mix recording failed")) {
                ++warnings;
                box->accept();
            }
        });
        errors.start();
        QCloseEvent failedFinalization;
        QApplication::sendEvent(&window, &failedFinalization);
        errors.stop();
        QCOMPARE(prompts, 1);
        QCOMPARE(warnings, 1);
        QVERIFY(!failedFinalization.isAccepted());
        QVERIFY(!dj->isRecording());
        QVERIFY(status->text().contains("DJ mix recording failed"));
    }
#endif
}

void SoundcoreTests::testRecordingCloseCancellation()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    MainWindow window;
    auto* rec = window.findChild<AudacityIntegration*>();
    auto* dj = window.findChild<MixxxIntegration*>();
    auto* widget = window.findChild<RecordModeWidget*>();
    QVERIFY(rec && dj && widget);
    QVERIFY(rec->createProject(48000, 2));
    QVERIFY(rec->startRecording());
    auto input = makeSineStereo(48000, 0.05, 330);
    std::vector<float> output(input.size());
    rec->processAudio(input.data(), 2, output.data(), 2, static_cast<int>(input.size() / 2), 48000);
    const auto captured = rec->getWaveformData(0, 0, 200);
    QVERIFY(!captured.isEmpty());

    // Dismissing the initial confirmation must not imply consent to stop.
    bool sawInitial = false;
    QTimer::singleShot(0, &window, [&]() {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (box && box->text().startsWith("Recording is currently")) {
            sawInitial = true;
            box->reject();
        }
    });
    QCloseEvent dismissed;
    QApplication::sendEvent(&window, &dismissed);
    QVERIFY(sawInitial);
    QVERIFY(!dismissed.isAccepted());
    QVERIFY(rec->isRecording());

    // Even after agreeing to stop capture, declining the DJ prompt leaves it
    // running. This also tests the unusual case where both engines are active.
    QVERIFY(dj->startRecording(dir.filePath("both.wav")));
    int recPrompts = 0, djPrompts = 0, projectPrompts = 0;
    bool declineDj = true;
    bool discard = false;
    QTimer answer;
    answer.setInterval(1);
    connect(&answer, &QTimer::timeout, &window, [&]() {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (!box) return;
        if (box->text().startsWith("Recording is currently")) {
            ++recPrompts;
            box->button(QMessageBox::Yes)->click();
        } else if (box->text().startsWith("DJ mix recording")) {
            ++djPrompts;
            box->button(declineDj ? QMessageBox::No : QMessageBox::Yes)->click();
        } else if (box->button(QMessageBox::Discard) && box->button(QMessageBox::Cancel)) {
            ++projectPrompts;
            box->button(discard ? QMessageBox::Discard : QMessageBox::Cancel)->click();
        }
    });
    answer.start();
    QCloseEvent declinedDj;
    QApplication::sendEvent(&window, &declinedDj);
    QVERIFY(!declinedDj.isAccepted());
    QCOMPARE(recPrompts, 1);
    QCOMPARE(djPrompts, 1);
    QVERIFY(rec->isRecording());
    QVERIFY(dj->isRecording());

    declineDj = false;
    QCloseEvent cancelledProject;
    QApplication::sendEvent(&window, &cancelledProject);
    QVERIFY(!cancelledProject.isAccepted());
    QCOMPARE(projectPrompts, 1);
    QVERIFY(rec->isRecording());
    QVERIFY(dj->isRecording());
    answer.stop();
    QVERIFY(dj->stopRecording());

    // An unnamed project can cancel Save As without losing active capture.
    const bool nativeDisabled = QApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, true);
    bool sawSave = false, sawFileDialog = false;
    QTimer saveAnswer;
    saveAnswer.setInterval(1);
    connect(&saveAnswer, &QTimer::timeout, &window, [&]() {
        QWidget* modal = QApplication::activeModalWidget();
        if (auto* file = qobject_cast<QFileDialog*>(modal)) {
            sawFileDialog = true;
            file->reject();
        } else if (auto* box = qobject_cast<QMessageBox*>(modal)) {
            if (box->button(QMessageBox::Save)) {
                sawSave = true;
                box->button(QMessageBox::Save)->click();
            }
        }
    });
    saveAnswer.start();
    const bool confirmed = widget->confirmProjectChange();
    saveAnswer.stop();
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, nativeDisabled);
    QVERIFY(sawSave);
    QVERIFY(sawFileDialog);
    QVERIFY(!confirmed);
    QVERIFY(rec->isRecording());
    QCOMPARE(rec->getWaveformData(0, 0, 200), captured);

    discard = true;
    answer.start();
    QCloseEvent accepted;
    QApplication::sendEvent(&window, &accepted);
    answer.stop();
    QVERIFY(accepted.isAccepted());
    QVERIFY(!rec->isRecording());
}

void SoundcoreTests::testEmptyRecordingProjectSafety()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    AudacityIntegration rec;
    QVERIFY(rec.initialize());
    QVERIFY(rec.createProject(48000, 2));

    // A direct error handler may inspect the project; exporting an empty
    // session must not emit while holding the same mutex.
    int errors = 0;
    connect(&rec, &AudacityIntegration::errorOccurred, &rec, [&](const QString& message) {
        ++errors;
        QVERIFY(message.contains("Nothing to export"));
        QCOMPARE(rec.trackCount(), 1);
        QCOMPARE(rec.trackName(0), QString("Track 1"));
    });
    QVERIFY(!rec.exportAudio(dir.filePath("empty.wav"), "WAV"));
    QCOMPARE(errors, 1);
    QVERIFY(!QFileInfo::exists(dir.filePath("empty.wav")));

    // Empty audio is not the same as an untouched project. Mixcast setup must
    // preserve unsaved names, routing, mixer values and undo history.
    rec.setTrackName(0, "Custom input");
    rec.setTrackInputChannel(0, 7);
    rec.setTrackVolume(0, 0.5f);
    QVERIFY(rec.addTrack());
    QVERIFY(rec.canUndo());
    QVERIFY(rec.isProjectModified());
    rec.setupMixcastRecording();
    QCOMPARE(rec.trackCount(), 2);
    QCOMPARE(rec.trackName(0), QString("Custom input"));
    QCOMPARE(rec.trackInputChannel(0), 7);
    QCOMPARE(rec.trackVolume(0), 0.5f);
    QVERIFY(rec.canUndo());
    QVERIFY(rec.isProjectModified());

    // A genuinely new session still receives the standard Mixcast tracks.
    QVERIFY(rec.createProject(48000, 2));
    rec.setupMixcastRecording();
    QCOMPARE(rec.trackCount(), 14);
    QVERIFY(!rec.isProjectModified());
    rec.shutdown();
}

void SoundcoreTests::testExportProtectsProjectFile()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    AudacityIntegration rec;
    QVERIFY(rec.initialize());
    QVERIFY(rec.createProject(48000, 2));
    QVERIFY(rec.startRecording());
    auto input = makeSineStereo(48000, 0.05, 330);
    std::vector<float> output(input.size());
    rec.processAudio(input.data(), 2, output.data(), 2, static_cast<int>(input.size() / 2), 48000);
    rec.stopRecording();
    const QString project = dir.filePath("session.sceproj");
    QVERIFY(rec.saveProject(project));
    QFile file(project);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QByteArray before = file.readAll();
    file.close();
    QSignalSpy errors(&rec, &AudacityIntegration::errorOccurred);
    QVERIFY(!rec.exportAudio(project, "WAV"));
    QCOMPARE(errors.size(), 1);
    QVERIFY(errors.last()[0].toString().contains("current project"));

    const QString symbolic = dir.filePath("link.wav");
    if (QFile::link(project, symbolic)) {
        QVERIFY(!rec.exportAudio(symbolic, "WAV"));
        QVERIFY(errors.last()[0].toString().contains("current project"));
    }
    const QString hard = dir.filePath("hardlink.wav");
    std::error_code ec;
    std::filesystem::create_hard_link(std::filesystem::path(QFile::encodeName(project).constData()),
                                      std::filesystem::path(QFile::encodeName(hard).constData()), ec);
    if (!ec) {
        QVERIFY(!rec.exportAudio(hard, "WAV"));
        QVERIFY(errors.last()[0].toString().contains("current project"));
    }
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), before);
    file.close();
    AudacityIntegration loaded;
    QVERIFY(loaded.initialize());
    QVERIFY(loaded.openProject(project));
    QVERIFY(loaded.duration() > 0.0);
    QVERIFY(rec.exportAudio(dir.filePath("mix.wav"), "WAV"));
    loaded.shutdown();
    rec.shutdown();
}

void SoundcoreTests::testRecordingExportSampleRate()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    AudacityIntegration rec;
    QVERIFY(rec.initialize());
    QVERIFY(rec.createProject(48000, 2));
    QVERIFY(rec.startRecording());
    auto input = makeSineStereo(48000, 0.5, 440.0, 0.4f);
    std::vector<float> output(input.size());
    rec.processAudio(input.data(), 2, output.data(), 2, static_cast<int>(input.size() / 2), 48000);
    rec.stopRecording();

    const QString path = dir.filePath("resampled.wav");
    QVERIFY(rec.exportAudio(path, "WAV", 24000, 16));
    auto decoded = AudioDecoder::decodeFile(path, 24000, 2);
    QVERIFY2(decoded.valid, qPrintable(decoded.error));
    QCOMPARE(decoded.sampleRate, 24000);
    QVERIFY(std::abs(decoded.durationSeconds - 0.5) < 0.01);
    const size_t frames = decoded.samples.size() / 2;
    int crossings = 0;
    for (size_t i = 1; i < frames; ++i)
        if (decoded.samples[(i - 1) * 2] <= 0 && decoded.samples[i * 2] > 0) ++crossings;
    const double frequency = crossings * 24000.0 / frames;
    QVERIFY(std::abs(frequency - 440.0) < 5.0);
    rec.shutdown();
}

void SoundcoreTests::testMalformedProjectAndImportSafety()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto tone = makeSineStereo(48000, 0.1, 330.0);
    const QString wav = dir.filePath("tone.wav");
    QVERIFY(AudioEncoder::encodeBuffer(wav, "WAV", tone, 48000, 2, 16));
    for (const auto& params : {std::pair<int, int>{0, 2}, {48000, 0}, {-1, 2}, {48000, 257}}) {
        const auto decoded = AudioDecoder::decodeFile(wav, params.first, params.second);
        QVERIFY(!decoded.valid);
        QVERIFY(!decoded.error.isEmpty());
    }

    AudacityIntegration rec;
    QVERIFY(rec.initialize());
    QVERIFY(rec.importAudio(0, wav));
    const auto original = rec.getWaveformData(0, 0, 256);
    const QString valid = dir.filePath("valid.sceproj");
    QVERIFY(rec.saveProject(valid));
    QVERIFY(!rec.isProjectModified());
    const bool hadUndo = rec.canUndo();
    for (double position : {std::numeric_limits<double>::quiet_NaN(),
                            std::numeric_limits<double>::infinity(),
                            std::numeric_limits<double>::max()}) {
        QVERIFY(!rec.importAudio(0, wav, position));
        QCOMPARE(rec.getWaveformData(0, 0, 256), original);
        QVERIFY(!rec.isProjectModified());
        QCOMPARE(rec.canUndo(), hadUndo);
    }

    // Input monitoring must never silently fall back to another input channel.
    QVERIFY(rec.addTrack(2));
    rec.setTrackArmed(0, false);
    rec.setTrackMonitor(0, 0);
    rec.setTrackMonitor(1, 0);
    rec.setTrackInputChannel(1, 1); // Stereo pair exceeds the two-channel device.
    std::vector<float> input(256 * 2, 0.7f), withoutMonitor(256 * 2), withMonitor(256 * 2);
    rec.setPosition(0);
    rec.play();
    rec.processAudio(input.data(), 2, withoutMonitor.data(), 2, 256, 48000);
    rec.setPosition(0);
    rec.setTrackMonitor(1, 2);
    rec.processAudio(input.data(), 2, withMonitor.data(), 2, 256, 48000);
    QCOMPARE(withMonitor, withoutMonitor);
    rec.stop();

    // Invalid projects are rejected without replacing or stopping a session.
    const QStringList alterations = {
        "UPDATE tracks SET input_channel = -1",
        "UPDATE tracks SET input_channel = 2147483648",
        "UPDATE tracks SET channel_count = 3",
        "UPDATE tracks SET gain = 3.0",
        "UPDATE tracks SET pan = 2.0",
        "UPDATE tracks SET monitor_mode = 4",
        "UPDATE tracks SET armed = 2",
        "UPDATE tracks SET project_id = 2",
        "UPDATE tracks SET sequence_id = -1",
        "UPDATE tracks SET audio_blob = x'000000'",
        "UPDATE project SET sample_rate = 0",
        "UPDATE project SET sample_rate = 48000.5",
        "UPDATE project SET channels = 257",
        "INSERT INTO tracks (project_id, name, channel_count, input_channel, muted, solo, gain, pan, monitor_mode, armed, sequence_id, audio_blob) SELECT project_id, name, channel_count, input_channel, muted, solo, gain, pan, monitor_mode, armed, sequence_id, audio_blob FROM tracks"
    };
    rec.setTrackArmed(0, true);
    QVERIFY(rec.startRecording());
    const QString current = rec.currentProjectPath();
    for (int i = 0; i < alterations.size(); ++i) {
        const QString bad = dir.filePath(QString("bad%1.sceproj").arg(i));
        QVERIFY(QFile::copy(valid, bad));
        const QString conn = QString("malformed%1").arg(i);
        {
            QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", conn);
            db.setDatabaseName(bad);
            QVERIFY(db.open());
            QSqlQuery query(db);
            QVERIFY2(query.exec(alterations[i]), qPrintable(query.lastError().text()));
        }
        QSqlDatabase::removeDatabase(conn);
        QVERIFY(!rec.openProject(bad));
        QVERIFY(rec.isRecording());
        QCOMPARE(rec.currentProjectPath(), current);
        QCOMPARE(rec.getWaveformData(0, 0, 256), original);
    }
    const QString nanProject = dir.filePath("nonfinite.sceproj");
    QVERIFY(QFile::copy(valid, nanProject));
    {
        QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", "nonfinite_test");
        db.setDatabaseName(nanProject);
        QVERIFY(db.open());
        float samples[] = {std::numeric_limits<float>::quiet_NaN(), 0.0f};
        QSqlQuery query(db);
        query.prepare("UPDATE tracks SET audio_blob = ?");
        query.addBindValue(QByteArray(reinterpret_cast<const char*>(samples), sizeof(samples)));
        QVERIFY(query.exec());
    }
    QSqlDatabase::removeDatabase("nonfinite_test");
    QVERIFY(!rec.openProject(nanProject));
    QVERIFY(rec.isRecording());
    QCOMPARE(rec.getWaveformData(0, 0, 256), original);
    QVERIFY(!rec.createProject(1000000, 2));
    QVERIFY(rec.isRecording());
    rec.stopRecording();

    // INT_MAX used to overflow when validating the second stereo channel.
    rec.setTrackArmed(0, false);
    rec.setTrackArmed(1, true);
    rec.setTrackInputChannel(1, std::numeric_limits<int>::max());
    QSignalSpy errors(&rec, &AudacityIntegration::errorOccurred);
    QVERIFY(rec.startRecording());
    rec.processAudio(input.data(), 2, withMonitor.data(), 2, 256, 48000);
    QVERIFY(!rec.isRecording());
    QTRY_COMPARE(errors.size(), 1);
    QVERIFY(errors[0][0].toString().contains("unavailable input"));

    // Non-finite device samples must not poison the mix or saved project.
    QVERIFY(rec.createProject(48000, 2));
    input[0] = std::numeric_limits<float>::quiet_NaN();
    input[1] = std::numeric_limits<float>::infinity();
    std::fill(withMonitor.begin(), withMonitor.end(), 0.0f);
    rec.setTrackVolume(0, std::numeric_limits<float>::quiet_NaN());
    rec.setTrackPan(0, std::numeric_limits<float>::infinity());
    rec.setMasterVolume(std::numeric_limits<float>::quiet_NaN());
    QCOMPARE(rec.trackVolume(0), 1.0f);
    QCOMPARE(rec.trackPan(0), 0.0f);
    QVERIFY(rec.startRecording());
    rec.processAudio(input.data(), 2, withMonitor.data(), 2, 256, 48000);
    rec.stopRecording();
    const auto sanitized = rec.getWaveformData(0, 0, 1);
    QCOMPARE(sanitized.size(), 2);
    QCOMPARE(sanitized[0], 0.0f);
    QCOMPARE(sanitized[1], 0.0f);
    QVERIFY(std::all_of(withMonitor.cbegin(), withMonitor.cend(), [](float v) { return std::isfinite(v); }));
    const QString safeProject = dir.filePath("sanitized.sceproj");
    QVERIFY(rec.saveProject(safeProject));
    QVERIFY(rec.openProject(safeProject));
    rec.shutdown();
}

void SoundcoreTests::testProjectSafety()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString project = dir.filePath("session.sceproj");
    const QString foreign = dir.filePath("audacity.aup3");
    AudacityIntegration rec;
    QVERIFY(rec.initialize());
    rec.setTrackName(0, "Original");
    QVERIFY(rec.saveProject(project));

    // Force an error after the first new track is inserted. The transaction
    // must roll back both DELETEs and all earlier INSERTs.
    {
        QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", "project_safety");
        db.setDatabaseName(project);
        QVERIFY(db.open());
        QSqlQuery q(db);
        QVERIFY(q.exec("CREATE TRIGGER fail_second BEFORE INSERT ON tracks WHEN NEW.sequence_id = 1 BEGIN SELECT RAISE(ABORT, 'forced failure'); END"));
    }
    QSqlDatabase::removeDatabase("project_safety");
    rec.setTrackName(0, "Changed");
    QVERIFY(rec.addTrack());
    QVERIFY(!rec.saveProject());
    QCOMPARE(rec.currentProjectPath(), project);
    AudacityIntegration loaded;
    QVERIFY(loaded.initialize());
    QVERIFY(loaded.openProject(project));
    QCOMPARE(loaded.trackCount(), 1);
    QCOMPARE(loaded.trackName(0), QString("Original"));

    // A native/foreign SQLite project is never modified, even if selected as
    // the save destination. It cannot be opened as a Soundcore project.
    {
        QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", "foreign_project");
        db.setDatabaseName(foreign);
        QVERIFY(db.open());
        QSqlQuery q(db);
        QVERIFY(q.exec("CREATE TABLE project (id INTEGER PRIMARY KEY, doc BLOB)"));
        QVERIFY(q.exec("INSERT INTO project VALUES (1, X'01234567')"));
    }
    QSqlDatabase::removeDatabase("foreign_project");
    QFile beforeFile(foreign);
    QVERIFY(beforeFile.open(QIODevice::ReadOnly));
    const QByteArray before = beforeFile.readAll();
    beforeFile.close();
    QVERIFY(!rec.saveProject(foreign));
    QVERIFY(!loaded.openProject(foreign));
    QCOMPARE(loaded.trackName(0), QString("Original"));
    QVERIFY(beforeFile.open(QIODevice::ReadOnly));
    QCOMPARE(beforeFile.readAll(), before);
    beforeFile.close();

    // Old Soundcore files without an application_id remain readable, and
    // a malformed interleaved-float blob fails rather than silently losing audio.
    {
        QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", "legacy_project");
        db.setDatabaseName(project);
        QVERIFY(db.open());
        QSqlQuery q(db);
        QVERIFY(q.exec("DROP TRIGGER fail_second"));
        QVERIFY(q.exec("PRAGMA application_id = 0"));
    }
    QSqlDatabase::removeDatabase("legacy_project");
    QVERIFY(loaded.openProject(project));
    QVERIFY(loaded.saveProject());
    {
        QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", "corrupt_project");
        db.setDatabaseName(project);
        QVERIFY(db.open());
        QSqlQuery q(db);
        QVERIFY(q.exec("UPDATE tracks SET audio_blob = X'01020304'"));
    }
    QSqlDatabase::removeDatabase("corrupt_project");
    QVERIFY(!loaded.openProject(project));
    QCOMPARE(loaded.trackName(0), QString("Original"));
    rec.shutdown();
    loaded.shutdown();
}

void SoundcoreTests::testStreamingDeckRequestCorrelation()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString wavPath = dir.filePath("preview.wav");
    QVERIFY(AudioEncoder::encodeBuffer(wavPath, "WAV", makeSineStereo(48000, 0.1, 440), 48000, 2, 16));
    QFile wav(wavPath);
    QVERIFY(wav.open(QIODevice::ReadOnly));
    const QByteArray body = wav.readAll();

    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost, 0));
    QHash<QByteArray, QTcpSocket*> requests;
    connect(&server, &QTcpServer::newConnection, &server, [&]() {
        while (server.hasPendingConnections()) {
            QTcpSocket* socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, socket, [socket, &requests]() {
                QByteArray data = socket->property("requestData").toByteArray() + socket->readAll();
                socket->setProperty("requestData", data);
                if (data.contains("\r\n\r\n")) {
                    const auto parts = data.left(data.indexOf("\r\n")).split(' ');
                    if (parts.size() >= 2) requests.insert(parts[1], socket);
                }
            });
        }
    });

    MixxxIntegration dj;
    QVERIFY(dj.initialize());
    StreamingBrowser browser(&dj);
    auto* table = browser.findChild<QTableView*>();
    QVERIFY(table);
    QVector<SpotifySearch::Track> tracks;
    for (int i = 0; i < 5; ++i) {
        SpotifySearch::Track t;
        t.name = "Same title";
        t.artist = QString("Artist %1").arg(i);
        t.uri = QString("spotify:track:%1").arg(i);
        t.previewUrl = QString("http://127.0.0.1:%1/%2").arg(server.serverPort()).arg(i);
        tracks.append(t);
    }
    auto* playback = SpotifyManager::instance().playback();
    QSignalSpy downloaded(playback, &SpotifyPlayback::previewDownloaded);
    QSignalSpy failed(playback, &SpotifyPlayback::previewDownloadFailed);
    SpotifyManager::instance().search()->searchResults(tracks);
    QCOMPARE(table->model()->rowCount(), 5);
    for (int i = 0; i < 5; ++i) {
        QModelIndex index = table->model()->index(i, 0);
        QVERIFY(QMetaObject::invokeMethod(&browser, "onResultDoubleClicked", Qt::DirectConnection,
                                          Q_ARG(QModelIndex, index)));
    }
    QTRY_COMPARE_WITH_TIMEOUT(requests.size(), 5, 10000);
    auto respond = [&](const QByteArray& path, bool success) {
        QTcpSocket* socket = requests.value(path);
        if (success) {
            socket->write("HTTP/1.1 200 OK\r\nContent-Length: " + QByteArray::number(body.size()) +
                          "\r\nConnection: close\r\n\r\n" + body);
        } else {
            socket->write("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
        }
        socket->disconnectFromHost();
    };
    // The second request must load deck 2 even though its title matches deck 1.
    respond("/1", true);
    QTRY_COMPARE_WITH_TIMEOUT(downloaded.size(), 1, 10000);
    QCOMPARE(dj.trackPath(2), downloaded.at(0).at(0).toString());
    // A newer request for deck 1 wins even if the earlier request finishes last.
    respond("/4", true);
    QTRY_COMPARE_WITH_TIMEOUT(downloaded.size(), 2, 10000);
    const QString newestPath = downloaded.at(1).at(0).toString();
    QCOMPARE(dj.trackPath(1), newestPath);
    respond("/0", true);
    QTRY_COMPARE_WITH_TIMEOUT(downloaded.size(), 3, 10000);
    QCOMPARE(dj.trackPath(1), newestPath);
    QVERIFY(downloaded.at(2).at(0).toString() != newestPath);

    // A failed request is forgotten and cannot subsequently load a deck.
    respond("/2", false);
    QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 10000);
    playback->previewDownloaded(wavPath, "Same title", failed.at(0).at(0).toString());
    QVERIFY(!dj.isDeckLoaded(3));
    // A signal from outside this browser is not assigned to any deck.
    playback->previewDownloaded(wavPath, "Same title", "unrelated-request");
    QVERIFY(!dj.isDeckLoaded(4));
    for (const auto& signal : downloaded) QFile::remove(signal.at(0).toString());
    dj.shutdown();
}

void SoundcoreTests::testOAuthCallbackValidation()
{
    QTcpServer reserve;
    QVERIFY(reserve.listen(QHostAddress::LocalHost, 0));
    const quint16 port = reserve.serverPort();
    reserve.close();
    const QUrl redirect(QString("http://127.0.0.1:%1/custom/callback").arg(port));

    OAuthCallbackServer listener;
    QString error;
    QVERIFY(!listener.listen(QUrl("http://example.com:8888/callback"), "secret-state", &error));
    QVERIFY(!listener.listen(QUrl("http://127.0.0.1:8888/callback?foo=bar"), "secret-state", &error));
    QVERIFY2(listener.listen(redirect, "secret-state", &error), qPrintable(error));
    QSignalSpy codes(&listener, &OAuthCallbackServer::codeReceived);
    QSignalSpy errors(&listener, &OAuthCallbackServer::authorizationFailed);

    const QList<QByteArray> invalid = {
        "/custom/callback?code=bad",
        "/custom/callback?code=bad&state=wrong",
        "/custom/callback?code=bad&state=secret-state&state=secret-state",
        "/custom/callbackExtra?code=bad&state=secret-state",
        "/custom/callback?code=bad&error=denied&state=secret-state"
    };
    for (const auto& target : invalid) {
        QTcpSocket socket;
        socket.connectToHost(QHostAddress::LocalHost, port);
        QTRY_COMPARE_WITH_TIMEOUT(socket.state(), QAbstractSocket::ConnectedState, 5000);
        socket.write("GET " + target + " HTTP/1.1\r\nHost: localhost\r\n\r\n");
        QTRY_VERIFY_WITH_TIMEOUT(socket.bytesAvailable() > 0, 5000);
        QVERIFY(socket.readAll().startsWith("HTTP/1.1 400"));
        QCOMPARE(codes.size(), 0);
        QCOMPARE(errors.size(), 0);
    }
    // A valid request split across TCP packets is only accepted once complete.
    QTcpSocket socket;
    socket.connectToHost(QHostAddress::LocalHost, port);
    QTRY_COMPARE_WITH_TIMEOUT(socket.state(), QAbstractSocket::ConnectedState, 5000);
    socket.write("GET /custom/callback?code=works&state=");
    socket.flush();
    QTest::qWait(30);
    QCOMPARE(codes.size(), 0);
    socket.write("secret-state HTTP/1.1\r\nHost: localhost\r\n\r\n");
    QTRY_COMPARE_WITH_TIMEOUT(codes.size(), 1, 5000);
    QCOMPARE(codes.at(0).at(0).toString(), QString("works"));
    QTRY_VERIFY_WITH_TIMEOUT(socket.bytesAvailable() > 0, 5000);
    QVERIFY(socket.readAll().startsWith("HTTP/1.1 200"));

    // A valid provider cancellation is reported, not mistaken for a code.
    OAuthCallbackServer cancelled;
    QVERIFY2(cancelled.listen(redirect, "next-state", &error), qPrintable(error));
    QSignalSpy cancelledErrors(&cancelled, &OAuthCallbackServer::authorizationFailed);
    QTcpSocket denied;
    denied.connectToHost(QHostAddress::LocalHost, port);
    QTRY_COMPARE_WITH_TIMEOUT(denied.state(), QAbstractSocket::ConnectedState, 5000);
    denied.write("GET /custom/callback?error=access_denied&state=next-state HTTP/1.1\r\nHost: localhost\r\n\r\n");
    QTRY_COMPARE_WITH_TIMEOUT(cancelledErrors.size(), 1, 5000);
    QCOMPARE(cancelledErrors.at(0).at(0).toString(), QString("access_denied"));
}

void SoundcoreTests::testLogoutIgnoresLateTokenRefresh()
{
    auto& settings = SettingsManager::instance();
    const QString oldClient = settings.spotifyClientId();
    const QVariant oldAccess = settings.value("streaming/spotify/accessToken");
    const QVariant oldRefresh = settings.value("streaming/spotify/refreshToken");
    const QVariant oldExpiry = settings.value("streaming/spotify/tokenExpiry");
    settings.setSpotifyClientId("test-client");

    DelayedTokenNetwork network;
    SpotifyAuth auth(nullptr, &network);
    QSignalSpy refreshed(&auth, &SpotifyAuth::tokenRefreshed);
    auth.setTokens("access", "refresh", QDateTime::currentDateTime().addSecs(3600));
    auth.onRefreshToken();
    QVERIFY(network.lastReply);
    DelayedTokenReply* stale = network.lastReply;
    auth.clearToken();
    stale->complete(R"({"access_token":"late-token","refresh_token":"late-refresh","expires_in":3600})");
    QVERIFY(!auth.isAuthenticated());
    QCOMPARE(refreshed.size(), 0);
    QCOMPARE(settings.value("streaming/spotify/accessToken").toString(), QString());

    auth.setTokens("access", "refresh", QDateTime::currentDateTime().addSecs(3600));
    auth.onRefreshToken();
    network.lastReply->complete(R"({"access_token":"new-token","refresh_token":"new-refresh","expires_in":3600})");
    QCOMPARE(auth.accessToken(), QString("new-token"));
    QCOMPARE(refreshed.size(), 1);

    settings.setSpotifyClientId(oldClient);
    settings.setValue("streaming/spotify/accessToken", oldAccess);
    settings.setValue("streaming/spotify/refreshToken", oldRefresh);
    settings.setValue("streaming/spotify/tokenExpiry", oldExpiry);
    settings.save();
}

void SoundcoreTests::testStreamingPkceAndParsing()
{
    QString verifier = SpotifyAuth::generateCodeVerifier();
    QVERIFY(verifier.size() >= 43);
    QString challenge = SpotifyAuth::generateCodeChallenge(verifier);
    QVERIFY(!challenge.isEmpty());
    QVERIFY(!challenge.contains('='));
    QVERIFY(!challenge.contains('+'));
    QVERIFY(!challenge.contains('/'));

    QByteArray spotifyJson = R"({
        "tracks": {
            "items": [{
                "id": "sp123",
                "name": "Neon Pulse",
                "uri": "spotify:track:sp123",
                "preview_url": "https://p.scdn.co/mp3-preview/abc",
                "duration_ms": 210000,
                "popularity": 80,
                "artists": [{"name": "Synth Artist"}],
                "album": {"name": "Night Album", "images": [{"url": "https://i.scdn.co/img.jpg"}]}
            }]
        }
    })";
    auto spTracks = SpotifySearch::parseSearchResponse(spotifyJson);
    QCOMPARE(spTracks.size(), 1);
    QCOMPARE(spTracks[0].id, QString("sp123"));
    QCOMPARE(spTracks[0].artist, QString("Synth Artist"));
    QCOMPARE(spTracks[0].previewUrl, QString("https://p.scdn.co/mp3-preview/abc"));

    QByteArray tidalJson = R"({
        "items": [{
            "id": 98765432,
            "title": "Lossless Wave",
            "duration": 245,
            "explicit": false,
            "audioQuality": "LOSSLESS",
            "artist": {"name": "Tidal Producer"},
            "album": {"title": "HiRes LP", "cover": "11111111-2222-3333-4444-555555555555"}
        }]
    })";
    auto tdTracks = TidalManager::parseSearchResponse(tidalJson);
    QCOMPARE(tdTracks.size(), 1);
    QCOMPARE(tdTracks[0].id, QString("98765432"));
    QCOMPARE(tdTracks[0].title, QString("Lossless Wave"));
    QCOMPARE(tdTracks[0].albumArtUrl, QString("https://resources.tidal.com/images/11111111/2222/3333/4444/555555555555/320x320.jpg"));
}

void SoundcoreTests::testRingBufferLockFree()
{
    RingBuffer rb(2, 1024);
    std::vector<float> in(256 * 2, 0.25f);
    std::vector<float> out(256 * 2, 0.0f);
    QCOMPARE(rb.write(in.data(), 256, 2, 2), 256);
    QCOMPARE(rb.availableRead(), 256);
    QCOMPARE(rb.read(out.data(), 256, 2, 2), 256);
    QCOMPARE(rb.availableRead(), 0);
    QVERIFY(std::abs(out[0] - 0.25f) < 1e-5f);

    SampleRateConverter src(44100.0, 48000.0, 2);
    auto sine44 = makeSineStereo(44100, 0.1, 440.0, 0.5f);
    std::vector<float> resampled(6000 * 2, 0.0f);
    int outFrames = src.process(sine44.data(), static_cast<int>(sine44.size() / 2), resampled.data(), 6000);
    int flushed = src.flush(resampled.data() + outFrames * 2, 6000 - outFrames);
    QVERIFY(outFrames + flushed > 4500);
}

void SoundcoreTests::testRingBufferCapacityAndConversion()
{
    QVERIFY_EXCEPTION_THROWN(RingBuffer(0, 4), std::invalid_argument);
    QVERIFY_EXCEPTION_THROWN(RingBuffer(1, 0), std::invalid_argument);
    QVERIFY_EXCEPTION_THROWN(RingBuffer(-1, 4), std::invalid_argument);

    RingBuffer one(1, 1);
    float oneIn = 0.6f, oneOut = 0.0f;
    QCOMPARE(one.availableWrite(), 1);
    QCOMPARE(one.write(&oneIn, 1, 1), 1);
    QCOMPARE(one.availableRead(), 1);
    QCOMPARE(one.availableWrite(), 0);
    QCOMPARE(one.write(&oneIn, 1, 1), 0);
    QCOMPARE(one.peek(&oneOut, 1, 1), 1);
    QCOMPARE(oneOut, oneIn);
    QCOMPARE(one.availableRead(), 1);
    QCOMPARE(one.read(&oneOut, 1, 1), 1);
    QCOMPARE(one.availableRead(), 0);

    RingBuffer rb(2, 4);
    const float first[] = {1, 2, 3, 4, 5, 6, 7, 8};
    float result[16]{};
    QCOMPARE(rb.write(first, 4, 2), 4);
    QCOMPARE(rb.availableRead(), 4);
    QCOMPARE(rb.availableWrite(), 0);
    QCOMPARE(rb.write(first, 1, 2), 0);
    QCOMPARE(rb.peek(result, 4, 2), 4);
    QVERIFY(std::equal(result, result + 8, first));
    QCOMPARE(rb.getRmsLevel(-1), 0.0f);
    QCOMPARE(rb.getRmsLevel(2), 0.0f);
    QVERIFY(std::abs(rb.getRmsLevel(0) - std::sqrt(21.0f)) < 1e-6f);
    QCOMPARE(rb.read(result, 3, 2), 3);
    const float second[] = {9, 10, 11, 12, 13, 14, 15, 16};
    QCOMPARE(rb.write(second, 4, 2), 3); // Short write, no overwrite.
    QCOMPARE(rb.availableRead(), 4);
    QCOMPARE(rb.read(result, 4, 2), 4);
    const float wrapped[] = {7, 8, 9, 10, 11, 12, 13, 14};
    QVERIFY(std::equal(result, result + 8, wrapped));
    QCOMPARE(rb.read(result, 1, 2), 0);

    // Reject invalid counts before changing cursors or writing outside frames.
    QCOMPARE(rb.write(first, 1, 0), 0);
    QCOMPARE(rb.write(first, 1, 2, 3), 0);
    QCOMPARE(rb.write(nullptr, 1, 2), 0);
    QCOMPARE(rb.write(first, 2, 2), 2);
    QCOMPARE(rb.read(result, 1, 1), 0);
    QCOMPARE(rb.peek(result, 1, 3), 0);
    QCOMPARE(rb.read(result, 1, 2, 0), 0);
    QCOMPARE(rb.availableRead(), 2);
    rb.clear();
    QCOMPARE(rb.availableRead(), 0);
    QCOMPARE(rb.availableWrite(), 4);
    QCOMPARE(rb.getRmsLevel(0), 0.0f);

    const float mono[] = {0.25f, -0.5f, 0.75f};
    QCOMPARE(rb.write(mono, 3, 1), 3);
    QCOMPARE(rb.peek(result, 3, 2), 3);
    const float doubled[] = {0.25f, 0.25f, -0.5f, -0.5f, 0.75f, 0.75f};
    QVERIFY(std::equal(result, result + 6, doubled));
    QCOMPARE(rb.read(result, 3, 2, 1), 3);
    QVERIFY(std::equal(result, result + 3, mono));
    const float asymmetric[] = {1, 0, 0, 1, 1, -1};
    QCOMPARE(rb.write(asymmetric, 3, 2), 3);
    QCOMPARE(rb.peek(result, 3, 2, 1), 3);
    QCOMPARE(result[0], 0.5f);
    QCOMPARE(result[1], 0.5f);
    QCOMPARE(result[2], 0.0f);
    QCOMPARE(rb.read(result, 3, 2, 3), 3);
    const float expanded[] = {1, 0, 0, 0, 1, 0, 1, -1, 0};
    QVERIFY(std::equal(result, result + 9, expanded));

    // Model the queue through many full, empty, partial and wrapped transfers.
    RingBuffer randomBuffer(2, 7);
    std::deque<std::array<float, 2>> expected;
    std::mt19937 rng(7612);
    int sequence = 0;
    for (int step = 0; step < 10000; ++step) {
        const int count = static_cast<int>(rng() % 12);
        if (rng() % 2 == 0) {
            std::vector<float> input(static_cast<size_t>(count) * 2);
            for (int i = 0; i < count; ++i) {
                input[2*i] = static_cast<float>(sequence + i);
                input[2*i+1] = static_cast<float>(-sequence - i);
            }
            const int accepted = std::min(count, 7 - static_cast<int>(expected.size()));
            QCOMPARE(randomBuffer.write(input.data(), count, 2), accepted);
            for (int i = 0; i < accepted; ++i) expected.push_back({input[2*i], input[2*i+1]});
            sequence += accepted;
        } else {
            std::vector<float> output(static_cast<size_t>(count) * 2);
            const int taken = std::min(count, static_cast<int>(expected.size()));
            const bool peek = rng() % 3 == 0;
            const int actual = peek ? randomBuffer.peek(output.data(), count, 2)
                                    : randomBuffer.read(output.data(), count, 2);
            QCOMPARE(actual, taken);
            for (int i = 0; i < taken; ++i) {
                QCOMPARE(output[2*i], expected[static_cast<size_t>(i)][0]);
                QCOMPARE(output[2*i+1], expected[static_cast<size_t>(i)][1]);
            }
            if (!peek) for (int i = 0; i < taken; ++i) expected.pop_front();
        }
        QCOMPARE(randomBuffer.availableRead(), static_cast<int>(expected.size()));
        QCOMPARE(randomBuffer.availableWrite(), 7 - static_cast<int>(expected.size()));
    }
}

void SoundcoreTests::testRingBufferConcurrentTransfer()
{
    RingBuffer rb(2, 17);
    constexpr int total = 200000;
    std::atomic<bool> stop{false};
    std::thread producer([&]() {
        int sent = 0;
        while (sent < total && !stop.load(std::memory_order_relaxed)) {
            const int count = std::min(7, total - sent);
            float data[14];
            for (int i = 0; i < count; ++i) {
                data[2*i] = static_cast<float>(sent + i);
                data[2*i+1] = -static_cast<float>(sent + i);
            }
            const int written = rb.write(data, count, 2);
            sent += written;
            if (!written) std::this_thread::yield();
        }
    });
    int received = 0;
    bool correct = true;
    QElapsedTimer timer;
    timer.start();
    while (received < total && correct && timer.elapsed() < 15000) {
        float data[22];
        const int count = rb.read(data, 11, 2);
        for (int i = 0; i < count; ++i) {
            const float expected = static_cast<float>(received + i);
            if (data[2*i] != expected || data[2*i+1] != -expected) correct = false;
        }
        received += count;
        if (!count) std::this_thread::yield();
    }
    stop.store(true, std::memory_order_relaxed);
    producer.join();
    QVERIFY2(correct, "Concurrent transfer lost or reordered samples");
    QCOMPARE(received, total);
    QCOMPARE(rb.availableRead(), 0);
}

void SoundcoreTests::testMixcastProtocolAndSettings()
{
    QByteArray hs = Mixcast4Protocol::createHandshake();
    QCOMPARE(hs.size(), 2);
    QCOMPARE(static_cast<uint8_t>(hs[0]), static_cast<uint8_t>(Mixcast4Protocol::REPORT_ID_HANDSHAKE));

    QByteArray muteCmd = Mixcast4Protocol::createChannelMute(0, true);
    QCOMPARE(static_cast<uint8_t>(muteCmd[0]), static_cast<uint8_t>(Mixcast4Protocol::REPORT_ID_COMMAND));
    QCOMPARE(static_cast<uint8_t>(muteCmd[1]), static_cast<uint8_t>(Mixcast4Protocol::CMD_CHANNEL_MUTE));
    QCOMPARE(static_cast<uint8_t>(muteCmd[3]), static_cast<uint8_t>(0)); // inverted polarity

    // State dump round-trip with BOOL + UINT32 entries
    QByteArray stateDump;
    stateDump.append(static_cast<char>(Mixcast4Protocol::REPORT_ID_STATE));
    // obj 0x1000, TYPE_UINT32, value 96
    stateDump.append(static_cast<char>(0x00));
    stateDump.append(static_cast<char>(0x10));
    stateDump.append(static_cast<char>(Mixcast4Protocol::TYPE_UINT32));
    stateDump.append(static_cast<char>(96));
    stateDump.append(static_cast<char>(0));
    stateDump.append(static_cast<char>(0));
    stateDump.append(static_cast<char>(0));

    QMap<QString, QVariant> parsed;
    QVERIFY(Mixcast4Protocol::parseStateDump(stateDump, parsed));
    QCOMPARE(parsed.value("obj_1000").toUInt(), 96u);

    auto& sm = SettingsManager::instance();
    sm.setSpotifyClientId("test_client_123");
    QCOMPARE(sm.spotifyClientId(), QString("test_client_123"));
    sm.setSpotifyClientId("");

    auto& mc = Mixcast4Manager::instance();
    QVERIFY(mc.savePreset("ci_test_preset"));
    QVERIFY(mc.availablePresets().contains("ci_test_preset"));
    QVERIFY(mc.loadPreset("ci_test_preset"));
}

QTEST_MAIN(SoundcoreTests)
#include "test_engines.moc"
