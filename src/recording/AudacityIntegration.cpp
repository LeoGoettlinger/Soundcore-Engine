#include "AudacityIntegration.h"
#include <QDebug>
#include <QFile>
#include <QDir>
#include <QStandardPaths>
#include <QDateTime>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>

struct AudacityIntegration::Impl {
    bool initialized = false;
    QString projectPath;
    int sampleRate = 48000;
    int projectChannels = 2;

    struct Track {
        QString name;
        bool armed = false;
        bool muted = false;
        bool solo = false;
        int monitorMode = 1; // 0=Off, 1=Auto, 2=On
        float volume = 1.0f;
        float pan = 0.0f;
        int channels = 1;
        // In real implementation: QVector<AudioClip> clips;
    };

    QVector<Track> tracks;
    bool recording = false;
    bool playing = false;
    double playheadPosition = 0.0;
    double projectDuration = 0.0; // seconds

    // Database for AUP3 project format
    QSqlDatabase db;
};

AudacityIntegration::AudacityIntegration(QObject* parent)
    : QObject(parent), pimpl(std::make_unique<Impl>())
{
}

AudacityIntegration::~AudacityIntegration()
{
    shutdown();
}

bool AudacityIntegration::initialize()
{
    if (pimpl->initialized)
        return true;

    qInfo() << "Initializing Audacity integration...";

    // Initialize SQLite for AUP3 project format
    pimpl->db = QSqlDatabase::addDatabase("QSQLITE", "AudacityProject");
    pimpl->db.setDatabaseName(":memory:"); // In-memory for now, file-based when saving

    if (!pimpl->db.open()) {
        qCritical() << "Failed to open SQLite database:" << pimpl->db.lastError().text();
        return false;
    }

    // Create AUP3 schema tables (simplified)
    QSqlQuery query(pimpl->db);
    query.exec(R"(
        CREATE TABLE IF NOT EXISTS project (
            id INTEGER PRIMARY KEY,
            sample_rate INTEGER NOT NULL,
            channels INTEGER NOT NULL,
            created_at TEXT NOT NULL,
            modified_at TEXT NOT NULL
        )
    )");

    query.exec(R"(
        CREATE TABLE IF NOT EXISTS tracks (
            id INTEGER PRIMARY KEY,
            project_id INTEGER NOT NULL,
            name TEXT NOT NULL,
            channel_count INTEGER NOT NULL DEFAULT 1,
            muted BOOLEAN NOT NULL DEFAULT 0,
            solo BOOLEAN NOT NULL DEFAULT 0,
            gain REAL NOT NULL DEFAULT 1.0,
            pan REAL NOT NULL DEFAULT 0.0,
            monitor_mode INTEGER NOT NULL DEFAULT 1,
            armed BOOLEAN NOT NULL DEFAULT 0,
            sequence_id INTEGER NOT NULL,
            FOREIGN KEY(project_id) REFERENCES project(id)
        )
    )");

    query.exec(R"(
        CREATE TABLE IF NOT EXISTS clips (
            id INTEGER PRIMARY KEY,
            track_id INTEGER NOT NULL,
            sequence_id INTEGER NOT NULL,
            file_path TEXT,
            start_offset REAL NOT NULL DEFAULT 0,
            end_offset REAL NOT NULL DEFAULT 0,
            track_offset REAL NOT NULL DEFAULT 0,
            is_muted BOOLEAN NOT NULL DEFAULT 0,
            FOREIGN KEY(track_id) REFERENCES tracks(id)
        )
    )");

    // Initialize with empty project
    createProject();

    pimpl->initialized = true;
    qInfo() << "Audacity integration initialized";
    return true;
}

void AudacityIntegration::shutdown()
{
    if (!pimpl->initialized)
        return;

    stopRecording();
    stop();

    if (pimpl->db.isOpen()) {
        pimpl->db.close();
    }
    QSqlDatabase::removeDatabase("AudacityProject");

    pimpl->initialized = false;
    qInfo() << "Audacity integration shutdown";
}

