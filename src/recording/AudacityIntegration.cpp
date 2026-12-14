#include "AudacityIntegration.h"
#include "core/audio/AudioDecoder.h"
#include "core/audio/AudioEncoder.h"
#include "core/audio/AudioEngine.h"
#include "core/audio/FileIdentity.h"
#include <QByteArray>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QMutexLocker>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QSet>
#include <QStandardPaths>
#include <QTimer>
#include <QUuid>
#include <algorithm>
#include <atomic>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <new>
#include <stdexcept>
#include <vector>

namespace {

struct RecTrack {
    // Session-local identity lets history preserve later mixer changes even
    // when tracks are inserted or removed. It is not part of the file format.
    QUuid id = QUuid::createUuid();
    QString name;
    bool armed = false;
    bool muted = false;
    bool solo = false;
    int monitorMode = 1; // 0=Off, 1=Auto, 2=On
    float volume = 1.0f;
    float pan = 0.0f;
    int channels = 1;
    int inputChannel = 0;
    float lastLevel = 0.0f;
    std::vector<float> samples; // interleaved stereo at project sampleRate
};

struct UndoSnapshot {
    QVector<RecTrack> tracks;
    double duration = 0.0;
};

// Reject values before converting them to float or frame counts. Ranges cover
// the UI controls while keeping feedback and arithmetic bounded.
static QString invalidEffectParameter(const QString& effect, const QMap<QString, QVariant>& params)
{
    auto invalid = [&](const char* key, double minimum, double maximum) -> QString {
        const auto it = params.constFind(QString::fromLatin1(key));
        if (it == params.cend()) return {};
        bool ok = false;
        const double value = it.value().toDouble(&ok);
        return !ok || !std::isfinite(value) || value < minimum || value > maximum
            ? QString::fromLatin1(key) : QString();
    };
    if (effect == "Normalize") return invalid("target", 0.0, 1.0);
    if (effect == "Amplify") return invalid("gain", 0.0, 100.0);
    if (effect == "Low Pass Filter" || effect == "High Pass Filter")
        return invalid("frequency", 1.0, 384000.0);
    if (effect == "Delay" || effect == "Reverb") {
        QString bad = invalid("delaySec", 0.0, 60.0);
        if (bad.isEmpty()) bad = invalid("feedback", -0.99, 0.99);
        if (bad.isEmpty()) bad = invalid("mix", 0.0, 1.0);
        return bad;
    }
    if (effect == "Compressor") {
        QString bad = invalid("threshold", 0.0, 1.0);
        if (bad.isEmpty()) bad = invalid("ratio", 1.0, 100.0);
        return bad;
    }
    if (effect == "Distortion") return invalid("drive", 0.0, 100.0);
    if (effect == "Bitcrusher") return invalid("bits", 1.0, 24.0);
    if (effect == "Noise Reduction") return invalid("threshold", 0.0, 1.0);
    return {};
}

static void applySimpleEffectToRange(std::vector<float>& samples,
                                     size_t startFrame,
                                     size_t endFrame,
                                     int sampleRate,
                                     const QString& effectName,
                                     const QMap<QString, QVariant>& params)
{
    if (samples.empty() || startFrame >= endFrame)
        return;

    size_t totalFrames = samples.size() / 2;
    endFrame = std::min(endFrame, totalFrames);
    if (startFrame >= endFrame)
        return;

    size_t lenFrames = endFrame - startFrame;

    if (effectName == "Normalize") {
        float peak = 0.0f;
        for (size_t f = startFrame; f < endFrame; ++f) {
            peak = std::max(peak, std::abs(samples[f * 2]));
            peak = std::max(peak, std::abs(samples[f * 2 + 1]));
        }
        if (peak > 1e-6f) {
            float target = params.value("target", 0.95f).toFloat();
            float gain = target / peak;
            for (size_t f = startFrame; f < endFrame; ++f) {
                samples[f * 2] = std::clamp(samples[f * 2] * gain, -1.0f, 1.0f);
                samples[f * 2 + 1] = std::clamp(samples[f * 2 + 1] * gain, -1.0f, 1.0f);
            }
        }
    } else if (effectName == "Amplify") {
        float gain = params.value("gain", 1.5f).toFloat();
        for (size_t f = startFrame; f < endFrame; ++f) {
            samples[f * 2] = std::clamp(samples[f * 2] * gain, -1.0f, 1.0f);
            samples[f * 2 + 1] = std::clamp(samples[f * 2 + 1] * gain, -1.0f, 1.0f);
        }
    } else if (effectName == "Fade In") {
        for (size_t f = 0; f < lenFrames; ++f) {
            float g = static_cast<float>(f) / static_cast<float>(std::max<size_t>(1, lenFrames - 1));
            samples[(startFrame + f) * 2] *= g;
            samples[(startFrame + f) * 2 + 1] *= g;
        }
    } else if (effectName == "Fade Out") {
        for (size_t f = 0; f < lenFrames; ++f) {
            float g = 1.0f - static_cast<float>(f) / static_cast<float>(std::max<size_t>(1, lenFrames - 1));
            samples[(startFrame + f) * 2] *= g;
            samples[(startFrame + f) * 2 + 1] *= g;
        }
    } else if (effectName == "Low Pass Filter" || effectName == "High Pass Filter") {
        double cutoff = params.value("frequency", effectName == "Low Pass Filter" ? 1200.0 : 200.0).toDouble();
        double dt = 1.0 / std::max(1, sampleRate);
        double rc = 1.0 / (2.0 * M_PI * std::max(20.0, cutoff));
        float alphaLP = static_cast<float>(dt / (rc + dt));
        float alphaHP = static_cast<float>(rc / (rc + dt));
        float prevInL = 0, prevInR = 0, prevOutL = 0, prevOutR = 0;
        for (size_t f = startFrame; f < endFrame; ++f) {
            float inL = samples[f * 2];
            float inR = samples[f * 2 + 1];
            if (effectName == "Low Pass Filter") {
                prevOutL = prevOutL + alphaLP * (inL - prevOutL);
                prevOutR = prevOutR + alphaLP * (inR - prevOutR);
            } else {
                prevOutL = alphaHP * (prevOutL + inL - prevInL);
                prevOutR = alphaHP * (prevOutR + inR - prevInR);
                prevInL = inL;
                prevInR = inR;
            }
            samples[f * 2] = std::clamp(prevOutL, -1.0f, 1.0f);
            samples[f * 2 + 1] = std::clamp(prevOutR, -1.0f, 1.0f);
        }
    } else if (effectName == "Delay" || effectName == "Reverb") {
        size_t delayFrames = static_cast<size_t>(params.value("delaySec", effectName == "Delay" ? 0.25 : 0.06).toDouble() * sampleRate);
        float fb = params.value("feedback", 0.35f).toFloat();
        float mix = params.value("mix", 0.4f).toFloat();
        if (delayFrames > 0 && delayFrames < lenFrames) {
            std::vector<float> orig(samples.begin() + startFrame * 2, samples.begin() + endFrame * 2);
            for (size_t f = delayFrames; f < lenFrames; ++f) {
                float dL = orig[(f - delayFrames) * 2] * fb;
                float dR = orig[(f - delayFrames) * 2 + 1] * fb;
                orig[f * 2] += dL;
                orig[f * 2 + 1] += dR;
                samples[(startFrame + f) * 2] = std::clamp(samples[(startFrame + f) * 2] * (1.0f - mix) + orig[f * 2] * mix, -1.0f, 1.0f);
                samples[(startFrame + f) * 2 + 1] = std::clamp(samples[(startFrame + f) * 2 + 1] * (1.0f - mix) + orig[f * 2 + 1] * mix, -1.0f, 1.0f);
            }
        }
    } else if (effectName == "Compressor") {
        float thresh = params.value("threshold", 0.4f).toFloat();
        float ratio = std::max(1.0f, params.value("ratio", 4.0f).toFloat());
        for (size_t f = startFrame; f < endFrame; ++f) {
            for (int c = 0; c < 2; ++c) {
                float s = samples[f * 2 + c];
                float absS = std::abs(s);
                if (absS > thresh) {
                    float over = absS - thresh;
                    float compressed = thresh + over / ratio;
                    s = (s >= 0.0f ? compressed : -compressed);
                }
                samples[f * 2 + c] = std::clamp(s * 1.2f, -1.0f, 1.0f);
            }
        }
    } else if (effectName == "Distortion") {
        float drive = params.value("drive", 4.0f).toFloat();
        for (size_t f = startFrame; f < endFrame; ++f) {
            samples[f * 2] = std::tanh(samples[f * 2] * drive);
            samples[f * 2 + 1] = std::tanh(samples[f * 2 + 1] * drive);
        }
    } else if (effectName == "Bitcrusher") {
        float levels = std::pow(2.0f, params.value("bits", 6.0f).toFloat());
        for (size_t f = startFrame; f < endFrame; ++f) {
            samples[f * 2] = std::round(samples[f * 2] * levels) / levels;
            samples[f * 2 + 1] = std::round(samples[f * 2 + 1] * levels) / levels;
        }
    } else if (effectName == "Noise Reduction" || effectName == "Gate") {
        float gateThresh = params.value("threshold", 0.02f).toFloat();
        for (size_t f = startFrame; f < endFrame; ++f) {
            if (std::abs(samples[f * 2]) < gateThresh && std::abs(samples[f * 2 + 1]) < gateThresh) {
                samples[f * 2] *= 0.1f;
                samples[f * 2 + 1] *= 0.1f;
            }
        }
    }
}

} // namespace

