#include <QtTest/QtTest>
#include <QTemporaryDir>
#include <cmath>
#include <vector>

#include "core/audio/AudioDecoder.h"
#include "core/audio/AudioEncoder.h"
#include "core/audio/RingBuffer.h"
#include "core/audio/SampleRateConverter.h"
#include "core/settings/SettingsManager.h"
#include "dj/MixxxIntegration.h"
#include "hardware/mixcast4/Mixcast4Manager.h"
#include "hardware/mixcast4/Mixcast4Protocol.h"
#include "recording/AudacityIntegration.h"
#include "streaming/spotify/SpotifyManager.h"
#include "streaming/tidal/TidalManager.h"

class SoundcoreTests : public QObject
{
    Q_OBJECT

private slots:
    void testAudioEncodeDecodeRoundTrip();
    void testMixxxDjEngine();
    void testAudacityRecordingAndSqliteRoundTrip();
    void testStreamingPkceAndParsing();
    void testRingBufferLockFree();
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