bool AudacityIntegration::createProject(int sampleRate, int channels)
{
    pimpl->sampleRate = sampleRate;
    pimpl->projectChannels = channels;
    pimpl->tracks.clear();
    pimpl->projectPath.clear();
    pimpl->projectDuration = 0.0;
    pimpl->playheadPosition = 0.0;

    // Create default stereo track
    addTrack(2);

    // Save to database
    QSqlQuery query(pimpl->db);
    query.prepare("INSERT INTO project (sample_rate, channels, created_at, modified_at) VALUES (?, ?, ?, ?)");
    query.addBindValue(sampleRate);
    query.addBindValue(channels);
    query.addBindValue(QDateTime::currentDateTime().toString(Qt::ISODate));
    query.addBindValue(QDateTime::currentDateTime().toString(Qt::ISODate));
    query.exec();

    emit projectCreated("");
    return true;
}

bool AudacityIntegration::openProject(const QString& filePath)
{
    QFile file(filePath);
    if (!file.exists()) {
        emit errorOccurred(tr("Project file not found: %1").arg(filePath));
        return false;
    }

    // TODO: Implement AUP3 file reading
    // For now, just create new project
    createProject();
    pimpl->projectPath = filePath;
    emit projectOpened(filePath);
    return true;
}

bool AudacityIntegration::saveProject(const QString& filePath)
{
    QString path = filePath.isEmpty() ? pimpl->projectPath : filePath;
    if (path.isEmpty()) {
        path = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) +
               "/SoundcoreProject_" + QDateTime::currentDateTime().toString("yyyyMMdd_hhmmss") + ".aup3";
    }

    // TODO: Implement AUP3 file writing (SQLite database copy)
    // For now, just update path
    pimpl->projectPath = path;

    emit projectSaved(path);
    return true;
}

QString AudacityIntegration::currentProjectPath() const
{
    return pimpl->projectPath;
}

int AudacityIntegration::trackCount() const
{
    return pimpl->tracks.size();
}

bool AudacityIntegration::addTrack(int channels)
{
    Impl::Track track;
    track.name = tr("Track %1").arg(pimpl->tracks.size() + 1);
    track.channels = channels;
    pimpl->tracks.append(track);

    // Insert into database
    QSqlQuery query(pimpl->db);
    query.prepare("INSERT INTO tracks (project_id, name, channel_count, sequence_id) VALUES (1, ?, ?, ?)");
    query.addBindValue(track.name);
    query.addBindValue(channels);
    query.addBindValue(pimpl->tracks.size() - 1);
    query.exec();

    emit trackAdded(pimpl->tracks.size() - 1);
    return true;
}

bool AudacityIntegration::removeTrack(int trackIndex)
{
    if (trackIndex < 0 || trackIndex >= pimpl->tracks.size())
        return false;

    pimpl->tracks.removeAt(trackIndex);

    // Update database
    QSqlQuery query(pimpl->db);
    query.prepare("DELETE FROM tracks WHERE sequence_id = ?");
    query.addBindValue(trackIndex);
    query.exec();

    emit trackRemoved(trackIndex);
    return true;
}

void AudacityIntegration::setTrackName(int trackIndex, const QString& name)
{
    if (trackIndex < 0 || trackIndex >= pimpl->tracks.size())
        return;

    pimpl->tracks[trackIndex].name = name;

    QSqlQuery query(pimpl->db);
    query.prepare("UPDATE tracks SET name = ? WHERE sequence_id = ?");
    query.addBindValue(name);
    query.addBindValue(trackIndex);
    query.exec();
}

QString AudacityIntegration::trackName(int trackIndex) const
{
    if (trackIndex < 0 || trackIndex >= pimpl->tracks.size())
        return QString();
    return pimpl->tracks[trackIndex].name;
}