struct AudacityIntegration::Impl {
    bool initialized = false;
    int audioCallbackId = -1;
    QMutex mutex;
    QString projectPath;
    quint64 projectGeneration = 0;
    quint64 revision = 0;
    quint64 savedRevision = 0;
    int sampleRate = 48000;
    int projectChannels = 2;

    QVector<RecTrack> tracks;
    QVector<UndoSnapshot> undoStack;
    QVector<UndoSnapshot> redoStack;
    std::vector<float> clipboardSamples;

    int selectedTrack = 0;
    double selectionStartNorm = 0.0;
    double selectionEndNorm = 0.0;

    bool recording = false;
    bool playing = false;
    bool monitoring = false;
    quint64 transportVersion = 0;
    size_t playheadFrame = 0;
    double projectDuration = 0.0;
    float masterVolume = 1.0f;
    std::atomic<float> masterL{0.0f};
    std::atomic<float> masterR{0.0f};

    QString dbConnName;
    QSqlDatabase db;
    QTimer* uiTimer = nullptr;

    void pushUndo()
    {
        UndoSnapshot snap;
        snap.tracks = tracks;
        snap.duration = projectDuration;
        undoStack.append(std::move(snap));
        ++revision;
        if (undoStack.size() > 25)
            undoStack.removeFirst();
        redoStack.clear();
    }

    void restoreTracks(QVector<RecTrack> restored)
    {
        // Mixer and routing controls are not history entries. Keep their
        // current values on tracks that survive an audio/structural undo.
        for (auto& dest : restored) {
            for (const auto& current : tracks) {
                if (dest.id != current.id) continue;
                dest.name = current.name;
                dest.armed = current.armed;
                dest.muted = current.muted;
                dest.solo = current.solo;
                dest.monitorMode = current.monitorMode;
                dest.volume = current.volume;
                dest.pan = current.pan;
                dest.inputChannel = current.inputChannel;
                dest.lastLevel = current.lastLevel;
                break;
            }
        }
        tracks = std::move(restored);
        selectedTrack = tracks.isEmpty() ? 0 : std::clamp(selectedTrack, 0, static_cast<int>(tracks.size()) - 1);
        recomputeDuration();
    }

    void recomputeDuration()
    {
        size_t maxFrames = 0;
        for (const auto& t : tracks) {
            maxFrames = std::max(maxFrames, t.samples.size() / 2);
        }
        projectDuration = sampleRate > 0 ? static_cast<double>(maxFrames) / sampleRate : 0.0;
    }
};

AudacityIntegration::AudacityIntegration(QObject* parent)
    : QObject(parent), pimpl(std::make_unique<Impl>())
{
    pimpl->dbConnName = QString("AudacityProject_%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
}

AudacityIntegration::~AudacityIntegration()
{
    shutdown();
}

static bool ensureSchema(QSqlDatabase& db)
{
    QSqlQuery query(db);
    bool ok = query.exec(R"(
        CREATE TABLE IF NOT EXISTS project (
            id INTEGER PRIMARY KEY,
            sample_rate INTEGER NOT NULL,
            channels INTEGER NOT NULL,
            created_at TEXT NOT NULL,
            modified_at TEXT NOT NULL
        )
    )");
    ok = ok && query.exec(R"(
        CREATE TABLE IF NOT EXISTS tracks (
            id INTEGER PRIMARY KEY,
            project_id INTEGER NOT NULL,
            name TEXT NOT NULL,
            channel_count INTEGER NOT NULL DEFAULT 1,
            input_channel INTEGER NOT NULL DEFAULT 0,
            muted BOOLEAN NOT NULL DEFAULT 0,
            solo BOOLEAN NOT NULL DEFAULT 0,
            gain REAL NOT NULL DEFAULT 1.0,
            pan REAL NOT NULL DEFAULT 0.0,
            monitor_mode INTEGER NOT NULL DEFAULT 1,
            armed BOOLEAN NOT NULL DEFAULT 0,
            sequence_id INTEGER NOT NULL,
            audio_blob BLOB
        )
    )");
    return ok;
}

// v1.0.4 and earlier used this private schema with a misleading .aup3
// extension and no SQLite application_id. Recognize only that exact legacy
// shape, not arbitrary SQLite databases or native Audacity projects.
static bool isSoundcoreProject(QSqlDatabase& db)
{
    QSqlQuery q(db);
    if (!q.exec("PRAGMA application_id") || !q.next()) return false;
    const int id = q.value(0).toInt();
    if (id != 0 && id != 1396917553) return false; // 'SCE1'

    if (!q.exec("SELECT type, name FROM sqlite_master WHERE name NOT LIKE 'sqlite_%'")) return false;
    QSet<QString> tables;
    while (q.next()) {
        const QString type = q.value(0).toString();
        if (type == "table") tables.insert(q.value(1).toString());
        else if (id == 0 || type != "trigger") return false;
    }
    if (tables != QSet<QString>{"project", "tracks"}) return false;

    auto columnsMatch = [&db](const QString& table, const QSet<QString>& expected) {
        QSqlQuery columns(db);
        if (!columns.exec("PRAGMA table_info(" + table + ")")) return false;
        QSet<QString> names;
        while (columns.next()) names.insert(columns.value(1).toString());
        return names == expected;
    };
    return columnsMatch("project", {"id", "sample_rate", "channels", "created_at", "modified_at"}) &&
           columnsMatch("tracks", {"id", "project_id", "name", "channel_count", "input_channel", "muted",
                                   "solo", "gain", "pan", "monitor_mode", "armed", "sequence_id", "audio_blob"});
}

bool AudacityIntegration::initialize()
{
    if (pimpl->initialized)
        return true;

    qInfo() << "Initializing Soundcore Recording Engine...";

    double engineSr = AudioEngine::instance().sampleRate();
    if (engineSr > 0.0) pimpl->sampleRate = static_cast<int>(engineSr);

    pimpl->db = QSqlDatabase::addDatabase("QSQLITE", pimpl->dbConnName);
    pimpl->db.setDatabaseName(":memory:");
    if (!pimpl->db.open()) {
        qWarning() << "SQLite in-memory open failed:" << pimpl->db.lastError().text();
    } else {
        ensureSchema(pimpl->db);
    }

    createProject(pimpl->sampleRate, 2);

    pimpl->audioCallbackId = AudioEngine::instance().registerAudioCallback(
        [this](const float* input, int inCh, float* output, int outCh, int frames, double sr) {
            processAudioInternal(input, inCh, output, outCh, frames, sr, true);
        });

    pimpl->uiTimer = new QTimer(this);
    pimpl->uiTimer->setInterval(40); // 25Hz
    connect(pimpl->uiTimer, &QTimer::timeout, this, [this, previouslyActive = false]() mutable {
        double normPos = 0.0;
        bool active = false, transportActive = false;
        QVector<float> levels;
        {
            QMutexLocker locker(&pimpl->mutex);
            transportActive = pimpl->playing || pimpl->recording;
            active = transportActive || pimpl->monitoring;
            if (pimpl->projectDuration > 0.0) {
                normPos = std::clamp((static_cast<double>(pimpl->playheadFrame) / pimpl->sampleRate) / pimpl->projectDuration, 0.0, 1.0);
            }
            levels.reserve(pimpl->tracks.size());
            for (int i = 0; i < pimpl->tracks.size(); ++i) {
                levels.append(active ? pimpl->tracks[i].lastLevel : 0.0f);
                if (!active) pimpl->tracks[i].lastLevel = 0.0f;
            }
        }
        if (transportActive) emit positionChanged(normPos);
        if (active || previouslyActive) {
            for (int i = 0; i < levels.size(); ++i) emit levelMeterUpdate(i, levels[i]);
            emit masterLevelsChanged(active ? pimpl->masterL.load(std::memory_order_relaxed) : 0.0f,
                                     active ? pimpl->masterR.load(std::memory_order_relaxed) : 0.0f);
        }
        previouslyActive = active;
    });
    pimpl->uiTimer->start();

    pimpl->initialized = true;
    qInfo() << "Soundcore Recording Engine initialized";
    return true;
}

void AudacityIntegration::shutdown()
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

    stopRecording();
    stop();

    if (pimpl->db.isOpen()) {
        pimpl->db.close();
    }
    pimpl->db = QSqlDatabase();
    QSqlDatabase::removeDatabase(pimpl->dbConnName);

    pimpl->initialized = false;
    qInfo() << "Soundcore Recording Engine shutdown";
}

bool AudacityIntegration::createProject(int sampleRate, int channels)
{
    if (sampleRate > 768000 || channels > 256) {
        emit errorOccurred(tr("Invalid project sample rate or channel count."));
        return false;
    }
    // Finish the previous transport before replacing its tracks.
    stopRecording();
    stop();
    {
        QMutexLocker locker(&pimpl->mutex);
        pimpl->sampleRate = sampleRate > 0 ? sampleRate : 48000;
        pimpl->projectChannels = channels > 0 ? channels : 2;
        pimpl->tracks.clear();
        pimpl->undoStack.clear();
        pimpl->redoStack.clear();
        pimpl->projectPath.clear();
        ++pimpl->projectGeneration;
        pimpl->savedRevision = ++pimpl->revision;
        pimpl->projectDuration = 0.0;
        pimpl->playheadFrame = 0;
        pimpl->selectedTrack = 0;
        pimpl->selectionStartNorm = pimpl->selectionEndNorm = 0.0;
        pimpl->clipboardSamples.clear();
        pimpl->recording = false;
        pimpl->playing = false;

        RecTrack t;
        t.name = tr("Track 1");
        t.channels = 2;
        t.inputChannel = 0;
        t.armed = true;
        pimpl->tracks.append(t);
    }

    emit projectCreated("");
    emit trackAdded(0);
    return true;
}