bool AudacityIntegration::startRecording()
{
    if (pimpl->recording)
        return false;

    // Check if any track is armed
    bool anyArmed = false;
    for (const auto& track : pimpl->tracks) {
        if (track.armed) {
            anyArmed = true;
            break;
        }
    }

    if (!anyArmed) {
        emit errorOccurred(tr("No tracks armed for recording"));
        return false;
    }

    pimpl->recording = true;
    pimpl->playing = true;
    pimpl->playheadPosition = 0.0;

    // In real implementation: start PortAudio recording callback
    // Write to block files per track

    emit recordingStarted();
    qInfo() << "Recording started on" << pimpl->tracks.size() << "tracks";
    return true;
}

void AudacityIntegration::stopRecording()
{
    if (!pimpl->recording)
        return;

    pimpl->recording = false;
    pimpl->playing = false;

    // In real implementation: stop PortAudio recording, finalize block files

    emit recordingStopped();
    qInfo() << "Recording stopped";
}

void AudacityIntegration::pauseRecording()
{
    if (!pimpl->recording)
        return;

    pimpl->recording = false;
    emit recordingPaused();
}

bool AudacityIntegration::isRecording() const
{
    return pimpl->recording;
}

void AudacityIntegration::setTrackArmed(int trackIndex, bool armed)
{
    if (trackIndex < 0 || trackIndex >= pimpl->tracks.size())
        return;

    pimpl->tracks[trackIndex].armed = armed;

    QSqlQuery query(pimpl->db);
    query.prepare("UPDATE tracks SET armed = ? WHERE sequence_id = ?");
    query.addBindValue(armed);
    query.addBindValue(trackIndex);
    query.exec();

    emit trackArmedChanged(trackIndex, armed);
}

bool AudacityIntegration::isTrackArmed(int trackIndex) const
{
    if (trackIndex < 0 || trackIndex >= pimpl->tracks.size())
        return false;
    return pimpl->tracks[trackIndex].armed;
}

void AudacityIntegration::play()
{
    if (pimpl->playing)
        return;

    pimpl->playing = true;
    // In real implementation: start playback from playheadPosition
    emit playbackStarted();
}

void AudacityIntegration::pause()
{
    if (!pimpl->playing)
        return;

    pimpl->playing = false;
    emit playbackStopped();
}

void AudacityIntegration::stop()
{
    if (!pimpl->playing && !pimpl->recording)
        return;

    pimpl->playing = false;
    pimpl->recording = false;
    pimpl->playheadPosition = 0.0;
    emit playbackStopped();
}

void AudacityIntegration::setPosition(double position)
{
    position = qBound(0.0, position, 1.0);
    pimpl->playheadPosition = position * pimpl->projectDuration;
    emit positionChanged(position);
}

double AudacityIntegration::position() const
{
    if (pimpl->projectDuration <= 0.0)
        return 0.0;
    return pimpl->playheadPosition / pimpl->projectDuration;
}

double AudacityIntegration::duration() const
{
    return pimpl->projectDuration;
}

bool AudacityIntegration::isPlaying() const
{
    return pimpl->playing;
}

void AudacityIntegration::setTrackMute(int trackIndex, bool muted)
{
    if (trackIndex < 0 || trackIndex >= pimpl->tracks.size())
        return;

    pimpl->tracks[trackIndex].muted = muted;

    QSqlQuery query(pimpl->db);
    query.prepare("UPDATE tracks SET muted = ? WHERE sequence_id = ?");
    query.addBindValue(muted);
    query.addBindValue(trackIndex);
    query.exec();

    emit trackMuteChanged(trackIndex, muted);
}

bool AudacityIntegration::isTrackMuted(int trackIndex) const
{
    if (trackIndex < 0 || trackIndex >= pimpl->tracks.size())
        return false;
    return pimpl->tracks[trackIndex].muted;
}

void AudacityIntegration::setTrackSolo(int trackIndex, bool solo)
{
    if (trackIndex < 0 || trackIndex >= pimpl->tracks.size())
        return;

    pimpl->tracks[trackIndex].solo = solo;

    QSqlQuery query(pimpl->db);
    query.prepare("UPDATE tracks SET solo = ? WHERE sequence_id = ?");
    query.addBindValue(solo);
    query.addBindValue(trackIndex);
    query.exec();

    emit trackSoloChanged(trackIndex, solo);
}

bool AudacityIntegration::isTrackSolo(int trackIndex) const
{
    if (trackIndex < 0 || trackIndex >= pimpl->tracks.size())
        return false;
    return pimpl->tracks[trackIndex].solo;
}

void AudacityIntegration::setTrackMonitor(int trackIndex, int mode)
{
    if (trackIndex < 0 || trackIndex >= pimpl->tracks.size())
        return;

    mode = qBound(0, mode, 2);
    pimpl->tracks[trackIndex].monitorMode = mode;

    QSqlQuery query(pimpl->db);
    query.prepare("UPDATE tracks SET monitor_mode = ? WHERE sequence_id = ?");
    query.addBindValue(mode);
    query.addBindValue(trackIndex);
    query.exec();
}

int AudacityIntegration::trackMonitor(int trackIndex) const
{
    if (trackIndex < 0 || trackIndex >= pimpl->tracks.size())
        return 1;
    return pimpl->tracks[trackIndex].monitorMode;
}

void AudacityIntegration::setTrackVolume(int trackIndex, float volume)
{
    if (trackIndex < 0 || trackIndex >= pimpl->tracks.size())
        return;

    volume = qBound(0.0f, volume, 2.0f);
    pimpl->tracks[trackIndex].volume = volume;

    QSqlQuery query(pimpl->db);
    query.prepare("UPDATE tracks SET gain = ? WHERE sequence_id = ?");
    query.addBindValue(volume);
    query.addBindValue(trackIndex);
    query.exec();
}

float AudacityIntegration::trackVolume(int trackIndex) const
{
    if (trackIndex < 0 || trackIndex >= pimpl->tracks.size())
        return 1.0f;
    return pimpl->tracks[trackIndex].volume;
}

void AudacityIntegration::setTrackPan(int trackIndex, float pan)
{
    if (trackIndex < 0 || trackIndex >= pimpl->tracks.size())
        return;

    pan = qBound(-1.0f, pan, 1.0f);
    pimpl->tracks[trackIndex].pan = pan;

    QSqlQuery query(pimpl->db);
    query.prepare("UPDATE tracks SET pan = ? WHERE sequence_id = ?");
    query.addBindValue(pan);
    query.addBindValue(trackIndex);
    query.exec();
}

float AudacityIntegration::trackPan(int trackIndex) const
{
    if (trackIndex < 0 || trackIndex >= pimpl->tracks.size())
        return 0.0f;
    return pimpl->tracks[trackIndex].pan;
}

bool AudacityIntegration::importAudio(int trackIndex, const QString& filePath, double position)
{
    if (trackIndex < 0 || trackIndex >= pimpl->tracks.size())
        return false;

    QFile file(filePath);
    if (!file.exists()) {
        emit errorOccurred(tr("Audio file not found: %1").arg(filePath));
        return false;
    }

    // TODO: Use FFmpeg to decode, create BlockFiles, add clip to track
    // For now, just log
    qInfo() << "Importing" << filePath << "to track" << trackIndex << "at" << position;

    // Add clip to database
    QSqlQuery query(pimpl->db);
    query.prepare("INSERT INTO clips (track_id, sequence_id, file_path, track_offset) VALUES (?, ?, ?, ?)");
    query.addBindValue(trackIndex + 1); // track_id is 1-based
    query.addBindValue(0); // sequence_id
    query.addBindValue(filePath);
    query.addBindValue(position);
    query.exec();

    return true;
}

QVector<float> AudacityIntegration::getWaveformData(int trackIndex, int startSample, int numSamples)
{
    // TODO: Read from BlockFiles
    Q_UNUSED(trackIndex);
    Q_UNUSED(startSample);
    Q_UNUSED(numSamples);
    return QVector<float>();
}

QVector<float> AudacityIntegration::getWaveformPeaks(int trackIndex, int numPeaks)
{
    // TODO: Generate peaks from BlockFiles or cached peak files
    Q_UNUSED(trackIndex);
    Q_UNUSED(numPeaks);
    return QVector<float>();
}