bool AudacityIntegration::openProject(const QString& filePath)
{
    if (!QFileInfo::exists(filePath)) {
        emit errorOccurred(tr("Project file not found: %1").arg(filePath));
        return false;
    }

    QString tmpConn = QString("AudacityOpen_%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    bool ok = false;
    int sr = 48000;
    int ch = 2;
    QVector<RecTrack> loadedTracks;

    {
        QSqlDatabase openDb = QSqlDatabase::addDatabase("QSQLITE", tmpConn);
        openDb.setDatabaseName(filePath);
        openDb.setConnectOptions("QSQLITE_OPEN_READONLY");
        if (openDb.open()) {
            // A read transaction keeps the schema and data from different
            // revisions from being combined if another process saves the file.
            ok = openDb.transaction() && isSoundcoreProject(openDb);
            QSqlQuery pq(openDb);
            if (ok) ok = pq.exec("SELECT sample_rate, channels, typeof(sample_rate) = 'integer' AND typeof(channels) = 'integer' FROM project WHERE id = 1 AND (SELECT count(*) FROM project) = 1") && pq.next();
            if (ok) {
                bool rateOk = false, channelsOk = false;
                const qlonglong rate = pq.value(0).toLongLong(&rateOk);
                const qlonglong channels = pq.value(1).toLongLong(&channelsOk);
                ok = pq.value(2).toBool() && rateOk && channelsOk && rate > 0 && rate <= 768000 && channels > 0 && channels <= 256;
                if (ok) { sr = static_cast<int>(rate); ch = static_cast<int>(channels); }
            }

            QSqlQuery tq(openDb);
            if (ok) ok = tq.exec("SELECT name, channel_count, input_channel, muted, solo, gain, pan, monitor_mode, armed, audio_blob, project_id, sequence_id, typeof(audio_blob), typeof(channel_count) = 'integer' AND typeof(input_channel) = 'integer' AND typeof(muted) = 'integer' AND typeof(solo) = 'integer' AND typeof(monitor_mode) = 'integer' AND typeof(armed) = 'integer' AND typeof(project_id) = 'integer' AND typeof(sequence_id) = 'integer' FROM tracks ORDER BY sequence_id ASC");
            QSet<qlonglong> sequences;
            while (ok && tq.next()) {
                RecTrack t;
                auto integer = [&tq](int column, qlonglong& value) {
                    bool converted = false;
                    value = tq.value(column).toLongLong(&converted);
                    return converted;
                };
                qlonglong trackChannels, input, muted, solo, monitor, armed, projectId, sequence;
                bool gainOk = false, panOk = false;
                const double gain = tq.value(5).toDouble(&gainOk);
                const double pan = tq.value(6).toDouble(&panOk);
                ok = !tq.value(0).isNull() && tq.value(13).toBool() && integer(1, trackChannels) && integer(2, input) && integer(3, muted) &&
                     integer(4, solo) && integer(7, monitor) && integer(8, armed) &&
                     integer(10, projectId) && integer(11, sequence) &&
                     (trackChannels == 1 || trackChannels == 2) && input >= 0 && input <= std::numeric_limits<int>::max() &&
                     (muted == 0 || muted == 1) && (solo == 0 || solo == 1) && (armed == 0 || armed == 1) &&
                     monitor >= 0 && monitor <= 2 && projectId == 1 && sequence >= 0 && !sequences.contains(sequence) &&
                     gainOk && std::isfinite(gain) && gain >= 0.0 && gain <= 2.0 &&
                     panOk && std::isfinite(pan) && pan >= -1.0 && pan <= 1.0 &&
                     (tq.value(12).toString() == "blob" || tq.value(12).toString() == "null");
                if (!ok) break;
                sequences.insert(sequence);
                t.name = tq.value(0).toString();
                t.channels = static_cast<int>(trackChannels);
                t.inputChannel = static_cast<int>(input);
                t.muted = muted != 0;
                t.solo = solo != 0;
                t.volume = static_cast<float>(gain);
                t.pan = static_cast<float>(pan);
                t.monitorMode = static_cast<int>(monitor);
                t.armed = armed != 0;
                QByteArray blob = tq.value(9).toByteArray();
                if (blob.size() % (2 * static_cast<int>(sizeof(float))) != 0) {
                    ok = false;
                    break;
                }
                if (!blob.isEmpty()) {
                    t.samples.resize(static_cast<size_t>(blob.size()) / sizeof(float));
                    std::memcpy(t.samples.data(), blob.constData(), static_cast<size_t>(blob.size()));
                    if (!std::all_of(t.samples.cbegin(), t.samples.cend(), [](float sample) { return std::isfinite(sample); })) {
                        ok = false;
                        break;
                    }
                }
                loadedTracks.append(std::move(t));
            }
            if (tq.lastError().isValid()) ok = false;
            pq.finish();
            tq.finish();
            if (ok) ok = openDb.commit();
            if (!ok) openDb.rollback();
            openDb.close();
        }
    }
    QSqlDatabase::removeDatabase(tmpConn);

    if (!ok) {
        emit errorOccurred(tr("Not a valid Soundcore project (native Audacity projects are not supported): %1").arg(filePath));
        return false;
    }

    // Only stop the current session after the new file has been validated.
    stopRecording();
    stop();
    {
        QMutexLocker locker(&pimpl->mutex);
        pimpl->sampleRate = sr > 0 ? sr : 48000;
        pimpl->projectChannels = ch > 0 ? ch : 2;
        pimpl->tracks = std::move(loadedTracks);
        pimpl->undoStack.clear();
        pimpl->redoStack.clear();
        pimpl->projectPath = filePath;
        ++pimpl->projectGeneration;
        pimpl->savedRevision = ++pimpl->revision;
        pimpl->playheadFrame = 0;
        pimpl->selectedTrack = 0;
        pimpl->selectionStartNorm = pimpl->selectionEndNorm = 0.0;
        pimpl->clipboardSamples.clear();
        pimpl->recomputeDuration();
    }

    emit projectOpened(filePath);
    for (int i = 0; i < trackCount(); ++i) {
        emit trackWaveformChanged(i);
    }
    return true;
}

bool AudacityIntegration::saveProject(const QString& filePath)
{
    QString path;
    {
        QMutexLocker locker(&pimpl->mutex);
        path = filePath.isEmpty() ? pimpl->projectPath : filePath;
    }
    if (path.isEmpty()) {
        QString docs = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
        QDir().mkpath(docs);
        path = docs + "/SoundcoreProject_" + QDateTime::currentDateTime().toString("yyyyMMdd_hhmmss") + ".sceproj";
    }

    QVector<RecTrack> copyTracks;
    quint64 snapshotRevision = 0;
    quint64 snapshotGeneration = 0;
    int sr = 48000;
    int ch = 2;
    {
        QMutexLocker locker(&pimpl->mutex);
        copyTracks = pimpl->tracks;
        snapshotRevision = pimpl->revision;
        snapshotGeneration = pimpl->projectGeneration;
        sr = pimpl->sampleRate;
        ch = pimpl->projectChannels;
    }

    QString tmpConn = QString("AudacitySave_%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    bool ok = false;
    const bool existed = QFileInfo::exists(path);
    {
        QSqlDatabase saveDb = QSqlDatabase::addDatabase("QSQLITE", tmpConn);
        saveDb.setDatabaseName(path);
        if (saveDb.open()) {
            // Never modify an existing unrelated SQLite database or Audacity file.
            ok = (!existed || isSoundcoreProject(saveDb)) && saveDb.transaction();
            if (ok) ok = ensureSchema(saveDb);
            QSqlQuery q(saveDb);
            if (ok) ok = q.exec("PRAGMA application_id = 1396917553");
            if (ok) ok = q.exec("DELETE FROM tracks");
            if (ok) ok = q.exec("DELETE FROM project");
            if (ok) {
                q.prepare("INSERT INTO project (id, sample_rate, channels, created_at, modified_at) VALUES (1, ?, ?, ?, ?)");
                q.addBindValue(sr);
                q.addBindValue(ch);
                QString now = QDateTime::currentDateTime().toString(Qt::ISODate);
                q.addBindValue(now);
                q.addBindValue(now);
                ok = q.exec();
            }

            for (int i = 0; i < copyTracks.size() && ok; ++i) {
                const auto& t = copyTracks[i];
                QSqlQuery tq(saveDb);
                tq.prepare("INSERT INTO tracks (project_id, name, channel_count, input_channel, muted, solo, gain, pan, monitor_mode, armed, sequence_id, audio_blob) "
                           "VALUES (1, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)");
                tq.addBindValue(t.name);
                tq.addBindValue(t.channels);
                tq.addBindValue(t.inputChannel);
                tq.addBindValue(t.muted);
                tq.addBindValue(t.solo);
                tq.addBindValue(t.volume);
                tq.addBindValue(t.pan);
                tq.addBindValue(t.monitorMode);
                tq.addBindValue(t.armed);
                tq.addBindValue(i);
                QByteArray blob;
                if (!t.samples.empty()) {
                    blob = QByteArray(reinterpret_cast<const char*>(t.samples.data()),
                                      static_cast<qsizetype>(t.samples.size() * sizeof(float)));
                }
                tq.addBindValue(blob);
                ok = tq.exec();
            }
            if (ok) ok = saveDb.commit();
            if (!ok) saveDb.rollback();
            saveDb.close();
        }
    }
    QSqlDatabase::removeDatabase(tmpConn);

    if (!ok) {
        emit errorOccurred(tr("Failed to save project: %1").arg(path));
        return false;
    }

    bool sameProject = false;
    {
        QMutexLocker locker(&pimpl->mutex);
        sameProject = pimpl->projectGeneration == snapshotGeneration;
        if (sameProject) {
            pimpl->projectPath = path;
            pimpl->savedRevision = snapshotRevision;
        }
    }
    if (!sameProject) {
        emit errorOccurred(tr("The project changed while saving; the current project was not saved."));
        return false;
    }
    emit projectSaved(path);
    return true;
}

QString AudacityIntegration::currentProjectPath() const
{
    QMutexLocker locker(&pimpl->mutex);
    return pimpl->projectPath;
}

bool AudacityIntegration::isProjectModified() const
{
    QMutexLocker locker(&pimpl->mutex);
    return pimpl->revision != pimpl->savedRevision;
}

int AudacityIntegration::projectSampleRate() const
{
    QMutexLocker locker(&pimpl->mutex);
    return pimpl->sampleRate;
}

int AudacityIntegration::trackCount() const
{
    QMutexLocker locker(&pimpl->mutex);
    return pimpl->tracks.size();
}

bool AudacityIntegration::addTrack(int channels)
{
    if (channels != 1 && channels != 2) {
        emit errorOccurred(tr("Tracks must be mono or stereo."));
        return false;
    }
    int idx = 0;
    {
        QMutexLocker locker(&pimpl->mutex);
        if (pimpl->recording) {
            locker.unlock();
            emit errorOccurred(tr("Stop or pause recording before editing tracks."));
            return false;
        }
        pimpl->pushUndo();
        RecTrack track;
        track.name = tr("Track %1").arg(pimpl->tracks.size() + 1);
        track.channels = channels;
        track.inputChannel = pimpl->tracks.size();
        pimpl->tracks.append(track);
        idx = pimpl->tracks.size() - 1;
    }
    emit trackAdded(idx);
    return true;
}

bool AudacityIntegration::removeTrack(int trackIndex)
{
    {
        QMutexLocker locker(&pimpl->mutex);
        if (trackIndex < 0 || trackIndex >= pimpl->tracks.size())
            return false;
        if (pimpl->recording) {
            locker.unlock();
            emit errorOccurred(tr("Stop or pause recording before editing tracks."));
            return false;
        }
        pimpl->pushUndo();
        pimpl->tracks.removeAt(trackIndex);
        if (trackIndex < pimpl->selectedTrack) --pimpl->selectedTrack;
        if (pimpl->selectedTrack >= pimpl->tracks.size())
            pimpl->selectedTrack = std::max(0, static_cast<int>(pimpl->tracks.size()) - 1);
        pimpl->recomputeDuration();
    }
    emit trackRemoved(trackIndex);
    return true;
}

void AudacityIntegration::setTrackName(int trackIndex, const QString& name)
{
    QMutexLocker locker(&pimpl->mutex);
    if (trackIndex >= 0 && trackIndex < pimpl->tracks.size() && pimpl->tracks[trackIndex].name != name) {
        pimpl->tracks[trackIndex].name = name;
        ++pimpl->revision;
    }
}

QString AudacityIntegration::trackName(int trackIndex) const
{
    QMutexLocker locker(&pimpl->mutex);
    if (trackIndex < 0 || trackIndex >= pimpl->tracks.size()) return QString();
    return pimpl->tracks[trackIndex].name;
}

void AudacityIntegration::setTrackInputChannel(int trackIndex, int inputChannel)
{
    QMutexLocker locker(&pimpl->mutex);
    inputChannel = std::max(0, inputChannel);
    if (trackIndex >= 0 && trackIndex < pimpl->tracks.size() && pimpl->tracks[trackIndex].inputChannel != inputChannel) {
        pimpl->tracks[trackIndex].inputChannel = inputChannel;
        ++pimpl->revision;
    }
}

int AudacityIntegration::trackInputChannel(int trackIndex) const
{
    QMutexLocker locker(&pimpl->mutex);
    if (trackIndex < 0 || trackIndex >= pimpl->tracks.size()) return 0;
    return pimpl->tracks[trackIndex].inputChannel;
}

bool AudacityIntegration::startRecording()
{
    bool autoArmed = false;
    bool noTracks = false;
    bool alreadyPlaying = false;
    {
        QMutexLocker locker(&pimpl->mutex);
        if (pimpl->recording)
            return false;
        bool anyArmed = false;
        for (const auto& track : pimpl->tracks)
            anyArmed |= track.armed;
        noTracks = pimpl->tracks.isEmpty();
        if (!noTracks) {
            pimpl->pushUndo();
            if (!anyArmed) {
                pimpl->tracks[0].armed = true;
                autoArmed = true;
            }
            alreadyPlaying = pimpl->playing;
            ++pimpl->transportVersion;
            pimpl->recording = true;
            pimpl->playing = true;
        }
    }
    if (noTracks) {
        emit errorOccurred(tr("No tracks available for recording"));
        return false;
    }
    if (autoArmed) emit trackArmedChanged(0, true);
    emit recordingStarted();
    if (!alreadyPlaying) emit playbackStarted();
    qInfo() << "Recording started";
    return true;
}

void AudacityIntegration::stopRecording()
{
    int trackCount = 0;
    {
        QMutexLocker locker(&pimpl->mutex);
        if (!pimpl->recording)
            return;
        ++pimpl->transportVersion;
        pimpl->recording = false;
        pimpl->playing = false;
        trackCount = pimpl->tracks.size();
        pimpl->recomputeDuration();
    }
    // Tracks may have been disarmed during capture; refresh them all.
    for (int i = 0; i < trackCount; ++i) emit trackWaveformChanged(i);
    emit recordingStopped();
    emit playbackStopped();
}

void AudacityIntegration::pauseRecording()
{
    if (isRecording()) pause();
}

bool AudacityIntegration::isRecording() const
{
    QMutexLocker locker(&pimpl->mutex);
    return pimpl->recording;
}

void AudacityIntegration::setTrackArmed(int trackIndex, bool armed)
{
    {
        QMutexLocker locker(&pimpl->mutex);
        if (trackIndex < 0 || trackIndex >= pimpl->tracks.size())
            return;
        if (pimpl->tracks[trackIndex].armed != armed) {
            pimpl->tracks[trackIndex].armed = armed;
            ++pimpl->revision;
        }
    }
    emit trackArmedChanged(trackIndex, armed);
}

bool AudacityIntegration::isTrackArmed(int trackIndex) const
{
    QMutexLocker locker(&pimpl->mutex);
    if (trackIndex < 0 || trackIndex >= pimpl->tracks.size()) return false;
    return pimpl->tracks[trackIndex].armed;
}

void AudacityIntegration::play()
{
    bool started = false;
    bool empty = false;
    {
        QMutexLocker locker(&pimpl->mutex);
        if (!pimpl->playing) {
            size_t maxFrames = 0;
            for (const auto& track : pimpl->tracks)
                maxFrames = std::max(maxFrames, track.samples.size() / 2);
            if (maxFrames == 0) {
                empty = true;
            } else {
                if (pimpl->playheadFrame >= maxFrames) pimpl->playheadFrame = 0;
                ++pimpl->transportVersion;
                pimpl->playing = true;
                started = true;
            }
        }
    }
    if (empty) emit errorOccurred(tr("Nothing to play (all tracks are empty)."));
    if (started) emit playbackStarted();
}

void AudacityIntegration::pause()
{
    bool wasPlaying = false;
    bool wasRecording = false;
    int trackCount = 0;
    {
        QMutexLocker locker(&pimpl->mutex);
        wasPlaying = pimpl->playing;
        wasRecording = pimpl->recording;
        if (wasPlaying || wasRecording) {
            ++pimpl->transportVersion;
            pimpl->playing = false;
            pimpl->recording = false;
            if (wasRecording) {
                pimpl->recomputeDuration();
                trackCount = pimpl->tracks.size();
            }
        }
    }
    for (int i = 0; i < trackCount; ++i) emit trackWaveformChanged(i);
    if (wasRecording) emit recordingPaused();
    if (wasPlaying) emit playbackStopped();
}

void AudacityIntegration::stop()
{
    bool wasActive = false;
    bool wasRec = false;
    int trackCount = 0;
    {
        QMutexLocker locker(&pimpl->mutex);
        wasActive = pimpl->playing || pimpl->recording;
        wasRec = pimpl->recording;
        if (wasRec) trackCount = pimpl->tracks.size();
        ++pimpl->transportVersion;
        pimpl->playing = false;
        pimpl->recording = false;
        pimpl->playheadFrame = 0;
        pimpl->recomputeDuration();
    }
    for (int i = 0; i < trackCount; ++i) emit trackWaveformChanged(i);
    if (wasRec) emit recordingStopped();
    if (wasActive) emit playbackStopped();
    emit positionChanged(0.0);
}

void AudacityIntegration::setPosition(double position)
{
    if (!std::isfinite(position)) return;
    position = qBound(0.0, position, 1.0);
    {
        QMutexLocker locker(&pimpl->mutex);
        size_t totalFrames = static_cast<size_t>(pimpl->projectDuration * pimpl->sampleRate);
        pimpl->playheadFrame = static_cast<size_t>(position * totalFrames);
    }
    emit positionChanged(position);
}

double AudacityIntegration::position() const
{
    QMutexLocker locker(&pimpl->mutex);
    if (pimpl->projectDuration <= 0.0 || pimpl->sampleRate <= 0)
        return 0.0;
    return std::clamp((static_cast<double>(pimpl->playheadFrame) / pimpl->sampleRate) / pimpl->projectDuration, 0.0, 1.0);
}

double AudacityIntegration::duration() const
{
    QMutexLocker locker(&pimpl->mutex);
    return pimpl->projectDuration;
}

bool AudacityIntegration::isPlaying() const
{
    QMutexLocker locker(&pimpl->mutex);
    return pimpl->playing;
}

void AudacityIntegration::setTrackMute(int trackIndex, bool muted)
{
    {
        QMutexLocker locker(&pimpl->mutex);
        if (trackIndex < 0 || trackIndex >= pimpl->tracks.size())
            return;
        if (pimpl->tracks[trackIndex].muted != muted) {
            pimpl->tracks[trackIndex].muted = muted;
            ++pimpl->revision;
        }
    }
    emit trackMuteChanged(trackIndex, muted);
}

bool AudacityIntegration::isTrackMuted(int trackIndex) const
{
    QMutexLocker locker(&pimpl->mutex);
    if (trackIndex < 0 || trackIndex >= pimpl->tracks.size()) return false;
    return pimpl->tracks[trackIndex].muted;
}

void AudacityIntegration::setTrackSolo(int trackIndex, bool solo)
{
    {
        QMutexLocker locker(&pimpl->mutex);
        if (trackIndex < 0 || trackIndex >= pimpl->tracks.size())
            return;
        if (pimpl->tracks[trackIndex].solo != solo) {
            pimpl->tracks[trackIndex].solo = solo;
            ++pimpl->revision;
        }
    }
    emit trackSoloChanged(trackIndex, solo);
}

bool AudacityIntegration::isTrackSolo(int trackIndex) const
{
    QMutexLocker locker(&pimpl->mutex);
    if (trackIndex < 0 || trackIndex >= pimpl->tracks.size()) return false;
    return pimpl->tracks[trackIndex].solo;
}

void AudacityIntegration::setTrackMonitor(int trackIndex, int mode)
{
    QMutexLocker locker(&pimpl->mutex);
    mode = qBound(0, mode, 2);
    if (trackIndex >= 0 && trackIndex < pimpl->tracks.size() && pimpl->tracks[trackIndex].monitorMode != mode) {
        pimpl->tracks[trackIndex].monitorMode = mode;
        ++pimpl->revision;
    }
}

int AudacityIntegration::trackMonitor(int trackIndex) const
{
    QMutexLocker locker(&pimpl->mutex);
    if (trackIndex < 0 || trackIndex >= pimpl->tracks.size()) return 1;
    return pimpl->tracks[trackIndex].monitorMode;
}

void AudacityIntegration::setTrackVolume(int trackIndex, float volume)
{
    if (!std::isfinite(volume)) return;
    QMutexLocker locker(&pimpl->mutex);
    volume = qBound(0.0f, volume, 2.0f);
    if (trackIndex >= 0 && trackIndex < pimpl->tracks.size() && pimpl->tracks[trackIndex].volume != volume) {
        pimpl->tracks[trackIndex].volume = volume;
        ++pimpl->revision;
    }
}

float AudacityIntegration::trackVolume(int trackIndex) const
{
    QMutexLocker locker(&pimpl->mutex);
    if (trackIndex < 0 || trackIndex >= pimpl->tracks.size()) return 1.0f;
    return pimpl->tracks[trackIndex].volume;
}

void AudacityIntegration::setTrackPan(int trackIndex, float pan)
{
    if (!std::isfinite(pan)) return;
    QMutexLocker locker(&pimpl->mutex);
    pan = qBound(-1.0f, pan, 1.0f);
    if (trackIndex >= 0 && trackIndex < pimpl->tracks.size() && pimpl->tracks[trackIndex].pan != pan) {
        pimpl->tracks[trackIndex].pan = pan;
        ++pimpl->revision;
    }
}

float AudacityIntegration::trackPan(int trackIndex) const
{
    QMutexLocker locker(&pimpl->mutex);
    if (trackIndex < 0 || trackIndex >= pimpl->tracks.size()) return 0.0f;
    return pimpl->tracks[trackIndex].pan;
}

float AudacityIntegration::trackLevel(int trackIndex) const
{
    QMutexLocker locker(&pimpl->mutex);
    if (trackIndex < 0 || trackIndex >= pimpl->tracks.size()) return 0.0f;
    return pimpl->tracks[trackIndex].lastLevel;
}

void AudacityIntegration::setMasterVolume(float volume)
{
    if (!std::isfinite(volume)) return;
    QMutexLocker locker(&pimpl->mutex);
    pimpl->masterVolume = qBound(0.0f, volume, 2.0f);
}

float AudacityIntegration::masterVolume() const
{
    QMutexLocker locker(&pimpl->mutex);
    return pimpl->masterVolume;
}

bool AudacityIntegration::importAudio(int trackIndex, const QString& filePath, double positionSeconds)
{
    if (!QFileInfo::exists(filePath)) {
        emit errorOccurred(tr("Audio file not found: %1").arg(filePath));
        return false;
    }

    if (!std::isfinite(positionSeconds)) {
        emit errorOccurred(tr("Invalid audio import position."));
        return false;
    }
    int targetSr = 48000;
    quint64 generation = 0;
    QUuid trackId;
    {
        QMutexLocker locker(&pimpl->mutex);
        if (pimpl->recording) {
            locker.unlock();
            emit errorOccurred(tr("Stop or pause recording before editing tracks."));
            return false;
        }
        if (trackIndex < 0 || trackIndex >= pimpl->tracks.size())
            return false;
        targetSr = pimpl->sampleRate;
        generation = pimpl->projectGeneration;
        trackId = pimpl->tracks.at(trackIndex).id;
    }
    const long double frameOffset = static_cast<long double>(std::max(0.0, positionSeconds)) * targetSr;
    const size_t maxFrames = std::vector<float>().max_size() / 2;
    if (frameOffset >= static_cast<long double>(maxFrames)) {
        emit errorOccurred(tr("Audio import position is too large."));
        return false;
    }
    const size_t insertFrame = static_cast<size_t>(frameOffset);

    AudioDecoder::DecodedAudio decoded = AudioDecoder::decodeFile(filePath, targetSr, 2);
    if (!decoded.valid) {
        emit errorOccurred(decoded.error);
        return false;
    }
    if (decoded.samples.size() % 2 != 0 || decoded.samples.size() / 2 > maxFrames - insertFrame ||
        !std::all_of(decoded.samples.cbegin(), decoded.samples.cend(), [](float sample) { return std::isfinite(sample); })) {
        emit errorOccurred(tr("Invalid or oversized audio data in import."));
        return false;
    }

    {
        QMutexLocker locker(&pimpl->mutex);
        if (pimpl->recording) {
            locker.unlock();
            emit errorOccurred(tr("Stop or pause recording before editing tracks."));
            return false;
        }
        if (generation != pimpl->projectGeneration || trackIndex < 0 || trackIndex >= pimpl->tracks.size() ||
            pimpl->tracks.at(trackIndex).id != trackId) {
            locker.unlock();
            emit errorOccurred(tr("Project or target track changed during audio import."));
            return false;
        }
        // Build the result before changing the project or its undo history.
        std::vector<float> merged;
        try {
            merged = pimpl->tracks.at(trackIndex).samples;
            const size_t neededSize = (insertFrame + decoded.samples.size() / 2) * 2;
            if (merged.size() < neededSize) merged.resize(neededSize, 0.0f);
            for (size_t i = 0; i < decoded.samples.size(); ++i)
                merged[insertFrame * 2 + i] = std::clamp(merged[insertFrame * 2 + i] + decoded.samples[i], -1.0f, 1.0f);
        } catch (const std::bad_alloc&) {
            locker.unlock();
            emit errorOccurred(tr("Not enough memory to import audio."));
            return false;
        } catch (const std::length_error&) {
            locker.unlock();
            emit errorOccurred(tr("Audio import is too large."));
            return false;
        }
        pimpl->pushUndo();
        auto& t = pimpl->tracks[trackIndex];
        t.samples = std::move(merged);
        if (t.name.startsWith("Track ") && !decoded.title.isEmpty()) {
            t.name = decoded.title;
        }
        pimpl->recomputeDuration();
    }

    emit trackWaveformChanged(trackIndex);
    qInfo() << "Imported" << filePath << "to track" << trackIndex << "(" << decoded.durationSeconds << "s)";
    return true;
}

QVector<float> AudacityIntegration::getWaveformData(int trackIndex, int startSample, int numSamples)
{
    QMutexLocker locker(&pimpl->mutex);
    if (trackIndex < 0 || trackIndex >= pimpl->tracks.size() || startSample < 0 || numSamples <= 0)
        return {};
    const auto& s = pimpl->tracks[trackIndex].samples;
    size_t startIdx = static_cast<size_t>(startSample) * 2;
    if (startIdx >= s.size()) return {};
    size_t count = std::min(static_cast<size_t>(numSamples) * 2, s.size() - startIdx);
    QVector<float> out(static_cast<int>(count));
    std::copy(s.begin() + startIdx, s.begin() + startIdx + count, out.begin());
    return out;
}

QVector<float> AudacityIntegration::getWaveformPeaks(int trackIndex, int numPeaks)
{
    QMutexLocker locker(&pimpl->mutex);
    if (trackIndex < 0 || trackIndex >= pimpl->tracks.size() || numPeaks <= 0)
        return {};
    return AudioDecoder::computeWaveformPeaks(pimpl->tracks[trackIndex].samples, 2, numPeaks);
}

void AudacityIntegration::setSelectedTrack(int trackIndex)
{
    QMutexLocker locker(&pimpl->mutex);
    if (trackIndex >= 0 && trackIndex < pimpl->tracks.size())
        pimpl->selectedTrack = trackIndex;
}

void AudacityIntegration::setSelection(double start, double end)
{
    if (!std::isfinite(start) || !std::isfinite(end)) return;
    QMutexLocker locker(&pimpl->mutex);
    pimpl->selectionStartNorm = qBound(0.0, std::min(start, end), 1.0);
    pimpl->selectionEndNorm = qBound(0.0, std::max(start, end), 1.0);
}

void AudacityIntegration::setSelection(int trackIndex, double start, double end)
{
    if (!std::isfinite(start) || !std::isfinite(end)) return;
    QMutexLocker locker(&pimpl->mutex);
    if (trackIndex >= 0 && trackIndex < pimpl->tracks.size()) {
        pimpl->selectedTrack = trackIndex;
    }
    pimpl->selectionStartNorm = qBound(0.0, std::min(start, end), 1.0);
    pimpl->selectionEndNorm = qBound(0.0, std::max(start, end), 1.0);
}

void AudacityIntegration::cut()
{
    copy();
    deleteSelection();
}

void AudacityIntegration::copy()
{
    QMutexLocker locker(&pimpl->mutex);
    if (pimpl->selectedTrack < 0 || pimpl->selectedTrack >= pimpl->tracks.size())
        return;
    const auto& s = pimpl->tracks[pimpl->selectedTrack].samples;
    size_t totalFrames = s.size() / 2;
    if (totalFrames == 0) return;

    size_t fStart = static_cast<size_t>(pimpl->selectionStartNorm * totalFrames);
    size_t fEnd = static_cast<size_t>(pimpl->selectionEndNorm * totalFrames);
    if (fEnd <= fStart) {
        fStart = 0;
        fEnd = totalFrames;
    }
    pimpl->clipboardSamples.assign(s.begin() + fStart * 2, s.begin() + fEnd * 2);
}

void AudacityIntegration::paste()
{
    int trackIdx = -1;
    {
        QMutexLocker locker(&pimpl->mutex);
        if (pimpl->recording) {
            locker.unlock();
            emit errorOccurred(tr("Stop or pause recording before editing tracks."));
            return;
        }
        if (pimpl->clipboardSamples.empty() || pimpl->selectedTrack < 0 || pimpl->selectedTrack >= pimpl->tracks.size())
            return;
        pimpl->pushUndo();
        trackIdx = pimpl->selectedTrack;
        auto& s = pimpl->tracks[trackIdx].samples;
        size_t insertPos = std::min(pimpl->playheadFrame * 2, s.size());
        s.insert(s.begin() + insertPos, pimpl->clipboardSamples.begin(), pimpl->clipboardSamples.end());
        pimpl->recomputeDuration();
    }
    if (trackIdx >= 0) emit trackWaveformChanged(trackIdx);
}

void AudacityIntegration::deleteSelection()
{
    int trackIdx = -1;
    {
        QMutexLocker locker(&pimpl->mutex);
        if (pimpl->recording) {
            locker.unlock();
            emit errorOccurred(tr("Stop or pause recording before editing tracks."));
            return;
        }
        if (pimpl->selectedTrack < 0 || pimpl->selectedTrack >= pimpl->tracks.size())
            return;
        trackIdx = pimpl->selectedTrack;
        size_t totalFrames = pimpl->tracks.at(trackIdx).samples.size() / 2;
        if (totalFrames == 0) return;
        size_t fStart = static_cast<size_t>(pimpl->selectionStartNorm * totalFrames);
        size_t fEnd = static_cast<size_t>(pimpl->selectionEndNorm * totalFrames);
        if (fEnd <= fStart) return;
        pimpl->pushUndo();
        auto& s = pimpl->tracks[trackIdx].samples; // detach after snapshot
        s.erase(s.begin() + fStart * 2, s.begin() + fEnd * 2);
        pimpl->recomputeDuration();
    }
    if (trackIdx >= 0) emit trackWaveformChanged(trackIdx);
}

void AudacityIntegration::splitClip(int trackIndex, double position)
{
    Q_UNUSED(trackIndex);
    Q_UNUSED(position);
    emit errorOccurred(tr("Clip splitting is not supported yet; the track was not changed."));
}

void AudacityIntegration::joinClips(int trackIndex)
{
    Q_UNUSED(trackIndex);
    emit errorOccurred(tr("Clip joining is not supported yet; the track was not changed."));
}

bool AudacityIntegration::undo()
{
    int count = 0;
    {
        QMutexLocker locker(&pimpl->mutex);
        if (pimpl->recording) {
            locker.unlock();
            emit errorOccurred(tr("Stop or pause recording before editing tracks."));
            return false;
        }
        if (pimpl->undoStack.isEmpty())
            return false;
        UndoSnapshot cur;
        cur.tracks = pimpl->tracks;
        cur.duration = pimpl->projectDuration;
        pimpl->redoStack.append(std::move(cur));

        UndoSnapshot prev = std::move(pimpl->undoStack.last());
        pimpl->undoStack.removeLast();
        pimpl->restoreTracks(std::move(prev.tracks));
        ++pimpl->revision;
        count = pimpl->tracks.size();
    }
    emit tracksRestored();
    for (int i = 0; i < count; ++i) emit trackWaveformChanged(i);
    return true;
}

bool AudacityIntegration::redo()
{
    int count = 0;
    {
        QMutexLocker locker(&pimpl->mutex);
        if (pimpl->recording) {
            locker.unlock();
            emit errorOccurred(tr("Stop or pause recording before editing tracks."));
            return false;
        }
        if (pimpl->redoStack.isEmpty())
            return false;
        UndoSnapshot cur;
        cur.tracks = pimpl->tracks;
        cur.duration = pimpl->projectDuration;
        pimpl->undoStack.append(std::move(cur));

        UndoSnapshot next = std::move(pimpl->redoStack.last());
        pimpl->redoStack.removeLast();
        pimpl->restoreTracks(std::move(next.tracks));
        ++pimpl->revision;
        count = pimpl->tracks.size();
    }
    emit tracksRestored();
    for (int i = 0; i < count; ++i) emit trackWaveformChanged(i);
    return true;
}

bool AudacityIntegration::canUndo() const
{
    QMutexLocker locker(&pimpl->mutex);
    return !pimpl->recording && !pimpl->undoStack.isEmpty();
}

bool AudacityIntegration::canRedo() const
{
    QMutexLocker locker(&pimpl->mutex);
    return !pimpl->recording && !pimpl->redoStack.isEmpty();
}

QStringList AudacityIntegration::availableEffects() const
{
    return QStringList()
        << "Normalize" << "Amplify" << "Fade In" << "Fade Out"
        << "Low Pass Filter" << "High Pass Filter"
        << "Delay" << "Reverb" << "Compressor"
        << "Distortion" << "Bitcrusher" << "Noise Reduction";
}

bool AudacityIntegration::applyEffect(int trackIndex, const QString& effectName, const QMap<QString, QVariant>& parameters)
{
    return applyEffectInternal(trackIndex, false, effectName, parameters);
}

bool AudacityIntegration::applyEffectToSelection(const QString& effectName, const QMap<QString, QVariant>& parameters)
{
    return applyEffectInternal(-1, true, effectName, parameters);
}

bool AudacityIntegration::applyEffectInternal(int trackIndex, bool selection,
                                              const QString& effectName,
                                              const QMap<QString, QVariant>& parameters)
{
    if (!availableEffects().contains(effectName)) {
        emit errorOccurred(tr("Unsupported recording effect: %1").arg(effectName));
        return false;
    }
    const QString invalid = invalidEffectParameter(effectName, parameters);
    if (!invalid.isEmpty()) {
        emit errorOccurred(tr("Invalid parameter for %1: %2").arg(effectName, invalid));
        return false;
    }
    QString error;
    {
        QMutexLocker locker(&pimpl->mutex);
        if (pimpl->recording) {
            locker.unlock();
            emit errorOccurred(tr("Stop or pause recording before editing tracks."));
            return false;
        }
        if (selection) trackIndex = pimpl->selectedTrack;
        if (trackIndex < 0 || trackIndex >= pimpl->tracks.size()) return false;
        const auto& samples = pimpl->tracks.at(trackIndex).samples;
        const size_t totalFrames = samples.size() / 2;
        if (totalFrames == 0) return false;
        size_t start = selection ? static_cast<size_t>(pimpl->selectionStartNorm * totalFrames) : 0;
        size_t end = selection ? static_cast<size_t>(pimpl->selectionEndNorm * totalFrames) : totalFrames;
        if (end <= start) { start = 0; end = totalFrames; }
        try {
            // Compute and validate the entire result before changing audio or
            // history. Extreme but finite project samples can still overflow.
            auto result = samples;
            applySimpleEffectToRange(result, start, end, pimpl->sampleRate, effectName, parameters);
            if (!std::all_of(result.cbegin(), result.cend(), [](float value) { return std::isfinite(value); })) {
                error = tr("Effect produced invalid audio; the track was not changed.");
            } else {
                auto editedTracks = pimpl->tracks;
                editedTracks[trackIndex].samples = std::move(result);
                pimpl->pushUndo();
                pimpl->tracks = std::move(editedTracks);
            }
        } catch (const std::bad_alloc&) {
            error = tr("Not enough memory to apply the effect.");
        } catch (const std::length_error&) {
            error = tr("Effect output is too large.");
        }
    }
    if (!error.isEmpty()) {
        emit errorOccurred(error);
        return false;
    }
    emit trackWaveformChanged(trackIndex);
    return true;
}

bool AudacityIntegration::exportAudio(const QString& filePath, const QString& format, int sampleRate, int bitDepth)
{
    // AudioEncoder truncates its destination. Never allow an export to replace
    // the current project, including a symlink or hard link to that file.
    if (AudioFileSafety::sameFile(currentProjectPath(), filePath)) {
        emit errorOccurred(tr("Cannot export audio over the current project file."));
        return false;
    }
    std::vector<float> mixdown;
    int sr = 48000;
    int sourceRate = 48000;
    {
        QMutexLocker locker(&pimpl->mutex);
        sourceRate = pimpl->sampleRate;
        sr = sampleRate > 0 ? sampleRate : sourceRate;
        size_t maxFrames = 0;
        bool anySolo = false;
        for (const auto& t : pimpl->tracks) {
            if (t.solo) anySolo = true;
            maxFrames = std::max(maxFrames, t.samples.size() / 2);
        }
        if (maxFrames == 0) {
            // Direct error handlers may query the project; never emit under
            // the project mutex or those handlers will deadlock.
            locker.unlock();
            emit errorOccurred(tr("Nothing to export (all tracks are empty)"));
            return false;
        }
        mixdown.assign(maxFrames * 2, 0.0f);
        // Match the live mixer's wider accumulation without allocating a
        // second project-sized buffer. Finite float samples and gains cannot
        // overflow double even when many tracks contribute.
        constexpr size_t blockFrames = 1024;
        std::array<double, blockFrames * 2> block{};
        for (size_t start = 0; start < maxFrames;) {
            const size_t count = std::min(blockFrames, maxFrames - start);
            std::fill(block.begin(), block.begin() + count * 2, 0.0);
            for (const auto& t : pimpl->tracks) {
                if (t.muted || (anySolo && !t.solo)) continue;
                double panAngle = (static_cast<double>(t.pan) + 1.0) * 0.5 * (M_PI * 0.5);
                float gainL = t.volume * static_cast<float>(std::cos(panAngle)) * std::sqrt(2.0f);
                float gainR = t.volume * static_cast<float>(std::sin(panAngle)) * std::sqrt(2.0f);
                const size_t tFrames = t.samples.size() / 2;
                if (start >= tFrames) continue;
                const size_t available = std::min(count, tFrames - start);
                for (size_t f = 0; f < available; ++f) {
                    block[f * 2] += static_cast<double>(t.samples[(start + f) * 2]) * gainL;
                    block[f * 2 + 1] += static_cast<double>(t.samples[(start + f) * 2 + 1]) * gainR;
                }
            }
            for (size_t i = 0; i < count * 2; ++i)
                mixdown[start * 2 + i] = static_cast<float>(std::tanh(block[i] * pimpl->masterVolume));
            start += count;
        }
    }

    // The mixdown contains project-rate samples; changing only the encoder's
    // sample-rate metadata changes pitch and duration instead of resampling.
    if (sr != sourceRate) {
        const size_t inputFrames = mixdown.size() / 2;
        const double estimated = std::ceil(static_cast<double>(inputFrames) * sr / sourceRate) + 64;
        if (!std::isfinite(estimated) || estimated > static_cast<double>(mixdown.max_size() / 2)) {
            emit errorOccurred(tr("Requested export sample rate produces an output that is too large"));
            return false;
        }
        const size_t capacity = static_cast<size_t>(estimated);
        std::vector<float> converted(capacity * 2);
        size_t inputDone = 0;
        size_t outputDone = 0;
        soxr_io_spec_t io = soxr_io_spec(SOXR_FLOAT32_I, SOXR_FLOAT32_I);
        soxr_error_t error = soxr_oneshot(sourceRate, sr, 2, mixdown.data(), inputFrames, &inputDone,
                                          converted.data(), capacity, &outputDone, &io, nullptr, nullptr);
        if (error || inputDone != inputFrames) {
            emit errorOccurred(tr("Could not resample export audio: %1").arg(error ? QString::fromUtf8(error) : tr("incomplete conversion")));
            return false;
        }
        converted.resize(outputDone * 2);
        mixdown.swap(converted);
    }

    QString err;
    int bd = bitDepth > 0 ? bitDepth : 16;
    if (!AudioEncoder::encodeBuffer(filePath, format, mixdown, sr, 2, bd, &err)) {
        emit errorOccurred(err);
        return false;
    }

    qInfo() << "Exported mixdown to" << filePath << "format" << format;
    return true;
}

QStringList AudacityIntegration::supportedExportFormats() const
{
    return QStringList() << "WAV" << "FLAC" << "MP3" << "OGG" << "AIFF" << "M4A";
}

void AudacityIntegration::setupMixcastRecording()
{
    QStringList trackNames = {
        "Mic 1", "Mic 2", "Mic 3", "Mic 4",
        "USB In 1", "USB In 2", "Bluetooth", "Soundpad 1",
        "Soundpad 2", "Soundpad 3", "Soundpad 4",
        "Line In", "Mix-Minus L", "Mix-Minus R"
    };

    {
        QMutexLocker locker(&pimpl->mutex);
        // Only initialize a pristine, unnamed session. Empty tracks can still
        // contain unsaved names, routing, mixer settings, or editing history.
        bool anyAudio = false;
        for (const auto& t : pimpl->tracks) {
            if (!t.samples.empty()) {
                anyAudio = true;
                break;
            }
        }
        if (anyAudio || !pimpl->projectPath.isEmpty() || pimpl->recording ||
            pimpl->revision != pimpl->savedRevision)
            return;

        pimpl->undoStack.clear();
        pimpl->redoStack.clear();
        pimpl->selectedTrack = 0;
        pimpl->selectionStartNorm = pimpl->selectionEndNorm = 0.0;
        const bool wasClean = pimpl->revision == pimpl->savedRevision;
        pimpl->tracks.clear();
        ++pimpl->revision;
        if (wasClean) pimpl->savedRevision = pimpl->revision;
        for (int i = 0; i < trackNames.size(); ++i) {
            RecTrack track;
            track.name = trackNames[i];
            track.channels = 1;
            track.inputChannel = i;
            track.armed = (i < 4); // Arm Mic 1-4 by default
            pimpl->tracks.append(track);
        }
        pimpl->recomputeDuration();
    }

    emit projectCreated("");
    qInfo() << "Mixcast 4 recording setup complete: 14 tracks created";
}

void AudacityIntegration::clearLiveMonitorMeters()
{
    int count = 0;
    {
        QMutexLocker locker(&pimpl->mutex);
        pimpl->monitoring = false;
        count = pimpl->tracks.size();
        for (auto& track : pimpl->tracks) track.lastLevel = 0.0f;
        pimpl->masterL.store(0.0f, std::memory_order_relaxed);
        pimpl->masterR.store(0.0f, std::memory_order_relaxed);
    }
    for (int i = 0; i < count; ++i) emit levelMeterUpdate(i, 0.0f);
    emit masterLevelsChanged(0.0f, 0.0f);
}

void AudacityIntegration::processAudio(const float* input, int inChannels, float* output, int outChannels, int frames, double sampleRate)
{
    processAudioInternal(input, inChannels, output, outChannels, frames, sampleRate, false);
}

void AudacityIntegration::processAudioInternal(const float* input, int inChannels, float* output, int outChannels, int frames, double sampleRate, bool checkMode)
{
    if (frames <= 0)
        return;

    QMutexLocker locker(&pimpl->mutex);
    // The transition publishes its mode before clearing meters under this same
    // mutex, so an in-flight callback cannot restore readings after the clear.
    if (checkMode && AudioEngine::instance().getMode() != AudioEngine::Mode::Recording)
        return;
    const bool transportActive = pimpl->playing || pimpl->recording;
    pimpl->monitoring = false;
    if (!transportActive) {
        for (auto& track : pimpl->tracks) track.lastLevel = 0.0f;
        bool anySolo = false, hasMonitor = false;
        for (const auto& track : pimpl->tracks) anySolo |= track.solo;
        if (input && inChannels > 0 && output && outChannels > 0) {
            for (const auto& track : pimpl->tracks) {
                hasMonitor |= track.monitorMode == 2 && !track.muted && (!anySolo || track.solo) &&
                              track.inputChannel >= 0 && track.inputChannel < inChannels &&
                              (track.channels != 2 || track.inputChannel < inChannels - 1);
            }
        }
        if (!hasMonitor) {
            pimpl->masterL.store(0.0f, std::memory_order_relaxed);
            pimpl->masterR.store(0.0f, std::memory_order_relaxed);
            return;
        }
    }

    QString problem;
    if (transportActive && (!std::isfinite(sampleRate) || std::abs(sampleRate - pimpl->sampleRate) > 0.5)) {
        problem = tr("Recording project rate (%1 Hz) does not match the audio device rate (%2 Hz). Change the audio device rate before continuing.")
                      .arg(pimpl->sampleRate).arg(sampleRate);
    } else if (pimpl->recording) {
        if (!input || inChannels <= 0) {
            problem = tr("Recording stopped: no audio input is available.");
        } else {
            for (int i = 0; i < pimpl->tracks.size(); ++i) {
                const auto& track = pimpl->tracks[i];
                if (track.armed && (track.inputChannel < 0 || track.inputChannel >= inChannels ||
                    (track.channels == 2 && track.inputChannel >= inChannels - 1))) {
                    problem = tr("Recording stopped: track %1 requires an unavailable input channel.").arg(i + 1);
                    break;
                }
            }
        }
    }
    if (!problem.isEmpty()) {
        const bool wasRecording = pimpl->recording;
        QVector<int> armed;
        if (wasRecording) {
            for (int i = 0; i < pimpl->tracks.size(); ++i)
                if (pimpl->tracks[i].armed) armed.append(i);
            pimpl->recomputeDuration();
        }
        pimpl->recording = false;
        pimpl->playing = false;
        const quint64 version = ++pimpl->transportVersion;
        locker.unlock();
        // This callback may run on PortAudio's thread; notify the UI on the
        // object's thread and discard stale notifications after a restart.
        QMetaObject::invokeMethod(this, [this, problem, armed, wasRecording, version]() {
            {
                QMutexLocker guard(&pimpl->mutex);
                if (version != pimpl->transportVersion) return;
            }
            for (int i : armed) emit trackWaveformChanged(i);
            if (wasRecording) emit recordingStopped();
            emit playbackStopped();
            emit errorOccurred(problem);
        }, Qt::QueuedConnection);
        return;
    }

    // 1. Capture incoming audio into armed tracks if recording
    if (pimpl->recording) {
        ++pimpl->revision;
        size_t writeStart = pimpl->playheadFrame;
        size_t neededSamples = (writeStart + static_cast<size_t>(frames)) * 2;
        for (int ti = 0; ti < pimpl->tracks.size(); ++ti) {
            auto& t = pimpl->tracks[ti];
            if (!t.armed) continue;
            if (t.samples.size() < neededSamples) {
                t.samples.resize(neededSamples, 0.0f);
            }
            double peakSq = 0.0;
            if (input && inChannels > 0) {
                int chL = t.inputChannel < inChannels ? t.inputChannel : 0;
                int chR = (t.channels == 2 && chL + 1 < inChannels) ? chL + 1 : chL;
                for (int f = 0; f < frames; ++f) {
                    float sL = input[f * inChannels + chL];
                    float sR = input[f * inChannels + chR];
                    if (!std::isfinite(sL)) sL = 0.0f;
                    if (!std::isfinite(sR)) sR = 0.0f;
                    t.samples[(writeStart + f) * 2] = sL;
                    t.samples[(writeStart + f) * 2 + 1] = sR;
                    peakSq += static_cast<double>(sL) * sL + static_cast<double>(sR) * sR;
                }
            }
            t.lastLevel = static_cast<float>(std::min(1.0, std::sqrt(peakSq / (2.0 * frames))));
        }
    }

    // 2. Playback non-muted tracks (and live monitoring for armed tracks)
    if (output && outChannels > 0) {
        bool anySolo = false;
        for (const auto& t : pimpl->tracks) {
            if (t.solo) anySolo = true;
        }

        double sumL = 0.0, sumR = 0.0;
        float mv = pimpl->masterVolume;

        for (int f = 0; f < frames; ++f) {
            double mixL = 0.0, mixR = 0.0;
            size_t curFrame = pimpl->playheadFrame + static_cast<size_t>(f);

            for (int ti = 0; ti < pimpl->tracks.size(); ++ti) {
                auto& t = pimpl->tracks[ti];
                if (t.muted) continue;
                if (anySolo && !t.solo) continue;

                double panAngle = (static_cast<double>(t.pan) + 1.0) * 0.5 * (M_PI * 0.5);
                float gainL = t.volume * static_cast<float>(std::cos(panAngle)) * std::sqrt(2.0f);
                float gainR = t.volume * static_cast<float>(std::sin(panAngle)) * std::sqrt(2.0f);

                // Never play stored audio while stopped or re-play samples
                // just captured in this block on an armed recording track.
                const bool hasSample = pimpl->playing && !(pimpl->recording && t.armed) &&
                                       curFrame * 2 + 1 < t.samples.size();
                if (hasSample) {
                    float sL = t.samples[curFrame * 2];
                    float sR = t.samples[curFrame * 2 + 1];
                    mixL += static_cast<double>(sL) * gainL;
                    mixR += static_cast<double>(sR) * gainR;
                    if (f == frames - 1) {
                        const double level = 0.5 * (std::abs(static_cast<double>(sL)) +
                                                    std::abs(static_cast<double>(sR))) * t.volume;
                        t.lastLevel = static_cast<float>(std::min(1.0, level));
                    }
                }
                const bool monitor = t.monitorMode == 2 ||
                                     (t.monitorMode == 1 && transportActive && t.armed && !hasSample);
                if (monitor && input && inChannels > 0 && t.inputChannel >= 0 && t.inputChannel < inChannels &&
                    (t.channels != 2 || t.inputChannel < inChannels - 1)) {
                    int chL = t.inputChannel;
                    int chR = t.channels == 2 ? chL + 1 : chL;
                    const float rawL = input[f * inChannels + chL];
                    const float rawR = input[f * inChannels + chR];
                    const float left = std::isfinite(rawL) ? rawL : 0.0f;
                    const float right = std::isfinite(rawR) ? rawR : 0.0f;
                    mixL += static_cast<double>(left) * gainL;
                    mixR += static_cast<double>(right) * gainR;
                    pimpl->monitoring = true;
                    if (!transportActive) {
                        const float peak = std::max(std::min(std::abs(left), 1.0f), std::min(std::abs(right), 1.0f));
                        t.lastLevel = std::max(t.lastLevel, peak * t.volume);
                    }
                }
            }

            mixL = std::tanh(mixL * mv);
            mixR = std::tanh(mixR * mv);
            sumL += static_cast<double>(mixL) * mixL;
            sumR += static_cast<double>(mixR) * mixR;

            if (outChannels == 1)
                output[f] += 0.5f * (mixL + mixR);
            else {
                output[f * outChannels] += mixL;
                output[f * outChannels + 1] += mixR;
            }
        }

        pimpl->masterL.store(static_cast<float>(std::sqrt(sumL / frames)), std::memory_order_relaxed);
        pimpl->masterR.store(static_cast<float>(std::sqrt(sumR / frames)), std::memory_order_relaxed);
    } else {
        // Input-only streams cannot produce a master output level. Do not
        // re-emit readings left by an earlier output-capable stream.
        pimpl->masterL.store(0.0f, std::memory_order_relaxed);
        pimpl->masterR.store(0.0f, std::memory_order_relaxed);
    }

    if (pimpl->recording) {
        pimpl->playheadFrame += static_cast<size_t>(frames);
        pimpl->recomputeDuration();
    } else if (pimpl->playing) {
        size_t maxFrames = 0;
        for (const auto& t : pimpl->tracks)
            maxFrames = std::max(maxFrames, t.samples.size() / 2);
        if (pimpl->playheadFrame >= maxFrames ||
            static_cast<size_t>(frames) >= maxFrames - pimpl->playheadFrame) {
            pimpl->playheadFrame = maxFrames;
            pimpl->playing = false;
            const quint64 version = ++pimpl->transportVersion;
            locker.unlock();
            QMetaObject::invokeMethod(this, [this, version]() {
                {
                    QMutexLocker guard(&pimpl->mutex);
                    if (version != pimpl->transportVersion) return;
                }
                emit positionChanged(position());
                emit playbackStopped();
            }, Qt::QueuedConnection);
        } else {
            pimpl->playheadFrame += static_cast<size_t>(frames);
        }
    }
}