void AudacityIntegration::cut()
{
    // TODO: Implement clipboard operations
}

void AudacityIntegration::copy()
{
}

void AudacityIntegration::paste()
{
}

void AudacityIntegration::deleteSelection()
{
}

void AudacityIntegration::splitClip(int trackIndex, double position)
{
    Q_UNUSED(trackIndex);
    Q_UNUSED(position);
}

void AudacityIntegration::joinClips(int trackIndex)
{
    Q_UNUSED(trackIndex);
}

void AudacityIntegration::setSelection(double start, double end)
{
    Q_UNUSED(start);
    Q_UNUSED(end);
}

void AudacityIntegration::setSelection(int trackIndex, double start, double end)
{
    Q_UNUSED(trackIndex);
    Q_UNUSED(start);
    Q_UNUSED(end);
}

QStringList AudacityIntegration::availableEffects() const
{
    return QStringList()
        << "Equalization" << "Compressor" << "Limiter" << "Gate"
        << "Reverb" << "Delay" << "Chorus" << "Flanger" << "Phaser"
        << "High Pass Filter" << "Low Pass Filter" << "Band Pass Filter" << "Notch Filter"
        << "Distortion" << "Bitcrusher" << "Pitch Shift" << "Time Stretch"
        << "Noise Reduction" << "Click Removal" << "Vocal Reduction"
        << "Normalize" << "Amplify" << "Fade In" << "Fade Out";
}

bool AudacityIntegration::applyEffect(int trackIndex, const QString& effectName, const QMap<QString, QVariant>& parameters)
{
    Q_UNUSED(trackIndex);
    Q_UNUSED(effectName);
    Q_UNUSED(parameters);
    // TODO: Apply LADSPA/LV2/VST3 effect via plugin host
    return true;
}

bool AudacityIntegration::applyEffectToSelection(const QString& effectName, const QMap<QString, QVariant>& parameters)
{
    Q_UNUSED(effectName);
    Q_UNUSED(parameters);
    return true;
}

bool AudacityIntegration::exportAudio(const QString& filePath, const QString& format, int sampleRate, int bitDepth)
{
    Q_UNUSED(filePath);
    Q_UNUSED(format);
    Q_UNUSED(sampleRate);
    Q_UNUSED(bitDepth);
    // TODO: Mix all tracks, encode with FFmpeg
    return true;
}

QStringList AudacityIntegration::supportedExportFormats() const
{
    return QStringList() << "WAV" << "FLAC" << "MP3" << "OGG" << "AIFF" << "MP4/M4A";
}

void AudacityIntegration::setupMixcastRecording()
{
    // Create 14 tracks for Mixcast 4 channels
    QStringList trackNames = {
        "Mic 1", "Mic 2", "Mic 3", "Mic 4",
        "USB In 1", "USB In 2", "Bluetooth", "Soundpad 1",
        "Soundpad 2", "Soundpad 3", "Soundpad 4",
        "Line In", "Mix-Minus L", "Mix-Minus R"
    };

    pimpl->tracks.clear();
    for (int i = 0; i < trackNames.size(); ++i) {
        Impl::Track track;
        track.name = trackNames[i];
        track.channels = 1;
        track.armed = true; // Auto-arm all
        pimpl->tracks.append(track);
    }

    // Update database
    QSqlQuery query(pimpl->db);
    query.exec("DELETE FROM tracks");
    query.exec("DELETE FROM clips");

    for (int i = 0; i < pimpl->tracks.size(); ++i) {
        const auto& track = pimpl->tracks[i];
        query.prepare("INSERT INTO tracks (project_id, name, channel_count, muted, solo, gain, pan, monitor_mode, armed, sequence_id) VALUES (1, ?, 1, 0, 0, 1.0, 0.0, 1, 1, ?)");
        query.addBindValue(track.name);
        query.addBindValue(i);
        query.exec();
    }

    emit projectCreated("");
    qInfo() << "Mixcast 4 recording setup complete: 14 tracks created";
}